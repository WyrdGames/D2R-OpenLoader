/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "test_harness.h"

#ifdef _WIN32

#include "pe_fixture.h"
#include "ol_mapper/pe_validate.h"
#include "ol_mapper/process_identity.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cwchar>
#include <iterator>
#include <string>

using namespace ol::mapper;

namespace {

constexpr DWORD kHangLimitMs = 30000;

std::wstring moduleFileName(HMODULE module) {
    wchar_t buf[1024];
    const DWORD n = GetModuleFileNameW(module, buf, static_cast<DWORD>(std::size(buf)));
    return std::wstring(buf, n < std::size(buf) ? n : 0);
}

mt::MappedFixture mapMinimal(ParsedImage& img) {
    const auto data = mt::minimalPe64().build();
    const auto vr = validatePe64(data.data(), data.size(), img);
    MT_CHECK(vr.ok);
    auto fx = mt::mapFixture(data, img, nullptr);
    MT_CHECK(fx.mr.ok);
    if (!fx.mr.ok) std::fprintf(stderr, "  map failed: exit=%d %s\n", fx.mr.exitCode, fx.mr.diagnostic.c_str());
    return fx;
}

bool align(MappedImage& mapped) {
    const IdentityResult r = alignProcessIdentity(mapped);
    MT_CHECK(r.ok);
    if (!r.ok) std::fprintf(stderr, "  align failed: exit=%d %s\n", r.exitCode, r.diagnostic.c_str());
    return r.ok;
}

void joinCleanly(HANDLE thread) {
    MT_CHECK(WaitForSingleObject(thread, kHangLimitMs) == WAIT_OBJECT_0);
    DWORD code = 0xFFFFFFFFu;
    MT_CHECK(GetExitCodeThread(thread, &code));
    MT_CHECK(code == 0u);
    CloseHandle(thread);
}

struct Gate {
    HANDLE started;
    HANDLE release;
};

DWORD WINAPI waitForRelease(void* param) {
    const Gate* gate = static_cast<const Gate*>(param);
    SetEvent(gate->started);
    return WaitForSingleObject(gate->release, INFINITE) == WAIT_OBJECT_0 ? 0u : 1u;
}

DWORD WINAPI checkAlignedFromThread(void* base) {
    DWORD failed = 0;
    if (GetModuleHandleW(nullptr) != static_cast<HMODULE>(base)) failed |= 1u;
    if (moduleFileName(nullptr).empty()) failed |= 2u;
    return failed;
}

void id03_helper() {}

HMODULE moduleOfTestCode() {
    HMODULE module = nullptr;
    MT_CHECK(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                reinterpret_cast<LPCWSTR>(&id03_helper), &module));
    return module;
}

void id01_align_restore() {
    const HMODULE original = GetModuleHandleW(nullptr);
    {
        ParsedImage img;
        auto fx = mapMinimal(img);
        if (!fx.mr.ok) return;
        const auto base = static_cast<HMODULE>(fx.mr.image.base);

        if (align(fx.mr.image)) {
            MT_CHECK(GetModuleHandleW(nullptr) == base);

            HMODULE h = nullptr;
            MT_CHECK(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, nullptr, &h));
            MT_CHECK(h == base);

            align(fx.mr.image);
            MT_CHECK(GetModuleHandleW(nullptr) == base);
            MT_CHECK(fx.mr.image.identityPrevious == original);
        }

        freeMappedImage(fx.mr.image, img);
        MT_CHECK(GetModuleHandleW(nullptr) == original);
        MEMORY_BASIC_INFORMATION mbiAfter{};
        MT_CHECK(VirtualQuery(base, &mbiAfter, sizeof(mbiAfter)) == sizeof(mbiAfter));
        MT_CHECK(mbiAfter.State == MEM_FREE);
    }

    // Native Windows returns PEB->ImageBaseAddress from GetModuleHandleExW(0, nullptr, &h)
    // without incrementing the module refcount (treating the main exe as pinned), whereas
    // Wine increments it. Hold an extra FROM_ADDRESS ref so FreeLibrary(h) cannot unload
    // the view while aligned on Windows, and release any leftover ref after freeMappedImage.
    {
        ParsedImage img;
        auto fx = mapMinimal(img);
        if (!fx.mr.ok) return;
        const auto base = static_cast<HMODULE>(fx.mr.image.base);

        HMODULE guard = nullptr;
        const BOOL guarded = GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                                                reinterpret_cast<LPCWSTR>(base), &guard);
        MT_CHECK(guarded && guard == base);

        if (guarded && align(fx.mr.image)) {
            HMODULE h = nullptr;
            const BOOL ok = GetModuleHandleExW(0, nullptr, &h);
            MT_CHECK(ok);
            MT_CHECK(h == base);
            if (ok) {
                MT_CHECK(FreeLibrary(h));
                MEMORY_BASIC_INFORMATION mbi{};
                MT_CHECK(VirtualQuery(base, &mbi, sizeof(mbi)) == sizeof(mbi));
                MT_CHECK(mbi.State == MEM_COMMIT);
            }
        }

        freeMappedImage(fx.mr.image, img);
        MT_CHECK(GetModuleHandleW(nullptr) == original);

        MEMORY_BASIC_INFORMATION mbiAfter{};
        MT_CHECK(VirtualQuery(base, &mbiAfter, sizeof(mbiAfter)) == sizeof(mbiAfter));
        if (guarded && mbiAfter.State == MEM_COMMIT) {
            MT_CHECK(FreeLibrary(guard));
            MT_CHECK(VirtualQuery(base, &mbiAfter, sizeof(mbiAfter)) == sizeof(mbiAfter));
        }
        MT_CHECK(mbiAfter.State == MEM_FREE);
    }
}

