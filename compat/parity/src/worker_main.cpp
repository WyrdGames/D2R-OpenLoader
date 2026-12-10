/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <fcntl.h>
#include <io.h>
#include <tlhelp32.h>

#include "ol_mapper/mapper.h"
#include "ol_mapper/pe_validate.h"
#include "ol_mapper/sha256.h"
#include "ol_parity/arena.h"
#include "ol_parity/invoke.h"
#include "ol_parity/jsonl.h"
#include "ol_parity/memmap.h"
#include "ol_parity/output.h"
#include "ol_parity/protocol.h"
#include "ol_parity/snapshot.h"

namespace ol::parity {
const olpar_driver_api* handoffDriver();
}

namespace {

namespace fs = std::filesystem;
using ol::parity::json::Type;
using ol::parity::json::Value;
using namespace ol::parity;

constexpr size_t kMaxResultWrites = 64;
constexpr size_t kMaxDeref = 256;
constexpr uint64_t kCtxAfter = 32;
constexpr uint64_t kCtxMax = 64;

std::string utf8(std::wstring_view w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring widen(std::string_view s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

double msSince(const LARGE_INTEGER& t0) {
    static const double freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return static_cast<double>(f.QuadPart);
    }();
    LARGE_INTEGER t1;
    QueryPerformanceCounter(&t1);
    double ms = static_cast<double>(t1.QuadPart - t0.QuadPart) * 1000.0 / freq;
    return std::round(ms * 1000.0) / 1000.0;
}

LARGE_INTEGER now() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t;
}

// Protocol output: a private duplicate of the original stdout, so text the core prints lands on stderr instead.
FILE* g_out = nullptr;
std::mutex g_outMutex;

void emitLine(const Value& v) {
    std::lock_guard<std::mutex> lk(g_outMutex);
    std::string line = json::emit(v);
    line += '\n';
    std::fwrite(line.data(), 1, line.size(), g_out);
    std::fflush(g_out);
}

[[noreturn]] void terminateWith(int code) {
    std::fflush(g_out);
    std::fflush(stderr);
    TerminateProcess(GetCurrentProcess(), static_cast<UINT>(code));
    std::_Exit(code);
}

Value fatalRecord(int code, const std::string& why) {
    Value v = Value::object();
    v.set("k", Value::string("fatal"));
    v.set("exit", Value::integer(code));
    v.set("why", Value::string(why));
    return v;
}

int captureFilter(const EXCEPTION_POINTERS* ep, uint32_t* code, uint64_t* addr) {
    *code = ep->ExceptionRecord->ExceptionCode;
    *addr = reinterpret_cast<uint64_t>(ep->ExceptionRecord->ExceptionAddress);
    return EXCEPTION_EXECUTE_HANDLER;
}

bool sehCopy(void* dst, const void* src, size_t n) {
    uint32_t code = 0;
    uint64_t addr = 0;
    __try {
        std::memcpy(dst, src, n);
        return true;
    } __except (captureFilter(GetExceptionInformation(), &code, &addr)) {
        return false;
    }
}

bool readableProtect(DWORD p) {
    if (p & (PAGE_GUARD | PAGE_NOACCESS)) return false;
    return (p & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                 PAGE_EXECUTE_WRITECOPY)) != 0;
}

// Copies up to n committed, readable bytes from addr; stops at the first page that is not.
std::vector<uint8_t> safeRead(uint64_t addr, size_t n) {
    std::vector<uint8_t> out;
    while (out.size() < n) {
        MEMORY_BASIC_INFORMATION mbi{};
        uint64_t cur = addr + out.size();
        if (!VirtualQuery(reinterpret_cast<const void*>(cur), &mbi, sizeof mbi)) break;
        if (mbi.State != MEM_COMMIT || !readableProtect(mbi.Protect)) break;
        uint64_t end = reinterpret_cast<uint64_t>(mbi.BaseAddress) + mbi.RegionSize;
        size_t take = static_cast<size_t>(std::min<uint64_t>(n - out.size(), end - cur));
        size_t at = out.size();
        out.resize(at + take);
        if (!sehCopy(out.data() + at, reinterpret_cast<const void*>(cur), take)) {
            out.resize(at);
            break;
        }
    }
    return out;
}

struct CtxWindow {
    uint64_t addr;
    std::vector<uint8_t> bytes;
};

// Post-write bytes of the 8-aligned window over [addr, max(addr + len, addr + kCtxAfter)), capped at kCtxMax and imageEnd.
CtxWindow ctxWindow(uint64_t addr, size_t len, uint64_t imageEnd) {
    const uint64_t start = addr & ~uint64_t{7};
    const uint64_t stop = std::min({(std::max<uint64_t>(addr + len, addr + kCtxAfter) + 7) & ~uint64_t{7},
                                    start + kCtxMax, imageEnd});
    return {start, safeRead(start, static_cast<size_t>(stop - start))};
}

uint32_t processThreadCount() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    uint32_t count = 0;
    DWORD pid = GetCurrentProcessId();
    THREADENTRY32 te{};
    te.dwSize = sizeof te;
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te))
        if (te.th32OwnerProcessID == pid) ++count;
    CloseHandle(snap);
    return count;
}

// One deadline at a time; on expiry it runs the armed action, which ends the process.
class Watchdog {
public:
    Watchdog() : thread_([this] { loop(); }) {}

    ~Watchdog() {
        {
            std::lock_guard<std::mutex> lk(m_);
            quit_ = true;
        }
        cv_.notify_all();
        thread_.join();
    }

    void arm(uint32_t ms, std::function<void()> onFire) {
        std::lock_guard<std::mutex> lk(m_);
        deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        onFire_ = std::move(onFire);
        armed_ = true;
        cv_.notify_all();
    }

    void disarm() {
        std::lock_guard<std::mutex> lk(m_);
        armed_ = false;
        onFire_ = nullptr;
    }

private:
    void loop() {
        std::unique_lock<std::mutex> lk(m_);
        while (!quit_) {
            if (!armed_) {
                cv_.wait(lk);
                continue;
            }
            if (cv_.wait_until(lk, deadline_) == std::cv_status::timeout && armed_ &&
                std::chrono::steady_clock::now() >= deadline_) {
                onFire_();
                armed_ = false;
            }
        }
    }

