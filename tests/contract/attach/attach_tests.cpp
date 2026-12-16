// Contract tests of core/attach against doubles of the Runtime, Host and Compat lanes.

#include "support/helpers.hpp"

#include <openloader_internal/attach_contract.h>

#include <atomic>
#include <chrono>
#include <new>
#include <thread>

using namespace contract;

namespace {

std::atomic<long> g_failAfter{-1};

void* allocate(size_t size, bool nothrowForm) {
    if (g_noFail == 0) {
        long left = g_failAfter.load();
        while (left >= 0 && !g_failAfter.compare_exchange_weak(left, left == 0 ? -2 : left - 1)) {
        }
        if (left == 0) {
            if (nothrowForm) return nullptr;
            throw std::bad_alloc();
        }
    }
    void* memory = std::malloc(size == 0 ? 1 : size);
    if (memory == nullptr && !nothrowForm) throw std::bad_alloc();
    return memory;
}

void reset() { resetDoubles(); }

void expectRefused(FakeHost& host, int32_t status, const char* what) {
    events().clear();
    poisonCallbacks(host.callbacks);
    const int32_t rc = ol_host_attach(&host.info, &host.services, &host.callbacks);
    if (rc != status) {
        throw TestFailure{std::string(what) + ": status " + std::to_string(rc) + " != " + std::to_string(status)};
    }
    CHECK(allCallbacksNull(host.callbacks));
    CHECK_EQ(events().count("compose"), 0);
    CHECK_EQ(events().count("log:"), 0);
    CHECK_EQ(readStats().attached, 0u);
}

void interfaceVersion() { CHECK_EQ(ol_host_get_interface_version(), 1u); }

void lifecycle() {
    FakeHost host;
    CHECK_EQ(host.attach(), OL_OK);
    CHECK(allCallbacksSet(host.callbacks));
    CHECK_EQ(host.callbacks.structSize, static_cast<uint32_t>(sizeof(ol_core_callbacks)));
    CHECK_EQ(readStats().attached, 1u);
    CHECK(ordered("compose runtime", "compose host"));
    CHECK(ordered("compose host", "compose compat"));
    CHECK(ordered("compose compat", "link runtime"));
    CHECK(ordered("link compat", "manifest.load"));
    CHECK(ordered("manifest.load", "plugins.loadAll"));
    CHECK(ordered("plugins.loadAll", "log:OL-READY"));
    CHECK(ordered("log:OL-READY", "plugins.running"));

    FakeHost second;
    events().clear();
    poisonCallbacks(second.callbacks);
    CHECK_EQ(ol_host_attach(&second.info, &second.services, &second.callbacks), OL_ERR_ALREADY_ATTACHED);
    CHECK(allCallbacksNull(second.callbacks));
    CHECK_EQ(events().count("compose"), 0);

    events().clear();
    CHECK_EQ(ol_host_detach(), OL_OK);
    CHECK_EQ(readStats().attached, 0u);
    CHECK(ordered("plugins.unloadAll", "queues.shutdown"));
    CHECK(ordered("queues.shutdown", "unlink compat"));
    CHECK(ordered("unlink compat", "unlink host"));
    CHECK(ordered("unlink host", "unlink runtime"));
    CHECK(ordered("unlink runtime", "decompose compat"));
    CHECK(ordered("decompose compat", "decompose host"));
    CHECK(ordered("decompose host", "decompose runtime"));
    CHECK_EQ(ol_host_detach(), OL_ERR_NOT_ATTACHED);

    FakeHost again;
    CHECK_EQ(again.attach(), OL_OK);
    CHECK_EQ(ol_host_detach(), OL_OK);
}

void badInputsRefused() {
    FakeHost host;
    host.refresh();
    const ol_host_attach_info goodInfo = host.info;
    const ol_host_services goodServices = host.services;

    host.info = goodInfo;
    events().clear();
    CHECK_EQ(ol_host_attach(nullptr, &host.services, &host.callbacks), OL_ERR_INVALID_ARG);
    CHECK_EQ(ol_host_attach(&host.info, nullptr, &host.callbacks), OL_ERR_INVALID_ARG);
    CHECK_EQ(ol_host_attach(&host.info, &host.services, nullptr), OL_ERR_INVALID_ARG);

    const auto withInfo = [&](auto change, int32_t status, const char* what) {
        host.refresh();
        change(host.info);
        expectRefused(host, status, what);
    };
    withInfo([](ol_host_attach_info& i) { i.structSize = OL_HOST_ATTACH_INFO_V1_SIZE - 8; }, OL_ERR_BAD_STRUCT_SIZE, "info size");
    withInfo([](ol_host_attach_info& i) { i.interfaceVersion = 0; }, OL_ERR_UNSUPPORTED_VERSION, "version 0");
    withInfo([](ol_host_attach_info& i) { i.interfaceVersion = 2; }, OL_ERR_UNSUPPORTED_VERSION, "version 2");
    withInfo([](ol_host_attach_info& i) { i.moduleBase = nullptr; }, OL_ERR_INVALID_ARG, "base");
    withInfo([](ol_host_attach_info& i) { i.moduleSize = 0; }, OL_ERR_INVALID_ARG, "size");
    withInfo([](ol_host_attach_info& i) { i.moduleBase = reinterpret_cast<void*>(UINTPTR_MAX - 8); i.moduleSize = 64; }, OL_ERR_INVALID_ARG, "overflow");
    withInfo([](ol_host_attach_info& i) { i.imageKey = nullptr; }, OL_ERR_INVALID_ARG, "null key");
    withInfo([](ol_host_attach_info& i) { i.imageKey = "bad key"; }, OL_ERR_INVALID_ARG, "key charset");
    withInfo([](ol_host_attach_info& i) { i.manifestPath = ""; }, OL_ERR_INVALID_ARG, "manifest path");
    static const ol_host_manifest_buffer kBuffer{"boot.toml", "schema_version = 2", 18};
    static const ol_host_manifest_buffer kTwice[] = {kBuffer, kBuffer};
    static const ol_host_manifest_buffer kNoBytes{"boot.toml", nullptr, 18};
    static const ol_host_manifest_buffer kTooLarge{"boot.toml", "x", openloader::internal::kMaxManifestSectionBytes + 1};
    withInfo([](ol_host_attach_info& i) { i.manifestBuffers = &kBuffer; }, OL_ERR_INVALID_ARG, "buffers without count");
    withInfo([](ol_host_attach_info& i) { i.manifestBufferCount = 1; }, OL_ERR_INVALID_ARG, "count without buffers");
    withInfo([](ol_host_attach_info& i) { i.manifestBuffers = kTwice; i.manifestBufferCount = 2; }, OL_ERR_INVALID_ARG, "duplicate buffer");
    withInfo([](ol_host_attach_info& i) { i.manifestBuffers = &kNoBytes; i.manifestBufferCount = 1; }, OL_ERR_INVALID_ARG, "buffer bytes");
    withInfo([](ol_host_attach_info& i) { i.manifestBuffers = &kTooLarge; i.manifestBufferCount = 1; }, OL_ERR_INVALID_ARG, "oversized buffer");
    withInfo([](ol_host_attach_info& i) { i.reserved1 = 1; }, OL_ERR_INVALID_ARG, "reserved1");
    withInfo([](ol_host_attach_info& i) { i.imageHash = "NOT-A-SHA256"; }, OL_ERR_INVALID_ARG, "hash shape");
    withInfo([](ol_host_attach_info& i) { i.imageHash = "ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789"; }, OL_ERR_INVALID_ARG, "upper-case hash");

    host.refresh();
    host.services.structSize = 4;
    expectRefused(host, OL_ERR_BAD_STRUCT_SIZE, "services size");
    host.refresh();
    host.services.reserved = 1;
    expectRefused(host, OL_ERR_INVALID_ARG, "services reserved");
    host.refresh();
    host.callbacks.structSize = 0;
    events().clear();
    CHECK_EQ(ol_host_attach(&host.info, &host.services, &host.callbacks), OL_ERR_BAD_STRUCT_SIZE);
    CHECK_EQ(events().count("compose"), 0);

    (void)goodServices;
    CHECK_EQ(host.attach(), OL_OK); // a refused attach leaves no state: a valid one works
}

void grownStructs() {
    FakeHost host;
    host.refresh();
    struct GrownInfo { ol_host_attach_info v1; const char* future; } info{host.info, "future"};
    struct GrownServices { ol_host_services v1; void* future; } services{host.services, &host};
    struct GrownCallbacks { ol_core_callbacks v1; uint64_t sentinel; } callbacks{host.callbacks, 0x1122334455667788ull};
    info.v1.structSize = sizeof(info);
    services.v1.structSize = sizeof(services);
    callbacks.v1.structSize = sizeof(callbacks);
    CHECK_EQ(ol_host_attach(&info.v1, &services.v1, &callbacks.v1), OL_OK);
    CHECK_EQ(callbacks.v1.structSize, static_cast<uint32_t>(sizeof(ol_core_callbacks)));
    CHECK_EQ(callbacks.sentinel, 0x1122334455667788ull);
    CHECK(allCallbacksSet(callbacks.v1));
    CHECK(capturedServices()->hasLogSink());
    CHECK_EQ(capturedSnapshot()->hostInfoSize, static_cast<uint32_t>(sizeof(GrownInfo)));
    CHECK_EQ(capturedSnapshot()->hostServicesSize, static_cast<uint32_t>(sizeof(GrownServices)));
}

void hostInfoExtension() {
    SYSTEM_INFO system{};
    GetSystemInfo(&system);
    const size_t page = system.dwPageSize;
    auto* pages = static_cast<unsigned char*>(VirtualAlloc(nullptr, 2 * page, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    CHECK(pages != nullptr);
    DWORD previous = 0;
    CHECK(VirtualProtect(pages + page, page, PAGE_NOACCESS, &previous));

    constexpr uint32_t kV1 = OL_HOST_ATTACH_INFO_V1_SIZE;
    constexpr uint32_t kPartial = static_cast<uint32_t>(offsetof(ol_host_attach_info, gameBuild) + sizeof(const char*));
    constexpr uint32_t kPreBuffer = static_cast<uint32_t>(offsetof(ol_host_attach_info, manifestBuffers));
    constexpr uint32_t kPrePolicy = static_cast<uint32_t>(offsetof(ol_host_attach_info, sessionPolicy));
    constexpr uint32_t kFull = static_cast<uint32_t>(sizeof(ol_host_attach_info));
    for (const uint32_t size : {kV1, kPartial, kPreBuffer, kPrePolicy, kFull}) {
        FakeHost host;
        resetDoubles();
        host.refresh();
        std::string version = "9.9.10001";
        std::string build = "10001";
        ol_host_attach_info full = host.info;
        full.structSize = size;
        full.gameVersion = version.c_str();
        full.gameBuild = build.c_str();
        full.dataBuildNumber = 10001u;
        full.launchPlatform = 2u;
        full.runtimeFlags = 0x5u;
        full.reserved0 = 0u;
        // The host's struct ends at a no-access page: a read past structSize faults.
        unsigned char* info = pages + page - size;
        std::memcpy(info, &full, size);
        CHECK_EQ(ol_host_attach(reinterpret_cast<const ol_host_attach_info*>(info), &host.services, &host.callbacks), OL_OK);
        CHECK(allCallbacksSet(host.callbacks));
        version.assign(version.size(), 'x');
        build.assign(build.size(), 'x');

        const auto& snapshot = *capturedSnapshot();
        CHECK_EQ(snapshot.hostInfoSize, size);
        if (size >= kPartial) {
            CHECK(snapshot.gameVersion != nullptr && std::strcmp(snapshot.gameVersion, "9.9.10001") == 0);
            CHECK(snapshot.gameBuild != nullptr && std::strcmp(snapshot.gameBuild, "10001") == 0);
        } else {
            CHECK(snapshot.gameVersion == nullptr);
            CHECK(snapshot.gameBuild == nullptr);
        }
        CHECK_EQ(snapshot.dataBuildNumber, size >= kPreBuffer ? 10001u : 0u);
        CHECK_EQ(snapshot.launchPlatform, size >= kPreBuffer ? 2u : 0u);
        CHECK_EQ(snapshot.runtimeFlags, size >= kPreBuffer ? 0x5u : 0u);
        CHECK(snapshot.manifestBuffers.empty());
        CHECK(snapshot.manifestPath == "manifest-dir");
        CHECK(!snapshot.hasSessionPolicy);
        CHECK_EQ(ol_host_detach(), OL_OK);
    }
    CHECK(VirtualFree(pages, 0, MEM_RELEASE));
}

void nullServicesAreUnavailable() {
    FakeHost host;
    host.refresh();
    host.services.logSink = nullptr;
    host.services.postToGameThread = nullptr;
    host.services.vfsRead = nullptr;
    CHECK_EQ(ol_host_attach(&host.info, &host.services, &host.callbacks), OL_OK);
    CHECK(!capturedServices()->hasLogSink());
    CHECK(!capturedServices()->hasPostToGameThread());
    CHECK(!capturedServices()->hasVfsRead());
    CHECK_EQ(capturedServices()->postToGameThread(nullptr, nullptr), OL_ERR_UNAVAILABLE);
    size_t read = 0;
    char buffer[8];
    CHECK_EQ(capturedServices()->vfsRead("virtual/probe.txt", buffer, sizeof(buffer), &read), OL_ERR_UNAVAILABLE);
    CHECK_EQ(capturedRegistry()->capability(openloader::internal::Capability::HostLog), openloader::internal::Availability::NotSupplied);
    CHECK_EQ(host.logCalls.load(), 0);
}

int32_t OL_CALL resolveProbe(const char* name, uint32_t kind, uint64_t* outValue, void*) {
    if (std::strcmp(name, "game.const.probe") != 0 || kind != OL_SYM_CONST) {
        *outValue = 99;
        return OL_SYM_NOT_FOUND;
    }
    *outValue = 7;
    return OL_SYM_OK;
}

void gameSymbolResolver() {
    using openloader::internal::Availability;
    using openloader::internal::Capability;
    FakeHost host;
    host.refresh();
    host.services.resolveGameSymbol = &resolveProbe;
    CHECK_EQ(ol_host_attach(&host.info, &host.services, &host.callbacks), OL_OK);
    CHECK(capturedServices()->hasGameSymbols());
    CHECK_EQ(capturedRegistry()->capability(Capability::HostGameSymbols), Availability::Available);
    uint64_t value = 5;
    CHECK_EQ(capturedServices()->resolveGameSymbol("game.const.absent", OL_SYM_CONST, &value), OL_SYM_NOT_FOUND);
    CHECK_EQ(value, 5u);
    CHECK_EQ(capturedServices()->resolveGameSymbol("game.const.probe", OL_SYM_CONST, &value), OL_SYM_OK);
    CHECK_EQ(value, 7u);
    CHECK_EQ(capturedServices()->resolveGameSymbol(nullptr, OL_SYM_CONST, &value), OL_SYM_BAD_ARGS);
    CHECK_EQ(capturedServices()->resolveGameSymbol("game.const.probe", OL_SYM_CONST, nullptr), OL_SYM_BAD_ARGS);
    CHECK_EQ(capturedServices()->resolveGameSymbol("game.const.probe", static_cast<ol_symbol_kind_t>(0), &value), OL_SYM_BAD_ARGS);
    CHECK_EQ(ol_host_detach(), OL_OK);

    // A v1 host has no resolver, whatever lies past its structSize, and gets only the v1 callbacks.
    host.refresh();
    host.services.resolveGameSymbol = &resolveProbe;
    host.services.structSize = OL_HOST_SERVICES_V1_SIZE;
    host.callbacks.structSize = OL_CORE_CALLBACKS_V1_SIZE;
    CHECK_EQ(ol_host_attach(&host.info, &host.services, &host.callbacks), OL_OK);
    CHECK(!capturedServices()->hasGameSymbols());
    CHECK_EQ(capturedRegistry()->capability(Capability::HostGameSymbols), Availability::NotSupplied);
    CHECK_EQ(capturedServices()->resolveGameSymbol("game.const.probe", OL_SYM_CONST, &value), OL_SYM_NOT_FOUND);
    CHECK_EQ(host.callbacks.structSize, OL_CORE_CALLBACKS_V1_SIZE);
    CHECK(host.callbacks.onShutdown != nullptr && host.callbacks.onOverlayFrame == nullptr);
}

void gameEventCallbacks() {
    FakeHost host;
    CHECK_EQ(host.attach(), OL_OK);
    const ol_core_callbacks callbacks = host.callbacks;
    events().clear();
    callbacks.onOverlayFrame();
    CHECK_EQ(callbacks.onKeyEvent(65, 1), 1);
    CHECK_EQ(callbacks.onKeyEvent(65, 0), 0);
    int message = 0;
    CHECK_EQ(callbacks.onUiMessage(&message), 1);
    CHECK_EQ(callbacks.onUiMessage(nullptr), 0);
    ol_item_grid_event item{};
    item.structSize = OL_ITEM_GRID_EVENT_V1_SIZE;
    item.cellX = 3;
    CHECK_EQ(callbacks.onItemGridEvent(&item), 1);
    item.structSize = OL_ITEM_GRID_EVENT_V1_SIZE - 4;
    CHECK_EQ(callbacks.onItemGridEvent(&item), 0);
    CHECK_EQ(callbacks.onItemGridEvent(nullptr), 0);
    const uint8_t packet[2]{};
    callbacks.onPluginPacket(4, packet, sizeof(packet));
    callbacks.onPluginPacket(4, nullptr, 2);
    CHECK_EQ(events().count("game "), 6);
    CHECK(ordered("game overlay", "game press 65 down"));
    CHECK(events().find("game item 3") >= 0 && events().find("game packet 4 2") >= 0);

    CHECK_EQ(ol_host_detach(), OL_OK);
    events().clear();
    CHECK_EQ(callbacks.onKeyEvent(65, 1), 0);
    CHECK_EQ(events().count("game "), 0);
}

void stringsAreCopied() {
    FakeHost host;
    host.configPath = "conf\xC3\xA9/OpenLoader.toml"; // UTF-8 "é"
    host.imageHash = std::string(64, 'a');
    CHECK_EQ(host.attach(), OL_OK);
    host.imageKey.assign(host.imageKey.size(), 'x');
    host.manifestPath.assign(host.manifestPath.size(), 'x');
    host.configPath.assign(host.configPath.size(), 'x');
    host.pluginDir.assign(host.pluginDir.size(), 'x');
    host.imageHash.assign(64, 'b');
    std::memset(&host.services, 0, sizeof(host.services));
    const auto& snapshot = *capturedSnapshot();
    CHECK(snapshot.imageKey == "fakegame-test-x64");
    CHECK(snapshot.manifestPath == "manifest-dir");
    CHECK(snapshot.configPath == "conf\xC3\xA9/OpenLoader.toml");
    CHECK(snapshot.pluginDir == "plugins");
    CHECK(snapshot.imageHash == std::string(64, 'a'));
    CHECK_EQ(capturedRegistry()->capability(openloader::internal::Capability::ImageHash), openloader::internal::Availability::Available);
    capturedServices()->log(OL_LOG_ERROR, "test", "after-free");
    CHECK(events().find("log:after-free") >= 0);
}

void manifestBuffersAreCopied() {
    FakeHost host;
    host.refresh();
    std::string name = "boot.toml";
    std::string bytes = std::string("a\0b", 3) + "tail";
    std::vector<ol_host_manifest_buffer> buffers{{name.c_str(), bytes.data(), 3}, {"core.toml", nullptr, 0}};
    host.info.manifestPath = nullptr;
    host.info.manifestBuffers = buffers.data();
    host.info.manifestBufferCount = static_cast<uint32_t>(buffers.size());
    CHECK_EQ(ol_host_attach(&host.info, &host.services, &host.callbacks), OL_OK);
    name.assign(name.size(), 'x');
    bytes.assign(bytes.size(), 'x');
    buffers.assign(buffers.size(), ol_host_manifest_buffer{});
    const auto& snapshot = *capturedSnapshot();
    CHECK(snapshot.manifestPath.empty());
    CHECK_EQ(snapshot.manifestBuffers.size(), 2u);
    CHECK(snapshot.manifestBuffers[0].name == "boot.toml");
    CHECK(snapshot.manifestBuffers[0].bytes == std::string("a\0b", 3));
    CHECK(snapshot.manifestBuffers[1].name == "core.toml" && snapshot.manifestBuffers[1].bytes.empty());
}

void imageNeverRead() {
    FakeHost host; // moduleBase is reserved, never committed: a read faults
    host.moduleSize = 0x4000;
    CHECK_EQ(host.attach(), OL_OK);
    host.callbacks.onFrame(0);
    CHECK_EQ(ol_host_detach(), OL_OK);
}

void composeFailuresRollBack() {
    for (int lane = 1; lane <= 3; ++lane) {
        FakeHost host;
        resetDoubles();
        cfg().failComposeAt = lane;
        poisonCallbacks(host.callbacks);
        host.refresh();
        poisonCallbacks(host.callbacks);
        CHECK_EQ(ol_host_attach(&host.info, &host.services, &host.callbacks), OL_ERR_INTERNAL);
        CHECK(allCallbacksNull(host.callbacks));
        CHECK_EQ(readStats().attached, 0u);
        CHECK_EQ(events().count("log:OL-READY"), 0);
        CHECK_EQ(events().count("manifest.load"), 0);
        CHECK_EQ(events().count("decompose runtime"), lane >= 2 ? 1 : 0);
        CHECK_EQ(events().count("decompose host"), lane >= 3 ? 1 : 0);
        CHECK_EQ(events().count("decompose compat"), 0);
        resetDoubles();
        CHECK_EQ(host.attach(), OL_OK);
        CHECK_EQ(ol_host_detach(), OL_OK);
    }
}

void linkFailuresRollBack() {
    for (int lane = 1; lane <= 3; ++lane) {
        FakeHost host;
        resetDoubles();
        cfg().failLinkAt = lane;
        host.refresh();
        poisonCallbacks(host.callbacks);
        CHECK_EQ(ol_host_attach(&host.info, &host.services, &host.callbacks), OL_ERR_INTERNAL);
        CHECK(allCallbacksNull(host.callbacks));
        CHECK_EQ(events().count("manifest.load"), 0);
        CHECK_EQ(events().count("unlink runtime"), lane >= 2 ? 1 : 0);
        CHECK_EQ(events().count("unlink compat"), 0);
        CHECK_EQ(events().count("decompose compat"), 1);
        CHECK(ordered("decompose compat", "decompose host"));
        CHECK(ordered("decompose host", "decompose runtime"));
        CHECK_EQ(readStats().attached, 0u);
        resetDoubles();
        CHECK_EQ(host.attach(), OL_OK);
        CHECK_EQ(ol_host_detach(), OL_OK);
    }
}

void pluginHostFailureRollsBack() {
    FakeHost host;
    cfg().pluginLoadStatus = OL_ERR_INTERNAL;
    host.refresh();
    CHECK_EQ(ol_host_attach(&host.info, &host.services, &host.callbacks), OL_ERR_INTERNAL);
    CHECK(allCallbacksNull(host.callbacks));
    CHECK_EQ(events().count("log:OL-READY"), 0);
    CHECK(events().find("log:OL-ATTACH-FAILED status=-6 step=plugins lane=host") >= 0);
    CHECK_EQ(events().count("decompose runtime"), 1);
}

// Every allocation of the attach path fails once: the result is OL_OK or OL_ERR_INTERNAL, a failure leaves no state behind.
void allocationFailureSweep() {
    int failures = 0;
    for (long n = 0; n < 4000; ++n) {
        FakeHost host;
        resetDoubles();
        host.refresh();
        poisonCallbacks(host.callbacks);
        g_failAfter.store(n);
        const int32_t rc = ol_host_attach(&host.info, &host.services, &host.callbacks);
        const bool exhausted = g_failAfter.load() != -2;
        g_failAfter.store(-1);
        if (rc == OL_OK) {
            CHECK(allCallbacksSet(host.callbacks));
            CHECK_EQ(ol_host_detach(), OL_OK);
        } else {
            ++failures;
            CHECK_EQ(rc, OL_ERR_INTERNAL);
            CHECK(allCallbacksNull(host.callbacks));
            CHECK_EQ(readStats().attached, 0u);
            CHECK_EQ(ol_host_detach(), OL_ERR_NOT_ATTACHED);
        }
        if (exhausted) {
            break;
        }
    }
    CHECK(failures > 0);
    FakeHost host;
    resetDoubles();
    CHECK_EQ(host.attach(), OL_OK);
}

void dispatchOrder() {
    FakeHost host;
    CHECK_EQ(host.attach(), OL_OK);
    events().clear();
    host.callbacks.onGameCreate(7);
    host.callbacks.onFrame(3);
    host.callbacks.onUiFrame(4);
    host.callbacks.onGameDestroy(7);
    CHECK(ordered("queues.enter game", "sink.create 7"));
    CHECK(ordered("queues.enter game", "queues.drain game"));
    CHECK(ordered("queues.drain game", "sink.frame 3"));
    CHECK(ordered("queues.enter ui", "queues.drain ui"));
    CHECK(ordered("queues.drain ui", "sink.ui 4"));
    CHECK(events().find("sink.destroy 7") >= 0);
    const ol_host_stats stats = readStats();
    CHECK_EQ(stats.frameCount, 1u);
    CHECK_EQ(stats.uiFrameCount, 1u);
    CHECK_EQ(stats.gameCreateCount, 1u);
    CHECK_EQ(stats.gameDestroyCount, 1u);
    CHECK_EQ(capturedRegistry()->capability(openloader::internal::Capability::GameThread), openloader::internal::Availability::Available);
    CHECK_EQ(capturedRegistry()->capability(openloader::internal::Capability::UiThread), openloader::internal::Availability::Available);
}

void shutdownOnce() {
    FakeHost host;
    CHECK_EQ(host.attach(), OL_OK);
    CHECK(!capturedHub()->shutdownRequested());
    host.callbacks.onShutdown();
    host.callbacks.onShutdown();
    CHECK(capturedHub()->shutdownRequested());
    CHECK_EQ(events().count("sink.shutdown"), 1);
    CHECK_EQ(readStats().shutdownCount, 1u);
    struct Late final : openloader::internal::LifecycleSink {} late;
    CHECK(!capturedHub()->addSink(late));
    CHECK_EQ(ol_host_detach(), OL_OK);
    CHECK_EQ(events().count("sink.shutdown"), 1);
}

void detachRunsShutdownWhenHostDidNot() {
    FakeHost host;
    CHECK_EQ(host.attach(), OL_OK);
    CHECK_EQ(ol_host_detach(), OL_OK);
    CHECK_EQ(events().count("sink.shutdown"), 1);
    CHECK(ordered("sink.shutdown", "plugins.unloadAll"));
    CHECK_EQ(readStats().shutdownCount, 1u);
}

void threadViolation() {
    FakeHost host;
    CHECK_EQ(host.attach(), OL_OK);
    host.callbacks.onFrame(0); // this thread is the game thread
    events().clear();
    std::thread other([&] {
        host.callbacks.onFrame(1);
        host.callbacks.onGameCreate(1);
        host.callbacks.onUiFrame(1); // the first UI callback latches this thread as the UI thread: allowed
    });
    other.join();
    CHECK_EQ(events().count("log:OL-THREAD-VIOLATION game"), 1);
    CHECK_EQ(events().count("sink.frame"), 0);
    CHECK_EQ(events().count("sink.create"), 0);
    CHECK_EQ(events().count("sink.ui 1"), 1);
    CHECK_EQ(readStats().frameCount, 1u);
}

void hooksInstalledBeforeAttachReturns() {
    FakeHost host;
    host.configPath = tempFile("hooks.toml", "[boot]\nattach_hooks = [\"site_a\", \"site_b\"]\n");
    CHECK_EQ(host.attach(), OL_OK);
    events().add("attach.returned");
    CHECK_EQ(hookCalls().size(), 2u);
    CHECK_EQ(hookCalls()[0].site, std::string("site_a"));
    CHECK(hookCalls()[0].attachPhaseOpen);
    CHECK(hookCalls()[0].placement == openloader::internal::HookPlacement::Before);
    CHECK_EQ(hookCalls()[0].ownerName, std::string("openloader-boot"));
    CHECK(ordered("manifest.load", "hook.install site_a"));
    CHECK(ordered("hook.install site_b", "plugins.loadAll"));
    CHECK(ordered("hook.install site_b", "log:OL-READY"));
    CHECK(ordered("log:OL-READY", "attach.returned"));
    CHECK_EQ(readStats().hooksInstalled, 2u);
    events().clear();
    CHECK_EQ(ol_host_detach(), OL_OK);
    CHECK_EQ(events().count("hook.remove"), 2);
    CHECK_EQ(readStats().hooksInstalled, 0u);
}

void refusedManifestInstallsNothing() {
    FakeHost host;
    host.configPath = tempFile("hooks2.toml", "[boot]\nattach_hooks = [\"site_a\"]\n");
    cfg().manifestState = openloader::internal::ManifestState::Refused;
    CHECK_EQ(host.attach(), OL_OK);
    CHECK_EQ(hookCalls().size(), 0u);
    CHECK_EQ(events().count("hook.install"), 0);
    CHECK_EQ(readStats().manifestVerified, 0u);
    CHECK_EQ(readStats().hooksInstalled, 0u);
    CHECK(events().find("log:OL-MANIFEST state=refused sites=0 hooks=0") >= 0);
}

void hookFailureIsLoggedNotFatal() {
    FakeHost host;
    host.configPath = tempFile("hooks3.toml", "[boot]\nattach_hooks = [\"unknown_site\"]\n");
    cfg().installStatus = openloader::internal::HookStatus::UnknownSite;
    CHECK_EQ(host.attach(), OL_OK);
    CHECK(events().find("log:OL-ATTACH-HOOK-FAILED site=unknown_site kind=counter status=unknown-site") >= 0);
    CHECK(events().find("log:OL-READY") >= 0);
    CHECK_EQ(readStats().hooksInstalled, 0u);
}

void statsStruct() {
    CHECK_EQ(ol_host_get_stats(nullptr), OL_ERR_INVALID_ARG);
    ol_host_stats small{};
    small.structSize = OL_HOST_STATS_V1_SIZE - 4;
    CHECK_EQ(ol_host_get_stats(&small), OL_ERR_BAD_STRUCT_SIZE);

    FakeHost host;
    CHECK_EQ(host.attach(), OL_OK);
    host.callbacks.onFrame(0);
    struct Grown { ol_host_stats v1; uint64_t tail; } grown{};
    grown.v1.structSize = sizeof(grown);
    grown.tail = 0xABCDEF;
    CHECK_EQ(ol_host_get_stats(&grown.v1), OL_OK);
    CHECK_EQ(grown.v1.structSize, static_cast<uint32_t>(sizeof(grown)));
    CHECK_EQ(grown.tail, 0xABCDEFull);
    CHECK_EQ(grown.v1.attached, 1u);
    CHECK_EQ(grown.v1.frameCount, 1u);
    CHECK_EQ(ol_host_detach(), OL_OK);
    CHECK_EQ(readStats().attached, 0u);
    CHECK_EQ(readStats().frameCount, 1u); // counters stay readable after detach
    FakeHost fresh;
    CHECK_EQ(fresh.attach(), OL_OK);
    CHECK_EQ(readStats().frameCount, 0u); // and reset on the next attach
}

void detachWaitsForHostServiceCalls() {
    FakeHost host;
    CHECK_EQ(host.attach(), OL_OK);
    host.sinkDelayMs = 400;
    openloader::internal::HostServices* services = capturedServices();
    std::thread worker([services] { services->log(OL_LOG_ERROR, "worker", "slow-call"); });
    while (host.sinkActive.load() == 0) {
        std::this_thread::yield();
    }
    const auto start = std::chrono::steady_clock::now();
    CHECK_EQ(ol_host_detach(), OL_OK);
    const auto waited = std::chrono::steady_clock::now() - start;
    CHECK_EQ(host.sinkActive.load(), 0); // no host service call is running once detach returned
    CHECK(waited > std::chrono::milliseconds(150));
    worker.join();
}

void sessionPolicyOmittedAndNull() {
    SYSTEM_INFO system{};
    GetSystemInfo(&system);
    const size_t page = system.dwPageSize;
    auto* pages = static_cast<unsigned char*>(VirtualAlloc(nullptr, 2 * page, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    CHECK(pages != nullptr);
    DWORD previous = 0;
    CHECK(VirtualProtect(pages + page, page, PAGE_NOACCESS, &previous));

    constexpr uint32_t kV1 = OL_HOST_ATTACH_INFO_V1_SIZE;
    constexpr uint32_t kPrePolicy = static_cast<uint32_t>(offsetof(ol_host_attach_info, sessionPolicy));
    constexpr uint32_t kPartialPointer = static_cast<uint32_t>(sizeof(ol_host_attach_info) - 1u);
    CHECK_EQ(kV1, 64u);
    CHECK_EQ(kPrePolicy, 112u);

    for (const uint32_t size : {kV1, kPrePolicy, kPartialPointer}) {
        FakeHost host;
        resetDoubles();
        host.refresh();
        ol_host_attach_info full = host.info;
        full.structSize = size;
        // Struct ends at the no-access page so reading sessionPolicy past structSize faults.
        unsigned char* info = pages + page - size;
        std::memcpy(info, &full, size);
        CHECK_EQ(ol_host_attach(reinterpret_cast<const ol_host_attach_info*>(info), &host.services, &host.callbacks), OL_OK);
        CHECK(allCallbacksSet(host.callbacks));
        CHECK(!capturedSnapshot()->hasSessionPolicy);
        CHECK_EQ(capturedSnapshot()->sessionPolicy.structSize, 0u);
        CHECK_EQ(ol_host_detach(), OL_OK);
    }

    FakeHost nullPolicyHost;
    resetDoubles();
    nullPolicyHost.refresh();
    nullPolicyHost.info.sessionPolicy = nullptr;
    CHECK_EQ(ol_host_attach(&nullPolicyHost.info, &nullPolicyHost.services, &nullPolicyHost.callbacks), OL_OK);
    CHECK(!capturedSnapshot()->hasSessionPolicy);
    CHECK_EQ(ol_host_detach(), OL_OK);

    CHECK(VirtualFree(pages, 0, MEM_RELEASE));
}

void sessionPolicyValidAccepted() {
    const struct {
        const char* name;
        ol_session_policy input;
        uint32_t expectedFlags;
    } cases[] = {
        {"single_player_on",
         {OL_SESSION_POLICY_V1_SIZE, static_cast<uint32_t>(OL_SESSION_MODE_SINGLE_PLAYER), 1u, 0u, {0u, 0u}, OL_POLICY_ALLOW_ALL_DEV},
         OL_POLICY_ALLOW_ALL_DEV},
        {"single_player_off",
         {OL_SESSION_POLICY_V1_SIZE, static_cast<uint32_t>(OL_SESSION_MODE_SINGLE_PLAYER), 0u, 0u, {0u, 0u}, 0u},
         0u},
        {"lan_host",
         {OL_SESSION_POLICY_V1_SIZE, static_cast<uint32_t>(OL_SESSION_MODE_LAN_HOST), 1u, 0u, {0u, 0u},
          OL_POLICY_ALLOW_CONSOLE_EXEC | OL_POLICY_ALLOW_DEBUG_MODE},
         OL_POLICY_ALLOW_CONSOLE_EXEC | OL_POLICY_ALLOW_DEBUG_MODE},
        {"server_managed_off",
         {OL_SESSION_POLICY_V1_SIZE, static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED), 0u, 1u, {0u, 0u}, 0u},
         0u},
        {"server_managed_on",
         {OL_SESSION_POLICY_V1_SIZE, static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED), 1u, 1u, {0u, 0u}, OL_POLICY_ALLOW_ALL_DEV},
         OL_POLICY_ALLOW_ALL_DEV},
    };

    for (const auto& tc : cases) {
        FakeHost host;
        resetDoubles();
        host.refresh();
        ol_session_policy callerCopy = tc.input;
        host.info.sessionPolicy = &callerCopy;
        CHECK_EQ(ol_host_attach(&host.info, &host.services, &host.callbacks), OL_OK);
        std::memset(&callerCopy, 0xFF, sizeof(callerCopy));
        const auto& snap = *capturedSnapshot();
        CHECK(snap.hasSessionPolicy);
        CHECK_EQ(snap.sessionPolicy.structSize, OL_SESSION_POLICY_V1_SIZE);
        CHECK_EQ(snap.sessionPolicy.sessionMode, tc.input.sessionMode);
        CHECK_EQ(snap.sessionPolicy.allowDevTools, tc.input.allowDevTools);
        CHECK_EQ(snap.sessionPolicy.serverManaged, tc.input.serverManaged);
        CHECK_EQ(snap.sessionPolicy.reserved[0], uint8_t{0});
        CHECK_EQ(snap.sessionPolicy.reserved[1], uint8_t{0});
        CHECK_EQ(snap.sessionPolicy.policyFlags, tc.expectedFlags);
        (void)tc.name;
        CHECK_EQ(ol_host_detach(), OL_OK);
    }

    FakeHost grownHost;
    resetDoubles();
    grownHost.refresh();
    struct GrownPolicy {
        ol_session_policy v1;
        uint64_t futureField;
    } grown{
        {static_cast<uint32_t>(sizeof(GrownPolicy)), static_cast<uint32_t>(OL_SESSION_MODE_LAN_HOST), 1u, 0u, {0u, 0u},
         OL_POLICY_ALLOW_ALL_DEV},
        0x123456789ABCDEF0ull,
    };
    grownHost.info.sessionPolicy = &grown.v1;
    CHECK_EQ(ol_host_attach(&grownHost.info, &grownHost.services, &grownHost.callbacks), OL_OK);
    CHECK(capturedSnapshot()->hasSessionPolicy);
    CHECK_EQ(capturedSnapshot()->sessionPolicy.structSize, OL_SESSION_POLICY_V1_SIZE);
    CHECK_EQ(capturedSnapshot()->sessionPolicy.sessionMode, static_cast<uint32_t>(OL_SESSION_MODE_LAN_HOST));
    CHECK_EQ(ol_host_detach(), OL_OK);
}

void sessionPolicyInvalidRefused() {
    const ol_session_policy validBase{
        OL_SESSION_POLICY_V1_SIZE,
        static_cast<uint32_t>(OL_SESSION_MODE_SINGLE_PLAYER),
        1u,
        0u,
        {0u, 0u},
        OL_POLICY_ALLOW_ALL_DEV,
    };

    FakeHost host;
    const auto withPolicy = [&](auto change, int32_t expectedStatus, const char* what) {
        host.refresh();
        ol_session_policy policy = validBase;
        change(policy);
        host.info.sessionPolicy = &policy;
        expectRefused(host, expectedStatus, what);
    };

    withPolicy([](ol_session_policy& p) { p.structSize = 0u; }, OL_ERR_BAD_STRUCT_SIZE, "policy size 0");
    withPolicy([](ol_session_policy& p) { p.structSize = OL_SESSION_POLICY_V1_SIZE - 1u; }, OL_ERR_BAD_STRUCT_SIZE, "policy size short");
    withPolicy([](ol_session_policy& p) { p.sessionMode = 3u; }, OL_ERR_INVALID_ARG, "policy mode 3");
    withPolicy([](ol_session_policy& p) { p.sessionMode = 0xFFFFFFFFu; }, OL_ERR_INVALID_ARG, "policy mode max");
    withPolicy([](ol_session_policy& p) { p.allowDevTools = 2u; }, OL_ERR_INVALID_ARG, "policy allowDevTools 2");
    withPolicy([](ol_session_policy& p) { p.allowDevTools = 255u; }, OL_ERR_INVALID_ARG, "policy allowDevTools 255");
    withPolicy([](ol_session_policy& p) { p.serverManaged = 2u; }, OL_ERR_INVALID_ARG, "policy serverManaged 2");
    withPolicy([](ol_session_policy& p) { p.serverManaged = 255u; }, OL_ERR_INVALID_ARG, "policy serverManaged 255");
    withPolicy([](ol_session_policy& p) { p.reserved[0] = 1u; }, OL_ERR_INVALID_ARG, "policy reserved[0]");
    withPolicy([](ol_session_policy& p) { p.reserved[1] = 1u; }, OL_ERR_INVALID_ARG, "policy reserved[1]");
    withPolicy([](ol_session_policy& p) { p.policyFlags = 0x8u; }, OL_ERR_INVALID_ARG, "policy unknown flag bit");
    withPolicy([](ol_session_policy& p) { p.policyFlags = OL_POLICY_ALLOW_ALL_DEV | 0x80000000u; }, OL_ERR_INVALID_ARG, "policy high flag bit");
    withPolicy([](ol_session_policy& p) {
        p.allowDevTools = 0u;
        p.policyFlags = OL_POLICY_ALLOW_CONSOLE_EXEC;
    }, OL_ERR_INVALID_ARG, "allowDevTools=0 with console exec flag");
    withPolicy([](ol_session_policy& p) {
        p.allowDevTools = 0u;
        p.policyFlags = OL_POLICY_ALLOW_ALL_DEV;
    }, OL_ERR_INVALID_ARG, "allowDevTools=0 with all dev flags");
    withPolicy([](ol_session_policy& p) {
        p.sessionMode = static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED);
        p.serverManaged = 1u;
        p.allowDevTools = 0u;
        p.policyFlags = OL_POLICY_ALLOW_CONSOLE_EXEC;
    }, OL_ERR_INVALID_ARG, "server managed allowDevTools=0 with console exec flag");
    withPolicy([](ol_session_policy& p) {
        p.sessionMode = static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED);
        p.serverManaged = 1u;
        p.allowDevTools = 0u;
        p.policyFlags = OL_POLICY_ALLOW_ALL_DEV;
    }, OL_ERR_INVALID_ARG, "server managed allowDevTools=0 with all dev flags");
    withPolicy([](ol_session_policy& p) {
        p.sessionMode = static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED);
        p.serverManaged = 0u;
    }, OL_ERR_INVALID_ARG, "server mode with serverManaged=0");
    withPolicy([](ol_session_policy& p) {
        p.sessionMode = static_cast<uint32_t>(OL_SESSION_MODE_SINGLE_PLAYER);
        p.serverManaged = 1u;
    }, OL_ERR_INVALID_ARG, "single player mode with serverManaged=1");
    withPolicy([](ol_session_policy& p) {
        p.sessionMode = static_cast<uint32_t>(OL_SESSION_MODE_LAN_HOST);
        p.serverManaged = 1u;
    }, OL_ERR_INVALID_ARG, "lan host mode with serverManaged=1");

