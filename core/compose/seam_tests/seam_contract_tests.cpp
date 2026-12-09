// Seam contract tests for Sm-MVP. Portable C++20, no OS calls, no image.
// Each test names the contract or gap ID it pins. Build on any platform:
//   g++ -std=c++20 -Isdk/include -Icore/include -Icore/compose
//       core/compose/seam_tests/seam_contract_tests.cpp -pthread
// Under CMake (Windows / msvc-wine) it is the SEAM-labelled ctest
// `seam.contract`.

#include <openloader/host/attach.h>
#include <openloader/host/diagnostics.h>

#include <openloader_internal/attach_contract.h>
#include <openloader_internal/compat_adapter.h>
#include <openloader_internal/hook_service.h>
#include <openloader_internal/registry.h>
#include <openloader_internal/thread_queue.h>

#include "compose.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

using namespace openloader::internal;

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        ++g_checks;                                                                    \
        if (!(cond)) {                                                                 \
            ++g_failures;                                                              \
            std::printf("  FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond);            \
        }                                                                              \
    } while (0)

struct TestCase {
    const char* name;
    void (*fn)();
};

// A host's v1 input, valid by default.
struct HostInput {
    std::array<unsigned char, 4096> image{}; // all zero: no PE header at all
    ol_host_attach_info info{};
    ol_host_services services{};
    ol_core_callbacks callbacks{};

    HostInput() {
        info.structSize = OL_HOST_ATTACH_INFO_V1_SIZE;
        info.interfaceVersion = OL_HOST_ATTACH_INTERFACE_VERSION;
        info.moduleBase = image.data();
        info.moduleSize = image.size();
        info.imageKey = "fakegame-phase0-x64";
        info.manifestPath = "manifests/fakegame";
        info.configPath = nullptr;
        info.pluginDir = "";
        info.imageHash = nullptr;
        services.structSize = OL_HOST_SERVICES_V1_SIZE;
        callbacks.structSize = OL_CORE_CALLBACKS_V1_SIZE;
    }

    int32_t check() const { return checkAttachInputs(&info, &services, &callbacks).status; }
};

constexpr const char* kHashA = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
constexpr const char* kHashB = "f123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

// ---- Freeze item 1: structSize growth ----------------------------------------

void structSizeGrowth() {
    static_assert(OL_HOST_ATTACH_INFO_V1_SIZE <= sizeof(ol_host_attach_info));
    static_assert(OL_HOST_SERVICES_V1_SIZE <= sizeof(ol_host_services));
    static_assert(OL_CORE_CALLBACKS_V1_SIZE <= sizeof(ol_core_callbacks));
    static_assert(offsetof(ol_host_attach_info, structSize) == 0);
    static_assert(offsetof(ol_host_services, structSize) == 0);
    static_assert(offsetof(ol_core_callbacks, structSize) == 0);

    HostInput ok;
    CHECK(ok.check() == OL_OK);

    // Older/smaller structs are refused, each one on its own.
    HostInput small1;
    small1.info.structSize = OL_HOST_ATTACH_INFO_V1_SIZE - 8u; // the pre-v1 draft size
    CHECK(small1.check() == OL_ERR_BAD_STRUCT_SIZE);
    HostInput small2;
    small2.services.structSize = 4u;
    CHECK(small2.check() == OL_ERR_BAD_STRUCT_SIZE);
    HostInput small3;
    small3.callbacks.structSize = 0u;
    CHECK(small3.check() == OL_ERR_BAD_STRUCT_SIZE);

    // A newer host with larger structs works.
    struct GrownInfo { ol_host_attach_info v1; const char* futureField; } grownInfo{};
    struct GrownServices { ol_host_services v1; void* futureBackend; } grownServices{};
    struct GrownCallbacks { ol_core_callbacks v1; void* futureCallback; } grownCallbacks{};
    HostInput base;
    grownInfo.v1 = base.info;
    grownInfo.v1.structSize = sizeof(GrownInfo);
    grownInfo.futureField = "ignored";
    grownServices.v1 = base.services;
    grownServices.v1.structSize = sizeof(GrownServices);
    grownServices.futureBackend = &grownServices;
    grownCallbacks.v1.structSize = sizeof(GrownCallbacks);
    grownCallbacks.futureCallback = &grownCallbacks;
    CHECK(checkAttachInputs(&grownInfo.v1, &grownServices.v1, &grownCallbacks.v1).status == OL_OK);

    // The core copies only what it knows; a missing tail is absent.
    const ol_host_services snap = snapshotServices(grownServices.v1);
    CHECK(snap.structSize == sizeof(ol_host_services));
    ol_host_services shortHost{};
    shortHost.structSize = OL_HOST_SERVICES_V1_SIZE;
    CHECK(OL_STRUCT_HAS_FIELD(&shortHost, ol_host_services, vfsRead));
    shortHost.structSize = OL_HOST_SERVICES_V1_SIZE - static_cast<uint32_t>(sizeof(void*));
    CHECK(!OL_STRUCT_HAS_FIELD(&shortHost, ol_host_services, vfsRead));

    // Callbacks: written only where both sides fit; the host's tail untouched.
    ol_core_callbacks core{};
    core.onShutdown = [](void) noexcept {};
    writeCallbacks(grownCallbacks.v1, core);
    CHECK(grownCallbacks.v1.structSize == sizeof(ol_core_callbacks));
    CHECK(grownCallbacks.v1.onShutdown == core.onShutdown);
    CHECK(grownCallbacks.futureCallback == &grownCallbacks);

    // On error every callback the host sees is null; structSize is kept.
    ol_core_callbacks dirty{};
    dirty.structSize = OL_CORE_CALLBACKS_V1_SIZE;
    dirty.onFrame = [](uint64_t) noexcept {};
    clearCallbacks(&dirty);
    CHECK(dirty.onFrame == nullptr && dirty.structSize == OL_CORE_CALLBACKS_V1_SIZE);
    clearCallbacks(nullptr);
}

// ---- Freeze item 2: no exception crosses the C ABI ----------------------------

void noExceptionsAcrossAbi() {
    static_assert(noexcept(ol_host_get_interface_version()));
    static_assert(noexcept(ol_host_attach(nullptr, nullptr, nullptr)));
    static_assert(noexcept(ol_host_detach()));
    static_assert(noexcept(ol_host_get_stats(nullptr)));
    static_assert(std::is_nothrow_invocable_v<ol_frame_cb, uint64_t>);
    static_assert(std::is_nothrow_invocable_v<ol_ui_frame_cb, uint64_t>);
    static_assert(std::is_nothrow_invocable_v<ol_game_lifecycle_cb, uint32_t>);
    static_assert(std::is_nothrow_invocable_v<ol_shutdown_cb>);
    static_assert(std::is_nothrow_invocable_v<ol_task_fn, void*>);
    static_assert(std::is_nothrow_invocable_v<ol_host_attach_fn, const ol_host_attach_info*,
                                              const ol_host_services*, ol_core_callbacks*>);
    static_assert(std::is_nothrow_invocable_v<ol_host_detach_fn>);
    static_assert(std::is_nothrow_invocable_v<ol_host_get_interface_version_fn>);
    static_assert(std::is_nothrow_invocable_v<compat::UnsupportedLogFn, void*, const char*>);
    static_assert(std::is_nothrow_invocable_v<TaskFn, void*, TaskDisposition>);
    static_assert(std::is_nothrow_invocable_v<openloader::compose::ComposeFn, openloader::compose::ComposeContext&>);
    CHECK(true);
}

// ---- Freeze item 3: no PE header requirement ----------------------------------

void noPeHeaderRequired() {
    HostInput input; // image is all zero bytes: no MZ, no PE
    CHECK(input.check() == OL_OK);
    // Bounds come from moduleSize only.
    CHECK(entryInBounds(0, 16, input.info.moduleSize));
    CHECK(entryInBounds(4096 - 8, 8, input.info.moduleSize));
    CHECK(!entryInBounds(4096 - 7, 8, input.info.moduleSize));
    CHECK(!entryInBounds(0xFFFFFFFFu, 2, 0x100000000ull)); // no 32-bit wrap
    CHECK(entryInBounds(0xFFFFFFFFu, 1, 0x100000000ull));
    CHECK(!entryInBounds(0, 0, input.info.moduleSize));
    HostInput overflow;
    overflow.info.moduleBase = reinterpret_cast<void*>(UINTPTR_MAX - 15);
    overflow.info.moduleSize = 32;
    CHECK(overflow.check() == OL_ERR_INVALID_ARG);
}

// ---- Freeze item 4 + [LH-22]: image identity -----------------------------------

void imageIdentityLh22() {
    CHECK(isValidImageHash(""));
    CHECK(isValidImageHash(kHashA));
    CHECK(!isValidImageHash("0123"));
    std::string upper(kHashA);
    std::transform(upper.begin(), upper.end(), upper.begin(), [](char c) { return c >= 'a' && c <= 'f' ? char(c - 32) : c; });
    CHECK(!isValidImageHash(upper));

    HostInput none; // NULL hash
    CHECK(none.check() == OL_OK);
    HostInput empty;
    empty.info.imageHash = "";
    CHECK(empty.check() == OL_OK);
    HostInput good;
    good.info.imageHash = kHashA;
    CHECK(good.check() == OL_OK);
    HostInput bad;
    bad.info.imageHash = upper.c_str();
    CHECK(bad.check() == OL_ERR_INVALID_ARG);

    CHECK(checkImageIdentity("k", "", "k", "") == IdentityVerdict::Match);
    CHECK(checkImageIdentity("k", kHashA, "k", "") == IdentityVerdict::Match);
    CHECK(checkImageIdentity("k", kHashA, "k", kHashA) == IdentityVerdict::Match);
    CHECK(checkImageIdentity("k", "", "k", kHashA) == IdentityVerdict::HashMissing);
    CHECK(checkImageIdentity("k", kHashB, "k", kHashA) == IdentityVerdict::HashMismatch);
    CHECK(checkImageIdentity("other", kHashA, "k", kHashA) == IdentityVerdict::KeyMismatch);

    ImageIdentity id{};
    CHECK(id.manifest == ManifestState::NotLoaded && !id.hashPinned);
}

// ---- Other attach input rules ---------------------------------------------------

void attachInputRules() {
    CHECK(checkAttachInputs(nullptr, nullptr, nullptr).status == OL_ERR_INVALID_ARG);
    for (const uint32_t v : {0u, 2u, 999u}) {
        HostInput in;
        in.info.interfaceVersion = v;
        CHECK(in.check() == OL_ERR_UNSUPPORTED_VERSION);
    }
    HostInput reserved;
    reserved.services.reserved = 1;
    CHECK(reserved.check() == OL_ERR_INVALID_ARG);
    HostInput noBase;
    noBase.info.moduleBase = nullptr;
    CHECK(noBase.check() == OL_ERR_INVALID_ARG);
    HostInput noSize;
    noSize.info.moduleSize = 0;
    CHECK(noSize.check() == OL_ERR_INVALID_ARG);
    HostInput noManifest;
    noManifest.info.manifestPath = "";
    CHECK(noManifest.check() == OL_ERR_INVALID_ARG);
    for (const char* key : {"", "has space", "slash/key", "\xc3\xa9"}) {
        HostInput in;
        in.info.imageKey = key;
        CHECK(in.check() == OL_ERR_INVALID_ARG);
    }
    const std::string key64(64, 'k');
    const std::string key65(65, 'k');
    HostInput k64;
    k64.info.imageKey = key64.c_str();
    CHECK(k64.check() == OL_OK);
    HostInput k65;
    k65.info.imageKey = key65.c_str();
    CHECK(k65.check() == OL_ERR_INVALID_ARG);
    // Status values are frozen.
    static_assert(OL_OK == 0 && OL_ERR_INVALID_ARG == -1 && OL_ERR_BAD_STRUCT_SIZE == -2 &&
                  OL_ERR_UNSUPPORTED_VERSION == -3 && OL_ERR_ALREADY_ATTACHED == -4 && OL_ERR_NOT_ATTACHED == -5 &&
                  OL_ERR_INTERNAL == -6 && OL_ERR_NOT_FOUND == -7 && OL_ERR_BUFFER_TOO_SMALL == -8 &&
                  OL_ERR_UNAVAILABLE == -9);
    static_assert(OL_HOST_ATTACH_INTERFACE_VERSION == 1u);
    static_assert(OL_HOST_STATS_V1_SIZE <= sizeof(ol_host_stats));
}

// ---- Schema v2 entry rules ----------------------------------------------------

void manifestEntryRules() {
    CHECK(isValidEntryName("site_frame"));
    CHECK(isValidEntryName("boot.attach-1"));
    CHECK(!isValidEntryName(""));
    CHECK(!isValidEntryName("a b"));
    CHECK(!isValidEntryName(std::string(65, 'a')));
    CHECK(isValidSectionName("core"));
    CHECK(isValidSectionName("data_items"));
    CHECK(!isValidSectionName("Core"));
    CHECK(!isValidSectionName("1core"));
    CHECK(!isValidSectionName("core-x"));

    ImageSide side{};
    CHECK(parseSide("client", side) && side == ImageSide::Client);
    CHECK(parseSide("fakegame", side) && side == ImageSide::Fakegame);
    CHECK(!parseSide("server", side));
    SiteKind kind{};
    CHECK(parseKind("function", kind) && kind == SiteKind::Function);
    CHECK(parseKind("iat_slot", kind) && kind == SiteKind::IatSlot);
    CHECK(parseKind("pointer_slot", kind) && kind == SiteKind::PointerSlot);
    CHECK(!parseKind("data", kind));

    std::array<uint8_t, 16> mask{};
    CHECK(parseMask("", 16, mask) == 16);
    CHECK(parseMask("ffffffffffffffff0000000000000000", 16, mask) == 8);
    CHECK(mask[7] == 0xFF && mask[8] == 0x00);
    CHECK(parseMask("ff", 16, mask) == -1);                               // wrong length
    CHECK(parseMask("FFFFFFFFFFFFFFFF0000000000000000", 16, mask) == -1); // upper case
    CHECK(parseMask("ffffffffffffffff0000000000000001", 16, mask) == -1); // not 00/ff
    CHECK(parseMask("", 0, mask) == -1);

    CHECK(entryShapeOk(SiteKind::Function, 24, 24));
    CHECK(entryShapeOk(SiteKind::Function, 24, 8));
    CHECK(!entryShapeOk(SiteKind::Function, 24, 7));
    CHECK(!entryShapeOk(SiteKind::Function, 4, 4));
    CHECK(entryShapeOk(SiteKind::PointerSlot, 8, 0));
    CHECK(!entryShapeOk(SiteKind::IatSlot, 16, 16));
    CHECK(!entryShapeOk(SiteKind::Function, 24, -1));

    const std::array<uint8_t, 4> bytes{0x12, 0x34, 0x56, 0x78};
    const std::array<uint8_t, 4> m{0xFF, 0x00, 0xFF, 0x00};
    std::array<uint8_t, 4> out{};
    applyMask(bytes, m, out);
    CHECK(out[0] == 0x12 && out[1] == 0x00 && out[2] == 0x56 && out[3] == 0x00);
}

// ---- [LH-01] [LH-02] chain order and admission ----------------------------------

void chainOrderLh01Lh02() {
    // The walking-skeleton chain: before(10) + after(20).
    std::vector<LinkOrderKey> keys{
        {HookPlacement::Replace, 0, 1},
        {HookPlacement::After, 20, 2},
        {HookPlacement::Before, 10, 3},
        {HookPlacement::Before, 10, 4},
        {HookPlacement::Before, -5, 5},
    };
    std::sort(keys.begin(), keys.end(), runsOuter);
    CHECK(keys[0].priority == -5);
    CHECK(keys[1].sequence == 3 && keys[2].sequence == 4); // tie: install order
    CHECK(keys[3].placement == HookPlacement::After);
    CHECK(keys[4].placement == HookPlacement::Replace); // innermost, next to original

    const std::vector<LinkRule> empty;
    const std::vector<LinkRule> one{{HookPlacement::Before, false}};
    const std::vector<LinkRule> withReplace{{HookPlacement::Replace, false}};
    const std::vector<LinkRule> exclusive{{HookPlacement::Replace, true}};
    CHECK(admitLink(empty, {HookPlacement::Before, false}) == HookStatus::Ok);
    CHECK(admitLink(one, {HookPlacement::After, false}) == HookStatus::Ok); // several plugins per site
    CHECK(admitLink(empty, {HookPlacement::Replace, true}) == HookStatus::Ok);
    CHECK(admitLink(one, {HookPlacement::Replace, true}) == HookStatus::SiteNotEmpty);
    CHECK(admitLink(exclusive, {HookPlacement::Before, false}) == HookStatus::ExclusiveHeld);
    CHECK(admitLink(withReplace, {HookPlacement::Replace, false}) == HookStatus::ReplaceHeld);
    CHECK(admitLink(withReplace, {HookPlacement::Before, false}) == HookStatus::Ok);
}

// ---- [LH-03] per-link owner and chain query shape ----------------------------------

void chainQueryShapeLh03() {
    HookLinkInfo info{};
    static_assert(std::is_same_v<decltype(info.owner), OwnerToken>);
    static_assert(std::is_same_v<decltype(info.id), HookLinkId>);
    CHECK(info.ownerName.size() == 64 && info.ownerName[0] == '\0');
    // queryChain(site, out, capacity) -> total count, const and noexcept.
    using QueryFn = size_t (HookService::*)(std::string_view, HookLinkInfo*, size_t) const noexcept;
    QueryFn q = &HookService::queryChain;
    CHECK(q != nullptr);
    HookRequest request{};
    CHECK(request.owner == kCoreOwner && request.next == nullptr);
}

// ---- [LH-13] in-flight tracking: unload waits ----------------------------------------

void inFlightLh13() {
    // 4 threads x 20k calls through one gate; removal closes it mid-run and
    // waits; once idle no call is inside and new calls bypass.
    InFlightGate gate;
    std::atomic<uint64_t> entered{0};
    std::atomic<uint64_t> bypassed{0};
    std::atomic<int64_t> inside{0};
    std::atomic<bool> violation{false};
    std::atomic<bool> closedSeen{false};
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&] {
            for (int i = 0; i < 20000; ++i) {
                if (gate.tryEnter()) {
                    inside.fetch_add(1);
                    if (closedSeen.load() && gate.inFlight() == 0) violation = true;
                    entered.fetch_add(1);
                    inside.fetch_sub(1);
                    gate.leave();
                } else {
                    bypassed.fetch_add(1);
                }
            }
        });
    }
    while (entered.load() < 1000) std::this_thread::yield();
    gate.close();
    closedSeen = true;
    CHECK(gate.waitIdle(std::chrono::steady_clock::now() + std::chrono::seconds(10)));
    CHECK(gate.inFlight() == 0);
    CHECK(inside.load() == 0);
    CHECK(!gate.tryEnter());
    for (auto& th : threads) th.join();
    CHECK(entered.load() + bypassed.load() == 80000u);
    CHECK(!violation.load());

    // A call that stays inside past the budget: removal reports not idle.
    InFlightGate busy;
    CHECK(busy.tryEnter());
    busy.close();
    CHECK(!busy.waitIdle(std::chrono::steady_clock::now() + std::chrono::milliseconds(20)));
    CHECK(busy.inFlight() == 1);
    std::thread releaser([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        busy.leave();
    });
    CHECK(busy.waitIdle(std::chrono::steady_clock::now() + std::chrono::seconds(10)));
    releaser.join();
}