    std::mutex m_;
    std::condition_variable cv_;
    bool armed_{false};
    bool quit_{false};
    std::chrono::steady_clock::time_point deadline_;
    std::function<void()> onFire_;
    std::thread thread_;
};

struct Options {
    std::wstring label, driver, driverConfig, core, image, imageSha, importName, gameDir, gamePath, out;
    bool coreOnly{false}, serve{false}, tier2Files{true};
    uint32_t settleMs{250}, phaseTimeoutMs{30000}, callTimeoutMs{2000};
};

bool parseUint(const wchar_t* s, uint32_t& out) {
    wchar_t* end = nullptr;
    unsigned long v = std::wcstoul(s, &end, 10);
    if (!*s || *end) return false;
    out = static_cast<uint32_t>(v);
    return true;
}

bool parseOptions(int argc, wchar_t** argv, Options& o, std::string& why) {
    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        auto value = [&](std::wstring& dst) {
            if (i + 1 >= argc) return false;
            dst = argv[++i];
            return true;
        };
        auto number = [&](uint32_t& dst) { return i + 1 < argc && parseUint(argv[++i], dst); };
        bool ok = true;
        if (a == L"--label") ok = value(o.label);
        else if (a == L"--driver") ok = value(o.driver);
        else if (a == L"--driver-config") ok = value(o.driverConfig);
        else if (a == L"--core") ok = value(o.core);
        else if (a == L"--image") ok = value(o.image);
        else if (a == L"--image-sha256") ok = value(o.imageSha);
        else if (a == L"--import-name") ok = value(o.importName);
        else if (a == L"--game-dir") ok = value(o.gameDir);
        else if (a == L"--game-path") ok = value(o.gamePath);
        else if (a == L"--out") ok = value(o.out);
        else if (a == L"--settle-ms") ok = number(o.settleMs);
        else if (a == L"--phase-timeout-ms") ok = number(o.phaseTimeoutMs);
        else if (a == L"--call-timeout-ms") ok = number(o.callTimeoutMs);
        else if (a == L"--core-only") o.coreOnly = true;
        else if (a == L"--serve") o.serve = true;
        else if (a == L"--no-tier2-files") o.tier2Files = false;
        else {
            why = "unknown argument " + utf8(a);
            return false;
        }
        if (!ok) {
            why = "missing or bad value for " + utf8(a);
            return false;
        }
    }
    const std::pair<const char*, const std::wstring*> required[] = {
        {"--label", &o.label}, {"--driver", &o.driver}, {"--core", &o.core}, {"--game-dir", &o.gameDir}, {"--out", &o.out}};
    for (const auto& [name, v] : required) {
        if (v->empty()) {
            why = std::string(name) + " is required";
            return false;
        }
    }
    if (o.coreOnly) {
        if (!o.image.empty() || !o.imageSha.empty() || !o.importName.empty()) {
            why = "--core-only excludes --image, --image-sha256 and --import-name";
            return false;
        }
    } else if (o.image.empty() || o.imageSha.empty() || o.importName.empty()) {
        why = "--image, --image-sha256 and --import-name are required without --core-only";
        return false;
    }
    if (o.callTimeoutMs == 0 || o.phaseTimeoutMs == 0) {
        why = "timeouts must be positive";
        return false;
    }
    std::error_code ec;
    for (std::wstring* p : {&o.core, &o.image, &o.gameDir, &o.out}) {
        if (!p->empty()) *p = fs::absolute(*p, ec).wstring();
    }
    if (o.driver != L"handoff") o.driver = fs::absolute(o.driver, ec).wstring();
    if (ec) {
        why = "cannot resolve a path argument";
        return false;
    }
    if (o.gamePath.empty()) o.gamePath = (fs::path(o.gameDir) / L"D2R.exe").wstring();
    return true;
}

// Calls one driver step under SEH; kept free of C++ unwinding so __try is allowed.
struct StepCall {
    const olpar_driver_api* api;
    olpar_ctx* ctx;
    olpar_phase phase;
    const wchar_t* corePath;
    int64_t ret;
    int32_t rc;
    char err[512];
    uint32_t excCode;
    uint64_t excAddr;
};

void callStep(StepCall* c) {
    switch (c->phase) {
    case OLPAR_LOAD: c->rc = c->api->load(c->ctx, c->corePath, c->err, sizeof c->err); break;
    case OLPAR_HOST: c->rc = c->api->host ? c->api->host(c->ctx, c->err, sizeof c->err) : OLPAR_SKIPPED; break;
    case OLPAR_PREPARE: c->rc = c->api->prepare(c->ctx, &c->ret, c->err, sizeof c->err); break;
    case OLPAR_INITIALIZE: c->rc = c->api->initialize(c->ctx, &c->ret, c->err, sizeof c->err); break;
    default: c->rc = OLPAR_SKIPPED; break;
    }
}

bool sehStep(StepCall* c) {
    __try {
        callStep(c);
        return true;
    } __except (captureFilter(GetExceptionInformation(), &c->excCode, &c->excAddr)) {
        return false;
    }
}

olpar_status stepStatus(StepCall& c, bool clean) {
    if (!clean) return OLPAR_EXCEPTION;
    if (c.rc < OLPAR_OK || c.rc > OLPAR_SKIPPED) {
        std::snprintf(c.err, sizeof c.err, "driver returned unknown status %d", c.rc);
        return OLPAR_EXCEPTION;
    }
    return static_cast<olpar_status>(c.rc);
}

const char* excSpace(Space s) {
    switch (s) {
    case Space::Core: return "core";
    case Space::Image: return "image";
    default: return "other";
    }
}

const char* retSpace(Space s) {
    switch (s) {
    case Space::Null: return "null";
    case Space::Image: return "image";
    case Space::Arena: return "arena";
    case Space::Core: return "core";
    case Space::Alloc: return "alloc";
    case Space::Heap: return "heap";
    default: return "other";
    }
}