void id02_requires_image() {
    const HMODULE original = GetModuleHandleW(nullptr);
    void* memory = VirtualAlloc(nullptr, 0x2000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    MT_CHECK(memory != nullptr);
    if (!memory) return;

    MappedImage fake;
    fake.base = memory;
    fake.sizeOfImage = 0x2000;
    const IdentityResult r = alignProcessIdentity(fake);
    MT_CHECK(!r.ok);
    MT_CHECK(r.exitCode == kExitIdentity);
    MT_CHECK(GetModuleHandleW(nullptr) == original);

    restoreProcessIdentity(fake);
    VirtualFree(memory, 0, MEM_RELEASE);

    const mt::TempImage temp(mt::minimalPe64().build());
    ImageFileResult opened = openImageFile(temp.path);
    MT_CHECK(opened.ok);
    if (!opened.ok) return;
    HANDLE section = CreateFileMappingW(opened.file.handle, nullptr, PAGE_READONLY | SEC_IMAGE, 0, 0, nullptr);
    MT_CHECK(section != nullptr);
    if (!section) return;
    void* view = MapViewOfFile(section, FILE_MAP_READ, 0, 0, 0);
    MT_CHECK(view != nullptr);
    if (view) {
        MappedImage unrecorded;
        unrecorded.base = view;
        const IdentityResult refused = alignProcessIdentity(unrecorded);
        MT_CHECK(!refused.ok);
        MT_CHECK(refused.exitCode == kExitIdentity);
        MT_CHECK(GetModuleHandleW(nullptr) == original);
        UnmapViewOfFile(view);
    }
    CloseHandle(section);
}

void id03_threads_and_launcher_paths() {
    const HMODULE self = moduleOfTestCode();
    const std::wstring selfPath = moduleFileName(self);
    MT_CHECK(!selfPath.empty());

    Gate gate{CreateEventW(nullptr, TRUE, FALSE, nullptr), CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    MT_CHECK(gate.started != nullptr && gate.release != nullptr);
    if (!gate.started || !gate.release) return;
    HANDLE early = CreateThread(nullptr, 0, waitForRelease, &gate, 0, nullptr);
    MT_CHECK(early != nullptr);
    if (early) MT_CHECK(WaitForSingleObject(gate.started, kHangLimitMs) == WAIT_OBJECT_0);

    ParsedImage img;
    auto fx = mapMinimal(img);
    const bool aligned = fx.mr.ok && align(fx.mr.image);
    if (aligned) {
        MT_CHECK(moduleOfTestCode() == self);
        MT_CHECK(moduleFileName(self) == selfPath);

        HANDLE worker = CreateThread(nullptr, 0, checkAlignedFromThread, fx.mr.image.base, 0, nullptr);
        MT_CHECK(worker != nullptr);
        if (worker) joinCleanly(worker);
    }

    SetEvent(gate.release);
    if (early) joinCleanly(early);

    if (fx.mr.ok) freeMappedImage(fx.mr.image, img);
    CloseHandle(gate.started);
    CloseHandle(gate.release);
}

void id04_gmfn_null_valid() {
    const std::wstring original = moduleFileName(nullptr);
    MT_CHECK(!original.empty());
    ParsedImage img;
    auto fx = mapMinimal(img);
    if (!fx.mr.ok) return;

    if (align(fx.mr.image)) {
        wchar_t buf[1024];
        SetLastError(ERROR_SUCCESS);
        const DWORD len = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
        const DWORD error = GetLastError();
        MT_CHECK(len > 0 && len < std::size(buf));

        const std::wstring path(buf, len < std::size(buf) ? len : 0);
        const bool isExe = path.size() >= 4 && _wcsicmp(path.c_str() + path.size() - 4, L".exe") == 0;
        MT_CHECK(error == ERROR_SUCCESS || isExe);
        // Platform-defined: the view's image on Wine, the launcher on Windows.
        std::printf("    id04 GetModuleFileNameW(NULL) aligned: len=%lu error=%lu leaf=%ls\n", len, error,
                    path.c_str() + (path.find_last_of(L"\\/") + 1));
    }

    freeMappedImage(fx.mr.image, img);
    MT_CHECK(moduleFileName(nullptr) == original);
}

} // namespace

#endif // _WIN32

void runIdentityTests() {
    std::printf("Identity Tests:\n");
#ifdef _WIN32
    MT_RUN(id01_align_restore);
    MT_RUN(id02_requires_image);
    MT_RUN(id03_threads_and_launcher_paths);
    MT_RUN(id04_gmfn_null_valid);
#else
    MT_SKIP(id01_align_restore, "Windows-only");
    MT_SKIP(id02_requires_image, "Windows-only");
    MT_SKIP(id03_threads_and_launcher_paths, "Windows-only");
    MT_SKIP(id04_gmfn_null_valid, "Windows-only");
#endif
}