// ---- [LH-21] thread identity ------------------------------------------------------------

void threadIdentityLh21() {
    ThreadRoleLatch game;
    CHECK(!game.latched());
    CHECK(!game.is());
    CHECK(game.enter() == ThreadRoleLatch::Result::Latched);
    CHECK(game.enter() == ThreadRoleLatch::Result::Matched);
    CHECK(game.is());
    ThreadRoleLatch::Result other = ThreadRoleLatch::Result::Latched;
    bool otherIs = true;
    std::thread th([&] {
        other = game.enter();
        otherIs = game.is();
    });
    th.join();
    CHECK(other == ThreadRoleLatch::Result::Mismatch);
    CHECK(!otherIs);
    game.reset();
    CHECK(!game.latched() && !game.is());

    static_assert(static_cast<uint8_t>(ThreadRole::Game) != static_cast<uint8_t>(ThreadRole::Ui));
    Task task{};
    CHECK(task.fn == nullptr && task.owner == kCoreOwner);
}

// ---- Registry typing ------------------------------------------------------------------

class TestRegistry final : public Registry {
public:
    bool publish(ComponentId id, uint32_t version, void* iface) noexcept override {
        if (iface == nullptr) return false;
        for (auto& e : entries_) {
            if (e.id == id) return false;
        }
        entries_.push_back({id, version, iface});
        return true;
    }
    void* find(ComponentId id, uint32_t minVersion) const noexcept override {
        for (const auto& e : entries_) {
            if (e.id == id && e.version >= minVersion) return e.iface;
        }
        return nullptr;
    }
    void withdraw(ComponentId id) noexcept override {
        std::erase_if(entries_, [&](const Entry& e) { return e.id == id; });
    }
    void setCapability(Capability, Availability a, const char* d) noexcept override { last_ = a; detail_ = d; }
    Availability capability(Capability) const noexcept override { return last_; }
    const char* capabilityDetail(Capability) const noexcept override { return detail_; }

private:
    struct Entry { ComponentId id; uint32_t version; void* iface; };
    std::vector<Entry> entries_;
    Availability last_ = Availability::NotSupplied;
    const char* detail_ = nullptr;
};