// One entry per whole qword of the post-write context window, classified against the live map.
Value slotsOf(const CtxWindow& ctx, uint64_t imageBase, const MemMap& map) {
    Value slots = Value::array();
    for (size_t i = 0; i + 8 <= ctx.bytes.size(); i += 8) {
        uint64_t q = 0;
        std::memcpy(&q, ctx.bytes.data() + i, sizeof q);
        const AddrRef ref = classify(map, q);
        const bool hasOffset = ref.space != Space::Null && ref.space != Space::Heap && ref.space != Space::Other;
        Value s = Value::object();
        s.set("off", Value::string(json::hex(ctx.addr - imageBase + i)));
        s.set("space", Value::string(spaceName(ref.space)));
        s.set("offset", hasOffset ? Value::string(json::hex(ref.offset)) : Value());
        s.set("ord", ref.ord >= 0 ? Value::integer(ref.ord) : Value());
        slots.push(std::move(s));
    }
    return slots;
}

struct CaseError {
    std::string why;
};

const Value& member(const Value& obj, const char* key, Type type) {
    const Value* v = obj.find(key);
    if (!v || v->type() != type) throw CaseError{std::string("case field '") + key + "' missing or mistyped"};
    return *v;
}

uint64_t hexMember(const Value& obj, const char* key) {
    uint64_t v = 0;
    if (!json::parseHex(member(obj, key, Type::String).asString(), v))
        throw CaseError{std::string("case field '") + key + "' is not 0x hex"};
    return v;
}

class Worker {
public:
    explicit Worker(Options o) : opt_(std::move(o)) {}

    int run();

private:
    struct PlacedBuf {
        std::string name;
        uint64_t addr;
        size_t size;
    };

    bool imageMode() const { return !opt_.coreOnly; }
    HMODULE core() const { return static_cast<HMODULE>(ctx_.coreModule); }

    [[noreturn]] void fail(int code, const std::string& why);
    void prepareImageFile();
    void loadPhase();
    void mapPhase();
    void driverPhase(olpar_phase phase);
    void settlePhase();
    void recordPhase(olpar_phase phase, olpar_status status, double ms, const int64_t* ret, const std::string& err,
                     const uint32_t* excCode, uint64_t excAddr);
    void afterPhase(olpar_phase phase);
    void armPhase(olpar_phase phase, LARGE_INTEGER t0);

    Snapshot captureImage() const;
    MemMap memmap() const;
    void writeDiffFile(olpar_phase phase, const Snapshot& before, const Snapshot& after, const MemMap& map,
                       bool partial);
    void writePageHashes(olpar_phase phase, const Snapshot& snap);
    void writeFile(const std::wstring& name, const std::string& data);
    void writeWorkerJson(int exitCode);
    std::string sectionName(uint64_t rva) const;

    void checkpoint();
    void serve();
    Value runCase(const Value& c);
    Value badCase(const Value& c, const std::string& reason) const;
    uint64_t placeArg(const void* data, size_t size);

    Options opt_;
    Watchdog watchdog_;
    std::mutex stateMutex_;
    olpar_ctx ctx_{};
    std::string driverConfig_;
    const olpar_driver_api* api_{nullptr};

    std::vector<uint8_t> fileData_;
    ol::mapper::ParsedImage img_{};
    ol::mapper::MappedImage mapped_{};
    std::string imageSha_;

    Value phases_ = Value::array();
    Value phaseStatus_ = Value::object();
    std::vector<std::string> memmapPhases_;
    MemMap lastMap_;
    Snapshot prevImage_;
    PageSet volatile_;

    Snapshot imageCheckpoint_;
    Snapshot arenaCheckpoint_;
    ArenaLayout layout_;
    ArenaLayout preludeLayout_;
};

void Worker::fail(int code, const std::string& why) {
    {
        std::lock_guard<std::mutex> lk(stateMutex_);
        writeWorkerJson(code);
    }
    emitLine(fatalRecord(code, why));
    terminateWith(code);
}

void Worker::writeFile(const std::wstring& name, const std::string& data) {
    std::string why;
    if (replaceFile(fs::path(opt_.out) / name, data, why)) return;
    emitLine(fatalRecord(OLPAR_EXIT_USAGE, why));
    terminateWith(OLPAR_EXIT_USAGE);
}

void Worker::writeWorkerJson(int exitCode) {
    if (!opt_.tier2Files) return;
    Value w = Value::object();
    w.set("v", Value::integer(1));
    w.set("label", Value::string(utf8(opt_.label)));
    w.set("mode", Value::string(imageMode() ? "image" : "core-only"));
    w.set("driver", Value::string(api_ ? api_->name : utf8(fs::path(opt_.driver).filename().wstring())));
    Value coreV = Value::object();
    coreV.set("path", Value::string(utf8(opt_.core)));
    coreV.set("base", ctx_.coreModule ? Value::string(json::hex(reinterpret_cast<uint64_t>(ctx_.coreModule))) : Value());
    w.set("core", std::move(coreV));
    if (imageMode()) {
        Value im = Value::object();
        im.set("path", Value::string(utf8(opt_.image)));
        im.set("sha256", Value::string(imageSha_));
        im.set("base", Value::string(json::hex(reinterpret_cast<uint64_t>(mapped_.base))));
        im.set("size", Value::string(json::hex(img_.opt.SizeOfImage)));
        w.set("image", std::move(im));
    } else {
        w.set("image", Value());
    }
    Value arena = Value::object();
    arena.set("base", Value::string(json::hex(OLPAR_ARENA_BASE)));
    arena.set("size", Value::string(json::hex(OLPAR_ARENA_SIZE)));
    w.set("arena", std::move(arena));
    w.set("settle_ms", Value::integer(opt_.settleMs));
    w.set("phases", phases_);
    Value vol = Value::array();
    for (uintptr_t page : volatile_)
        vol.push(Value::string(json::hex(page - reinterpret_cast<uintptr_t>(mapped_.base))));
    w.set("volatile_pages", std::move(vol));
    w.set("exit", Value::integer(exitCode));
    writeFile(L"worker.json", json::emit(w) + "\n");

    std::string mm = "{\"v\":1,\"phases\":[";
    for (size_t i = 0; i < memmapPhases_.size(); ++i) {
        if (i) mm += ',';
        mm += memmapPhases_[i];
    }
    mm += "]}\n";
    writeFile(L"memmap.json", mm);
}

