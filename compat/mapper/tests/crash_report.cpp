/* SPDX-License-Identifier: LGPL-3.0-or-later */
// Prints an unhandled exception's code, address and stack, so a crash on a runner names its frame instead of ending silently.
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbghelp.h>
#include <cstdio>

namespace {

constexpr int kMaxFrames = 48;

struct Frames {
    DWORD64 pc[kMaxFrames];
    int     count;
};

void moduleOf(DWORD64 pc, char* name, size_t cap, DWORD64& offset) {
    HMODULE mod = nullptr;
    offset = pc;
    std::snprintf(name, cap, "?");
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCSTR>(pc), &mod))
        return;
    char path[MAX_PATH];
    DWORD n = GetModuleFileNameA(mod, path, MAX_PATH);
    const char* base = path;
    for (DWORD i = 0; i < n; ++i)
        if (path[i] == '\\' || path[i] == '/') base = path + i + 1;
    std::snprintf(name, cap, "%s", n ? base : "?");
    offset = pc - reinterpret_cast<DWORD64>(mod);
}

// Unwinds with the x64 unwind tables only, so a fault in code without them (a mapped fixture) still yields the caller.
void unwind(const CONTEXT& start, Frames& out) {
    CONTEXT ctx = start;
    out.count = 0;
    while (out.count < kMaxFrames && ctx.Rip) {
        out.pc[out.count++] = ctx.Rip;
        DWORD64 imageBase = 0;
        PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(ctx.Rip, &imageBase, nullptr);
        if (!fn) {
            MEMORY_BASIC_INFORMATION mbi{};
            if (!VirtualQuery(reinterpret_cast<void*>(ctx.Rsp), &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT) break;
            ctx.Rip = *reinterpret_cast<DWORD64*>(ctx.Rsp);
            ctx.Rsp += 8;
            continue;
        }
        void* handlerData = nullptr;
        DWORD64 establisher = 0;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, ctx.Rip, fn, &ctx, &handlerData, &establisher, nullptr);
    }
}

LONG WINAPI reportCrash(EXCEPTION_POINTERS* ep) {
    std::fflush(stdout);
    const EXCEPTION_RECORD* rec = ep->ExceptionRecord;
    std::fprintf(stderr, "\nCRASH: unhandled exception 0x%08lX at %p on thread %lu\n",
                 static_cast<unsigned long>(rec->ExceptionCode), rec->ExceptionAddress,
                 static_cast<unsigned long>(GetCurrentThreadId()));
    if (rec->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && rec->NumberParameters >= 2) {
        const ULONG_PTR kind = rec->ExceptionInformation[0];
        std::fprintf(stderr, "CRASH: %s of %p\n", kind == 0 ? "read" : kind == 1 ? "write" : "execute",
                     reinterpret_cast<void*>(rec->ExceptionInformation[1]));
    }

    Frames frames{};
    unwind(*ep->ContextRecord, frames);
    char name[MAX_PATH];
    DWORD64 offset = 0;
    for (int i = 0; i < frames.count; ++i) {
        moduleOf(frames.pc[i], name, sizeof(name), offset);
        std::fprintf(stderr, "  #%02d %016llx %s+0x%llx\n", i, frames.pc[i], name, offset);
    }
    std::fflush(stderr);

    HANDLE proc = GetCurrentProcess();
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES | SYMOPT_FAIL_CRITICAL_ERRORS);
    if (SymInitialize(proc, nullptr, TRUE)) {
        alignas(SYMBOL_INFO) char buf[sizeof(SYMBOL_INFO) + 256];
        auto* sym = reinterpret_cast<SYMBOL_INFO*>(buf);
        for (int i = 0; i < frames.count; ++i) {
            sym->SizeOfStruct = sizeof(SYMBOL_INFO);
            sym->MaxNameLen = 255;
            DWORD64 symOff = 0;
            if (!SymFromAddr(proc, frames.pc[i], &symOff, sym)) continue;
            IMAGEHLP_LINE64 line{};
            line.SizeOfStruct = sizeof(line);
            DWORD lineOff = 0;
            if (SymGetLineFromAddr64(proc, frames.pc[i], &lineOff, &line))
                std::fprintf(stderr, "  #%02d %s+0x%llx %s:%lu\n", i, sym->Name, symOff, line.FileName,
                             static_cast<unsigned long>(line.LineNumber));
            else
                std::fprintf(stderr, "  #%02d %s+0x%llx\n", i, sym->Name, symOff);
        }
        SymCleanup(proc);
    }
    std::fflush(stderr);
    return EXCEPTION_CONTINUE_SEARCH;
}

} // namespace

void install_crash_report() {
    SetUnhandledExceptionFilter(reportCrash);
}

#else

void install_crash_report() {}

#endif