struct FakeTables final : compat::ServiceTableSource {
    int calls = 0;
    compat::QueryResult query(const void*, uint32_t id, uint32_t, const void** service) noexcept override {
        ++calls;
        static const int table = 0;
        *service = id == 1 ? &table : nullptr;
        return id == 1 ? compat::QueryResult::Success : compat::QueryResult::Unavailable;
    }
};

void registryTyping() {
    static_assert(RegistryInterface<HostServices>);
    static_assert(RegistryInterface<ThreadQueues>);
    static_assert(RegistryInterface<ManifestStore>);
    static_assert(RegistryInterface<HookService>);
    static_assert(RegistryInterface<compat::ServiceTableSource>);
    static_assert(RegistryInterface<compat::CompatAdapter>);
    TestRegistry reg;
    FakeTables tables;
    CHECK(reg.capability(Capability::Hooks) == Availability::NotSupplied);
    CHECK(reg.publishAs<compat::ServiceTableSource>(tables));
    CHECK(!reg.publishAs<compat::ServiceTableSource>(tables)); // once per id
    CHECK(reg.findAs<compat::ServiceTableSource>() == &tables);
    CHECK(reg.find(ComponentId::ServiceTables, 2) == nullptr); // version gate
    reg.withdraw(ComponentId::ServiceTables);
    CHECK(reg.findAs<compat::ServiceTableSource>() == nullptr);
    CHECK(availabilityName(Availability::Refused) == "refused");
}