void Worker::recordPhase(olpar_phase phase, olpar_status status, double ms, const int64_t* ret,
                         const std::string& err, const uint32_t* excCode, uint64_t excAddr) {
    Value rec = Value::object();
    rec.set("phase", Value::string(olpar_phase_name(phase)));
    rec.set("status", Value::string(olpar_status_name(status)));
    rec.set("ms", Value::number(ms));
    rec.set("ret", ret ? Value::string(json::hex(static_cast<uint64_t>(*ret))) : Value());
    rec.set("threads", Value::integer(processThreadCount()));
    rec.set("err", err.empty() ? Value() : Value::string(err));
    if (excCode) {
        AddrRef ref = classify(memmap(), excAddr);
        Value exc = Value::object();
        exc.set("code", Value::string(json::hex(*excCode)));
        exc.set("space", Value::string(excSpace(ref.space)));
        bool hasRva = ref.space == Space::Core || ref.space == Space::Image;
        exc.set("rva", hasRva ? Value::string(json::hex(ref.offset)) : Value());
        rec.set("exc", std::move(exc));
    } else {
        rec.set("exc", Value());
    }
    std::lock_guard<std::mutex> lk(stateMutex_);
    phases_.push(std::move(rec));
    phaseStatus_.set(olpar_phase_name(phase), Value::string(olpar_status_name(status)));
}

void Worker::armPhase(olpar_phase phase, LARGE_INTEGER t0) {
    watchdog_.arm(opt_.phaseTimeoutMs, [this, phase, t0] {
        double ms = msSince(t0);
        std::string why = std::string("phase ") + olpar_phase_name(phase) + " timed out";
        recordPhase(phase, OLPAR_TIMEOUT, ms, nullptr, why, nullptr, 0);
        // No new memmap here: capture() takes the loader lock, which the stuck main thread may hold.
        if (phase == OLPAR_HOST || phase == OLPAR_PREPARE || phase == OLPAR_INITIALIZE) {
            std::lock_guard<std::mutex> lk(stateMutex_);
            writeDiffFile(phase, prevImage_, captureImage(), lastMap_, true);
        }
        fail(OLPAR_EXIT_TIMEOUT, why);
    });
}

MemMap Worker::memmap() const {
    return capture(mapped_.base, mapped_.base ? mapped_.sizeOfImage : 0, core());
}

Snapshot Worker::captureImage() const {
    Region r{static_cast<uint8_t*>(mapped_.base), mapped_.sizeOfImage};
    return Snapshot::capture(std::span<const Region>(&r, 1));
}

void Worker::afterPhase(olpar_phase phase) {
    MemMap map = memmap();
    std::string mm = toJson(map, olpar_phase_name(phase));
    std::lock_guard<std::mutex> lk(stateMutex_);
    memmapPhases_.push_back(std::move(mm));
    lastMap_ = std::move(map);
}

std::string Worker::sectionName(uint64_t rva) const {
    for (uint16_t i = 0; i < img_.numSections; ++i) {
        const auto& s = img_.sections[i];
        uint64_t span = std::max(s.VirtualSize, s.SizeOfRawData);
        if (rva >= s.VirtualAddress && rva < s.VirtualAddress + span)
            return std::string(s.Name, strnlen(s.Name, sizeof s.Name));
    }
    return {};
}

void Worker::writeDiffFile(olpar_phase phase, const Snapshot& before, const Snapshot& after, const MemMap& map,
                           bool partial) {
    if (!opt_.tier2Files) return;
    std::vector<WriteRun> writes;
    std::vector<ProtectChange> protects;
    before.diff(after, writes, protects, nullptr);
    const uint64_t base = reinterpret_cast<uint64_t>(mapped_.base);
    const uint64_t end = base + mapped_.sizeOfImage;
    const Value phaseName = Value::string(olpar_phase_name(phase));
    std::string out;
    for (const WriteRun& w : writes) {
        const uint64_t addr = reinterpret_cast<uint64_t>(w.addr);
        Value r = Value::object();
        r.set("k", Value::string(w.bulk ? "bulk" : "write"));
        r.set("phase", phaseName);
        r.set("rva", Value::string(json::hex(addr - base)));
        r.set("len", Value::integer(static_cast<int64_t>(w.len)));
        if (w.bulk) {
            r.set("pages", Value::integer(w.pages));
            r.set("fnv_new", Value::string(json::hex(w.fnvNew)));
            r.set("slots", Value::array());
        } else {
            r.set("old", Value::string(json::hexBytes(w.oldBytes.data(), w.oldBytes.size())));
            r.set("new", Value::string(json::hexBytes(w.newBytes.data(), w.newBytes.size())));
            CtxWindow ctx = ctxWindow(addr, w.len, end);
            r.set("ctx_rva", Value::string(json::hex(ctx.addr - base)));
            r.set("ctx", Value::string(json::hexBytes(ctx.bytes.data(), ctx.bytes.size())));
            std::string sec = sectionName(addr - base);
            r.set("sec", sec.empty() ? Value() : Value::string(sec));
            r.set("slots", slotsOf(ctx, base, map));
        }
        if (partial) r.set("partial", Value::boolean(true));
        out += json::emit(r);
        out += '\n';
    }
    for (const ProtectChange& p : protects) {
        Value r = Value::object();
        r.set("k", Value::string("protect"));
        r.set("phase", phaseName);
        r.set("rva", Value::string(json::hex(reinterpret_cast<uint64_t>(p.base) - base)));
        r.set("size", Value::integer(static_cast<int64_t>(p.size)));
        r.set("old", Value::string(protectName(p.oldProtect)));
        r.set("new", Value::string(protectName(p.newProtect)));
        if (partial) r.set("partial", Value::boolean(true));
        out += json::emit(r);
        out += '\n';
    }
    writeFile(L"writes-" + widen(olpar_phase_name(phase)) + L".jsonl", out);
}