    host.refresh();
    CHECK_EQ(host.attach(), OL_OK);
    CHECK_EQ(ol_host_detach(), OL_OK);
}

} // namespace

void* operator new(size_t size) { return allocate(size, false); }
void* operator new[](size_t size) { return allocate(size, false); }
void* operator new(size_t size, const std::nothrow_t&) noexcept { return allocate(size, true); }
void* operator new[](size_t size, const std::nothrow_t&) noexcept { return allocate(size, true); }
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, size_t) noexcept { std::free(memory); }
void operator delete[](void* memory, size_t) noexcept { std::free(memory); }

int main(int argc, char** argv) {
    const std::vector<Case> cases = {
        {"interface_version", interfaceVersion},
        {"lifecycle", lifecycle},
        {"bad_inputs_refused", badInputsRefused},
        {"grown_structs", grownStructs},
        {"host_info_extension", hostInfoExtension},
        {"null_services_are_unavailable", nullServicesAreUnavailable},
        {"strings_are_copied", stringsAreCopied},
        {"manifest_buffers_are_copied", manifestBuffersAreCopied},
        {"game_symbol_resolver", gameSymbolResolver},
        {"game_event_callbacks", gameEventCallbacks},
        {"image_never_read", imageNeverRead},
        {"compose_failures_roll_back", composeFailuresRollBack},
        {"link_failures_roll_back", linkFailuresRollBack},
        {"plugin_host_failure_rolls_back", pluginHostFailureRollsBack},
        {"allocation_failure_sweep", allocationFailureSweep},
        {"dispatch_order", dispatchOrder},
        {"shutdown_once", shutdownOnce},
        {"detach_runs_shutdown_when_host_did_not", detachRunsShutdownWhenHostDidNot},
        {"thread_violation", threadViolation},
        {"hooks_installed_before_attach_returns", hooksInstalledBeforeAttachReturns},
        {"refused_manifest_installs_nothing", refusedManifestInstallsNothing},
        {"hook_failure_is_logged_not_fatal", hookFailureIsLoggedNotFatal},
        {"stats_struct", statsStruct},
        {"detach_waits_for_host_service_calls", detachWaitsForHostServiceCalls},
        {"session_policy_omitted_and_null", sessionPolicyOmittedAndNull},
        {"session_policy_valid_accepted", sessionPolicyValidAccepted},
        {"session_policy_invalid_refused", sessionPolicyInvalidRefused},
    };
    return runAll(cases, argc, argv, reset);
}