// ---- ABI 4/5 compat: MVP set and the unsupported answer ----------------------------------

void compatUnsupportedAnswer() {
    std::vector<uint32_t> mvp;
    for (uint32_t id = 0; id <= 30; ++id) {
        if (compat::isMvpServiceId(id)) mvp.push_back(id);
    }
    CHECK((mvp == std::vector<uint32_t>{1, 2, 9, 10, 13, 19, 21}));
    CHECK(compat::isDefinedServiceId(4, 21) && !compat::isDefinedServiceId(4, 22));
    CHECK(compat::isDefinedServiceId(5, 24) && !compat::isDefinedServiceId(5, 25));
    CHECK(!compat::isDefinedServiceId(3, 1));

    char line[64];
    CHECK(compat::formatUnsupportedLine(line, sizeof(line), 7, "sample") == std::strlen("OL-UNSUPPORTED 7 plugin=sample"));
    CHECK(std::strcmp(line, "OL-UNSUPPORTED 7 plugin=sample") == 0);
    char tiny[5];
    compat::formatUnsupportedLine(tiny, sizeof(tiny), 7, "x");
    CHECK(std::strcmp(tiny, "OL-U") == 0);

    struct Log { std::vector<std::string> lines; } log;
    auto sink = [](void* user, const char* text) noexcept { static_cast<Log*>(user)->lines.emplace_back(text); };
    FakeTables tables;
    compat::UnsupportedLogOnce once;
    const int ctx = 0;
    const void* service = &ctx;

    // Every non-MVP id of both ABIs: no table, Unavailable, one line each.
    for (uint32_t abi : {4u, 5u}) {
        const uint32_t last = abi == 4 ? 21u : 24u;
        for (uint32_t id = 1; id <= last; ++id) {
            if (compat::isMvpServiceId(id)) continue;
            service = &ctx;
            const auto r = compat::routeServiceQuery(&tables, once, sink, &log, &ctx, "p", abi, id, 1, &service);
            CHECK(r == compat::QueryResult::Unavailable);
            CHECK(service == nullptr);
        }
    }
    CHECK(tables.calls == 0);
    CHECK(log.lines.size() == 17u); // 14 ABI 4 ids + 22, 23, 24; repeats not logged
    CHECK(log.lines.front() == "OL-UNSUPPORTED 3 plugin=p");
    CHECK(log.lines.back() == "OL-UNSUPPORTED 24 plugin=p");
    (void)compat::routeServiceQuery(&tables, once, sink, &log, &ctx, "q", 4, 3, 1, &service);
    CHECK(log.lines.size() == 18u); // another plugin logs its own line

    // MVP ids go to the provider tables.
    CHECK(compat::routeServiceQuery(&tables, once, sink, &log, &ctx, "p", 4, 1, 1, &service) == compat::QueryResult::Success);
    CHECK(service != nullptr && tables.calls == 1);
    // Ids the ABI does not define, and bad arguments.
    CHECK(compat::routeServiceQuery(&tables, once, sink, &log, &ctx, "p", 4, 22, 1, &service) == compat::QueryResult::UnknownService);
    CHECK(service == nullptr);
    CHECK(compat::routeServiceQuery(&tables, once, sink, &log, &ctx, "p", 4, 99, 1, &service) == compat::QueryResult::UnknownService);
    CHECK(compat::routeServiceQuery(&tables, once, sink, &log, &ctx, "p", 4, 1, 1, nullptr) == compat::QueryResult::InvalidArgument);
    CHECK(compat::routeServiceQuery(&tables, once, sink, &log, nullptr, "p", 4, 1, 1, &service) == compat::QueryResult::InvalidArgument);
    once.reset();
    (void)compat::routeServiceQuery(&tables, once, sink, &log, &ctx, "p", 4, 3, 1, &service);
    CHECK(log.lines.size() == 19u); // new session logs again
}