void Worker::writePageHashes(olpar_phase phase, const Snapshot& snap) {
    if (!opt_.tier2Files) return;
    std::vector<uint64_t> hashes;
    snap.pageHashes(hashes);
    writeFile(L"pagehash-" + widen(olpar_phase_name(phase)) + L".bin",
              std::string(reinterpret_cast<const char*>(hashes.data()), hashes.size() * sizeof(uint64_t)));
}

void Worker::prepareImageFile() {
    std::ifstream f(fs::path(opt_.image), std::ios::binary);
    if (!f) fail(OLPAR_EXIT_USAGE, "cannot open --image");
    fileData_.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    imageSha_ = ol::mapper::sha256Hex(fileData_);
    std::string want = utf8(opt_.imageSha);
    for (char& ch : want) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (want != imageSha_) fail(OLPAR_EXIT_IMAGE_SHA, "image sha256 " + imageSha_ + " does not match --image-sha256");
    auto vr = ol::mapper::validatePe64(fileData_.data(), fileData_.size(), img_);
    if (!vr.ok) fail(OLPAR_EXIT_USAGE, "image is not a valid PE64: " + vr.diagnostic);
    ctx_.tlsDirRva = img_.opt.NumberOfRvaAndSizes > ol::mapper::kDirEntryTls
                         ? img_.opt.DataDirectories[ol::mapper::kDirEntryTls].VirtualAddress
                         : 0;
}

void Worker::loadPhase() {
    LARGE_INTEGER t0 = now();
    if (!reserveArena()) {
        recordPhase(OLPAR_LOAD, OLPAR_RETURNED_ZERO, msSince(t0), nullptr, "arena reserve failed", nullptr, 0);
        fail(OLPAR_EXIT_ARENA, "arena not at its fixed base");
    }

    std::string why;
    if (opt_.driver == L"handoff") {
        api_ = handoffDriver();
    } else if (HMODULE dll = LoadLibraryW(opt_.driver.c_str())) {
        auto get = reinterpret_cast<olpar_get_driver_fn>(GetProcAddress(dll, OLPAR_GET_DRIVER_EXPORT));
        api_ = get ? get(OLPAR_DRIVER_ABI) : nullptr;
        if (!api_) why = get ? "driver does not serve this ABI" : "driver has no " OLPAR_GET_DRIVER_EXPORT " export";
    } else {
        why = "cannot load the driver DLL (error " + std::to_string(GetLastError()) + ")";
    }
    if (api_ && (api_->structSize < sizeof(olpar_driver_api) || api_->abi != OLPAR_DRIVER_ABI || !api_->name ||
                 !api_->load || (imageMode() && (!api_->prepare || !api_->initialize)))) {
        api_ = nullptr;
        why = "driver API table is incomplete or has the wrong ABI";
    }
    if (!api_) {
        recordPhase(OLPAR_LOAD, OLPAR_RETURNED_ZERO, msSince(t0), nullptr, why, nullptr, 0);
        fail(OLPAR_EXIT_DRIVER_LOAD, why);
    }

    StepCall c{};
    c.api = api_;
    c.ctx = &ctx_;
    c.phase = OLPAR_LOAD;
    c.corePath = opt_.core.c_str();
    armPhase(OLPAR_LOAD, t0);
    bool clean = sehStep(&c);
    watchdog_.disarm();
    double ms = msSince(t0);
    olpar_status status = stepStatus(c, clean);
    if (status == OLPAR_OK && !ctx_.coreModule) {
        status = OLPAR_RETURNED_ZERO;
        std::snprintf(c.err, sizeof c.err, "driver load did not set the core module");
    }
    recordPhase(OLPAR_LOAD, status, ms, nullptr, c.err, clean ? nullptr : &c.excCode, c.excAddr);
    afterPhase(OLPAR_LOAD);
    if (status != OLPAR_OK) fail(OLPAR_EXIT_DRIVER_LOAD, std::string("driver load failed: ") + c.err);
}

void Worker::mapPhase() {
    LARGE_INTEGER t0 = now();
    armPhase(OLPAR_MAP, t0);
    void* preferred = reinterpret_cast<void*>(img_.opt.ImageBase);
    void* probe = VirtualAlloc(preferred, img_.opt.SizeOfImage, MEM_RESERVE, PAGE_NOACCESS);
    if (probe) VirtualFree(probe, 0, MEM_RELEASE);
    if (probe != preferred) {
        watchdog_.disarm();
        recordPhase(OLPAR_MAP, OLPAR_RETURNED_ZERO, msSince(t0), nullptr, "preferred base is taken", nullptr, 0);
        fail(OLPAR_EXIT_IMAGE_BASE, "image preferred base is not free");
    }

    char corePath[MAX_PATH * 4];
    DWORD n = GetModuleFileNameA(core(), corePath, sizeof corePath);
    if (n == 0 || n >= sizeof corePath) {
        watchdog_.disarm();
        recordPhase(OLPAR_MAP, OLPAR_RETURNED_ZERO, msSince(t0), nullptr, "cannot name the core module", nullptr, 0);
        fail(OLPAR_EXIT_PHASE_FAILED, "cannot name the core module");
    }
    const std::string importName = utf8(opt_.importName);
    const ol::mapper::ImportRedirect redirects[] = {{importName.c_str(), corePath}, {nullptr, nullptr}};
    ol::mapper::HandoffProfile profile{"parity", "", redirects, nullptr, nullptr, nullptr};
    auto mr = ol::mapper::mapPe64(fileData_, img_, &profile);
    watchdog_.disarm();
    double ms = msSince(t0);
    {
        std::lock_guard<std::mutex> lk(stateMutex_);
        mapped_ = mr.image;
    }
    if (!mr.ok) {
        recordPhase(OLPAR_MAP, OLPAR_RETURNED_ZERO, ms, nullptr, mr.diagnostic, nullptr, 0);
        afterPhase(OLPAR_MAP);
        fail(OLPAR_EXIT_PHASE_FAILED, "map failed: " + mr.diagnostic);
    }
    if (mapped_.base != preferred) {
        recordPhase(OLPAR_MAP, OLPAR_RETURNED_ZERO, ms, nullptr, "image was relocated", nullptr, 0);
        fail(OLPAR_EXIT_IMAGE_BASE, "image did not map at its preferred base");
    }
    ctx_.imageBase = mapped_.base;
    ctx_.imageSize = mapped_.sizeOfImage;
    recordPhase(OLPAR_MAP, OLPAR_OK, ms, nullptr, {}, nullptr, 0);
    afterPhase(OLPAR_MAP);
    prevImage_ = captureImage();
    writePageHashes(OLPAR_MAP, prevImage_);
}