// ---- Composition order ----------------------------------------------------------------

void composeOrder() {
    using namespace openloader::compose;
    static_assert(std::size(kComposeOrder) == 4);
    static_assert(kComposeOrder[0].lane == Lane::Boot);
    static_assert(kComposeOrder[1].lane == Lane::Runtime);
    static_assert(kComposeOrder[2].lane == Lane::Host);
    static_assert(kComposeOrder[3].lane == Lane::Compat);
    static_assert(publisherOf(ComponentId::HostServices) == Lane::Boot);
    static_assert(publisherOf(ComponentId::HookService) == Lane::Runtime);
    static_assert(publisherOf(ComponentId::ServiceTables) == Lane::Host);
    static_assert(publisherOf(ComponentId::CompatAdapter) == Lane::Compat);
    CHECK(true);
}

} // namespace

int main() {
    const TestCase cases[] = {
        {"freeze-1 structSize growth", &structSizeGrowth},
        {"freeze-2 no exceptions across the ABI", &noExceptionsAcrossAbi},
        {"freeze-3 no PE header required", &noPeHeaderRequired},
        {"freeze-4 [LH-22] image identity", &imageIdentityLh22},
        {"attach input rules", &attachInputRules},
        {"schema-v2 entry rules", &manifestEntryRules},
        {"[LH-01][LH-02] chain order and admission", &chainOrderLh01Lh02},
        {"[LH-03] chain query shape", &chainQueryShapeLh03},
        {"[LH-13] in-flight tracking", &inFlightLh13},
        {"[LH-21] thread identity", &threadIdentityLh21},
        {"registry typing", &registryTyping},
        {"compat MVP set + unsupported answer", &compatUnsupportedAnswer},
        {"compose order", &composeOrder},
    };
    for (const TestCase& tc : cases) {
        const int before = g_failures;
        tc.fn();
        std::printf("[%s] %s\n", g_failures == before ? "PASS" : "FAIL", tc.name);
    }
    std::printf("seam contract: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