void Worker::driverPhase(olpar_phase phase) {
    StepCall c{};
    c.api = api_;
    c.ctx = &ctx_;
    c.phase = phase;
    LARGE_INTEGER t0 = now();
    armPhase(phase, t0);
    bool clean = sehStep(&c);
    watchdog_.disarm();
    double ms = msSince(t0);
    bool hasRet = phase == OLPAR_PREPARE || phase == OLPAR_INITIALIZE;
    olpar_status status = stepStatus(c, clean);
    if (status == OLPAR_OK && hasRet && c.ret == 0) status = OLPAR_RETURNED_ZERO;
    recordPhase(phase, status, ms, hasRet && clean ? &c.ret : nullptr, c.err,
                clean ? nullptr : &c.excCode, c.excAddr);
    afterPhase(phase);
    Snapshot snap = captureImage();
    writeDiffFile(phase, prevImage_, snap, lastMap_, false);
    writePageHashes(phase, snap);
    prevImage_ = std::move(snap);
    if (status == OLPAR_TIMEOUT) fail(OLPAR_EXIT_TIMEOUT, std::string("phase ") + olpar_phase_name(phase) + " timed out");
    if (status != OLPAR_OK && status != OLPAR_SKIPPED)
        fail(OLPAR_EXIT_PHASE_FAILED, std::string("phase ") + olpar_phase_name(phase) + " " +
                                          olpar_status_name(status) + (c.err[0] ? std::string(": ") + c.err : ""));
}

void Worker::settlePhase() {
    LARGE_INTEGER t0 = now();
    Sleep(opt_.settleMs);
    Snapshot snap = captureImage();
    PageSet vol = volatilePages(prevImage_, snap);
    {
        std::lock_guard<std::mutex> lk(stateMutex_);
        volatile_ = std::move(vol);
    }
    recordPhase(OLPAR_SETTLE, OLPAR_OK, msSince(t0), nullptr, {}, nullptr, 0);
    afterPhase(OLPAR_SETTLE);
    writePageHashes(OLPAR_SETTLE, snap);
    prevImage_ = std::move(snap);
}

void Worker::checkpoint() {
    if (imageMode()) imageCheckpoint_ = captureImage();
    Region arena{reinterpret_cast<uint8_t*>(OLPAR_ARENA_BASE), static_cast<size_t>(OLPAR_ARENA_SIZE)};
    arenaCheckpoint_ = Snapshot::capture(std::span<const Region>(&arena, 1));
}

int Worker::run() {
    ctx_.structSize = sizeof ctx_;
    ctx_.flags = opt_.coreOnly ? OLPAR_FLAG_CORE_ONLY : 0;
    ctx_.imagePath = imageMode() ? opt_.image.c_str() : nullptr;
    ctx_.gamePath = opt_.gamePath.c_str();
    ctx_.gameDir = opt_.gameDir.c_str();
    driverConfig_ = utf8(opt_.driverConfig);
    ctx_.driverConfig = driverConfig_.c_str();

    if (opt_.tier2Files) {
        std::string why;
        const auto out = resolveOutput(opt_.out, why);
        std::error_code ec;
        if (out) fs::create_directories(*out, ec);
        if (!out || ec) {
            emitLine(fatalRecord(OLPAR_EXIT_USAGE, out ? "cannot create --out" : why));
            return OLPAR_EXIT_USAGE;
        }
        opt_.out = out->wstring();
    }
    if (imageMode()) prepareImageFile();
    if (!SetCurrentDirectoryW(opt_.gameDir.c_str())) fail(OLPAR_EXIT_USAGE, "cannot enter --game-dir");
    SetEnvironmentVariableW(L"OPENLOADER_GAME_DIR", opt_.gameDir.c_str());

    loadPhase();
    if (imageMode()) {
        mapPhase();
        driverPhase(OLPAR_HOST);
        driverPhase(OLPAR_PREPARE);
        driverPhase(OLPAR_INITIALIZE);
        settlePhase();
    }
    {
        std::lock_guard<std::mutex> lk(stateMutex_);
        writeWorkerJson(OLPAR_EXIT_OK);
    }

    std::memset(reinterpret_cast<void*>(OLPAR_ARENA_BASE), 0, static_cast<size_t>(OLPAR_ARENA_SIZE));
    checkpoint();

    Value ready = Value::object();
    ready.set("k", Value::string("ready"));
    ready.set("label", Value::string(utf8(opt_.label)));
    ready.set("mode", Value::string(imageMode() ? "image" : "core-only"));
    ready.set("phases", phaseStatus_);
    emitLine(ready);

    if (opt_.serve) serve();
    return OLPAR_EXIT_OK;
}

bool readLine(std::string& line) {
    line.clear();
    char buf[65536];
    while (std::fgets(buf, sizeof buf, stdin)) {
        line += buf;
        if (!line.empty() && line.back() == '\n') break;
    }
    if (line.empty()) return false;
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
    return true;
}

void Worker::serve() {
    std::string line;
    while (readLine(line)) {
        if (line.find_first_not_of(" \t") == std::string::npos) continue;
        Value c;
        std::string err;
        if (!json::parse(line, c, &err)) {
            emitLine(badCase(Value(), "bad case line: " + err));
            continue;
        }
        try {
            emitLine(runCase(c));
        } catch (const CaseError& e) {
            arenaCheckpoint_.restore(nullptr);
            emitLine(badCase(c, e.why));
        }
    }
}

Value Worker::badCase(const Value& c, const std::string& reason) const {
    const Value* id = c.find("case");
    Value r = Value::object();
    r.set("k", Value::string("result"));
    r.set("case", Value::string(id && id->type() == Type::String ? id->asString() : std::string()));
    r.set("label", Value::string(utf8(opt_.label)));
    r.set("status", Value::string("bad_case"));
    r.set("reason", Value::string(reason));
    r.set("ms", Value::number(0));
    return r;
}

uint64_t Worker::placeArg(const void* data, size_t size) {
    uint64_t addr = layout_.place(data, size, 16);
    if (!addr) throw CaseError{"arguments do not fit the arena"};
    return addr;
}

Value Worker::runCase(const Value& c) {
    if (c.type() != Type::Object || !c.find("k") || c.find("k")->type() != Type::String ||
        c.find("k")->asString() != "case")
        throw CaseError{"not a case record"};
    const std::string caseId = member(c, "case", Type::String).asString();
    const int64_t ord = member(c, "ord", Type::Int).asInt();
    if (ord < 1 || ord > 0xFFFF) throw CaseError{"ord out of range"};
    const Value* preludeV = c.find("prelude");
    const bool prelude = preludeV && preludeV->type() == Type::Bool && preludeV->asBool();
    const Value& args = member(c, "args", Type::Array);
    if (args.items().size() > kMaxArgs) throw CaseError{"more than 12 arguments"};
    static const Value kNoBufs = Value::object();
    const Value* bufsV = c.find("bufs");
    const Value& bufs = bufsV ? *bufsV : kNoBufs;
    if (bufs.type() != Type::Object) throw CaseError{"case field 'bufs' mistyped"};
    const Value& ret = member(c, "ret", Type::Object);
    const std::string retKind = member(ret, "kind", Type::String).asString();
    const Value* retSizeV = ret.find("size");
    const size_t retSize = retSizeV && retSizeV->type() == Type::Int && retSizeV->asInt() > 0
                               ? static_cast<size_t>(retSizeV->asInt())
                               : 0;

    Value result = Value::object();
    result.set("k", Value::string("result"));
    result.set("case", Value::string(caseId));
    result.set("label", Value::string(utf8(opt_.label)));

    void* fn = reinterpret_cast<void*>(GetProcAddress(core(), MAKEINTRESOURCEA(static_cast<WORD>(ord))));
    if (!fn) {
        result.set("status", Value::string("missing_export"));
        result.set("ms", Value::number(0));
        return result;
    }

    layout_ = preludeLayout_;
    std::vector<PlacedBuf> placed;
    auto placeBuf = [&](const std::string& name) -> uint64_t {
        for (const auto& p : placed)
            if (p.name == name) return p.addr;
        const Value* b = bufs.find(name);
        if (!b || b->type() != Type::Object) throw CaseError{"unknown buf " + name};
        const int64_t size = member(*b, "size", Type::Int).asInt();
        std::vector<uint8_t> bytes;
        if (size < 0 || !json::parseHexBytes(member(*b, "hex", Type::String).asString(), bytes) ||
            bytes.size() > static_cast<uint64_t>(size))
            throw CaseError{"bad buf " + name};
        bytes.resize(static_cast<size_t>(size));
        uint64_t addr = placeArg(bytes.data(), bytes.size());
        placed.push_back({name, addr, bytes.size()});
        return addr;
    };

    PackedArgs packed;
    for (size_t i = 0; i < args.items().size(); ++i) {
        const Value& a = args.items()[i];
        if (a.type() != Type::Object) throw CaseError{"argument is not an object"};
        const std::string kind = member(a, "k", Type::String).asString();
        uint64_t v = 0;
        if (kind == "int") {
            v = hexMember(a, "v");
        } else if (kind == "f64" || kind == "f32") {
            v = hexMember(a, "v");
            if (kind == "f32" && v > 0xFFFFFFFFull) throw CaseError{"f32 bits wider than 32"};
            if (i < kFloatRegArgs) packed.dbl[i] = v;
        } else if (kind == "cstr") {
            const std::string& s = member(a, "s", Type::String).asString();
            v = placeArg(s.c_str(), s.size() + 1);
        } else if (kind == "wstr") {
            std::wstring w = widen(member(a, "s", Type::String).asString());
            v = placeArg(w.c_str(), (w.size() + 1) * sizeof(wchar_t));
        } else if (kind == "buf") {
            v = placeBuf(member(a, "buf", Type::String).asString());
        } else if (kind == "img") {
            if (!imageMode()) throw CaseError{"img argument in core-only mode"};
            uint64_t rva = hexMember(a, "rva");
            if (rva >= mapped_.sizeOfImage) throw CaseError{"img rva outside the image"};
            v = reinterpret_cast<uint64_t>(mapped_.base) + rva;
        } else if (kind != "null") {
            throw CaseError{"unknown argument kind " + kind};
        }
        packed.ints[i] = v;
    }
    for (const auto& m : bufs.members()) placeBuf(m.first);

    LARGE_INTEGER t0 = now();
    const Value label = Value::string(utf8(opt_.label));
    watchdog_.arm(opt_.callTimeoutMs, [caseId, label, t0] {
        Value r = Value::object();
        r.set("k", Value::string("result"));
        r.set("case", Value::string(caseId));
        r.set("label", label);
        r.set("status", Value::string("timeout"));
        r.set("ms", Value::number(msSince(t0)));
        emitLine(r);
        terminateWith(OLPAR_EXIT_TIMEOUT);
    });
    CallOutcome out = guardedInvoke(fn, packed);
    watchdog_.disarm();
    double ms = msSince(t0);
    const MemMap map = memmap();

    if (out.exception) {
        AddrRef ref = classify(map, out.address);
        Value exc = Value::object();
        exc.set("code", Value::string(json::hex(out.code)));
        exc.set("space", Value::string(excSpace(ref.space)));
        bool hasRva = ref.space == Space::Core || ref.space == Space::Image;
        exc.set("rva", hasRva ? Value::string(json::hex(ref.offset)) : Value());
        result.set("status", Value::string("exception"));
        result.set("exc", std::move(exc));
    } else {
        result.set("status", Value::string("ok"));
        result.set("rax", Value::string(json::hex(out.rax)));
        result.set("xmm0", Value::string(json::hex(out.xmm0)));
        const bool pointerKind = retKind == "ptr" || retKind == "cstr" || retKind == "wstr" || retKind == "fixed";
        if (pointerKind) {
            AddrRef ref = classify(map, out.rax);
            Value rp = Value::object();
            rp.set("space", Value::string(retSpace(ref.space)));
            bool hasRva = ref.space == Space::Image || ref.space == Space::Arena || ref.space == Space::Core;
            rp.set("rva", hasRva ? Value::string(json::hex(ref.offset)) : Value());
            rp.set("ord", ref.space == Space::Core && ref.ord >= 0 ? Value::integer(ref.ord) : Value());
            result.set("ret_ptr", std::move(rp));
            Value deref;
            if (retKind != "ptr" &&
                (ref.space == Space::Image || ref.space == Space::Arena || ref.space == Space::Heap)) {
                size_t want = retKind == "fixed" && retSize ? std::min(retSize, kMaxDeref) : kMaxDeref;
                std::vector<uint8_t> bytes = safeRead(out.rax, want);
                if (retKind == "cstr") {
                    auto nul = std::find(bytes.begin(), bytes.end(), uint8_t{0});
                    bytes.erase(nul, bytes.end());
                } else if (retKind == "wstr") {
                    size_t i = 0;
                    while (i + 1 < bytes.size() && (bytes[i] || bytes[i + 1])) i += 2;
                    bytes.resize(i);
                }
                if (!bytes.empty() || ref.space != Space::Heap) deref = Value::string(json::hexBytes(bytes.data(), bytes.size()));
            }
            result.set("ret_deref", std::move(deref));
        } else {
            result.set("ret_ptr", Value());
            result.set("ret_deref", Value());
        }
    }

    Value bufsOut = Value::object();
    for (const auto& p : placed) {
        std::vector<uint8_t> bytes = safeRead(p.addr, p.size);
        bufsOut.set(p.name, Value::string(json::hexBytes(bytes.data(), bytes.size())));
    }
    result.set("bufs", std::move(bufsOut));

    if (imageMode()) {
        Snapshot after = captureImage();
        std::vector<WriteRun> writes;
        std::vector<ProtectChange> protects;
        imageCheckpoint_.diff(after, writes, protects, &volatile_);
        const uint64_t base = reinterpret_cast<uint64_t>(mapped_.base);
        Value iw = Value::array();
        for (size_t i = 0; i < writes.size() && i < kMaxResultWrites; ++i) {
            const WriteRun& run = writes[i];
            const uint64_t addr = reinterpret_cast<uint64_t>(run.addr);
            Value w = Value::object();
            w.set("rva", Value::string(json::hex(addr - base)));
            w.set("old", Value::string(json::hexBytes(run.oldBytes.data(), run.oldBytes.size())));
            w.set("new", Value::string(json::hexBytes(run.newBytes.data(), run.newBytes.size())));
            if (run.bulk) {
                w.set("len", Value::integer(static_cast<int64_t>(run.len)));
                w.set("fnv_new", Value::string(json::hex(run.fnvNew)));
                w.set("slots", Value::array());
            } else {
                CtxWindow ctx = ctxWindow(addr, run.len, base + mapped_.sizeOfImage);
                w.set("ctx_rva", Value::string(json::hex(ctx.addr - base)));
                w.set("ctx", Value::string(json::hexBytes(ctx.bytes.data(), ctx.bytes.size())));
                w.set("slots", slotsOf(ctx, base, map));
            }
            iw.push(std::move(w));
        }
        result.set("image_writes", std::move(iw));
        result.set("image_writes_total", Value::integer(static_cast<int64_t>(writes.size())));
    }
    result.set("ms", Value::number(ms));

    if (prelude) {
        checkpoint();
        preludeLayout_ = layout_;
    } else {
        if (imageMode()) imageCheckpoint_.restore(&volatile_);
        arenaCheckpoint_.restore(nullptr);
    }
    return result;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    int protoFd = _dup(_fileno(stdout));
    g_out = protoFd >= 0 ? _fdopen(protoFd, "wb") : nullptr;
    if (!g_out) {
        std::fputs("ol_parity_worker: cannot duplicate stdout\n", stderr);
        return OLPAR_EXIT_USAGE;
    }
    _dup2(_fileno(stderr), _fileno(stdout));
    SetStdHandle(STD_OUTPUT_HANDLE, GetStdHandle(STD_ERROR_HANDLE));
    _setmode(_fileno(stdin), _O_BINARY);

    Options opt;
    std::string why;
    if (!parseOptions(argc, argv, opt, why)) {
        emitLine(fatalRecord(OLPAR_EXIT_USAGE, why));
        std::fprintf(stderr,
                     "usage: ol_parity_worker --label L --driver handoff|<dll> [--driver-config S] --core <dll>\n"
                     "  (--image <pe> --image-sha256 H --import-name <dll> | --core-only) --game-dir <dir>\n"
                     "  [--game-path <w>] --out <dir> [--serve] [--settle-ms N] [--phase-timeout-ms N]\n"
                     "  [--call-timeout-ms N] [--no-tier2-files]\n");
        std::fflush(g_out);
        return OLPAR_EXIT_USAGE;
    }
    static Worker worker(std::move(opt));
    terminateWith(worker.run());
}
