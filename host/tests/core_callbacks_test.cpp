// PRIVATE. Verifies coreCallbacks() and checkCoreFns(), including core.fn.draw_mod_icon.

#include "game_symbols.hpp"
#include "host_internal.hpp"
#include "olp/core_fns.h"
#include "task_container.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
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

extern "C" void olp_site_event(uint32_t, uint64_t) noexcept {}

namespace {

int g_failures = 0;
std::mutex g_logMutex;
std::vector<std::string> g_logs;

void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

}  // namespace

namespace olp::host {

void LogSink::write(int32_t, const char*, const char*) noexcept {}

void logf(int32_t, const char* fmt, ...) noexcept {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    std::lock_guard<std::mutex> lock(g_logMutex);
    g_logs.emplace_back(buf);
}

Session& session() {
    static Session s;
    return s;
}

void* combatTable() noexcept { return nullptr; }
bool combatModDisabledDebug() noexcept { return false; }
void combatGameplay(bool) noexcept {}
void refreshModSettings() noexcept {}
bool faultInGameplay() noexcept { return false; }
[[noreturn]] void faultEndProcess(const char*) noexcept { std::abort(); }

}  // namespace olp::host

int main() {
    using DrawModIconFn = bool (*)(const void*, const void*, const void*, void*, void*);

    size_t coreCount = 0;
    const olp_binding* core = olp::host::coreCallbacks(&coreCount);
    check(core != nullptr && coreCount > 0, "coreCallbacks returns a non-empty table");

    const olp_binding* drawModIconEntry = nullptr;
    for (size_t i = 0; i < coreCount; ++i) {
        if (core[i].name && std::strcmp(core[i].name, "core.fn.draw_mod_icon") == 0) {
            drawModIconEntry = &core[i];
            break;
        }
    }
    check(drawModIconEntry != nullptr, "core.fn.draw_mod_icon is registered in coreCallbacks");
    check(drawModIconEntry && drawModIconEntry->kind == OLP_BIND_FN && drawModIconEntry->value != 0,
          "core.fn.draw_mod_icon is a non-null OLP_BIND_FN entry");

    if (drawModIconEntry && drawModIconEntry->value != 0) {
        auto fn = reinterpret_cast<DrawModIconFn>(drawModIconEntry->value);
        check(!fn(nullptr, nullptr, nullptr, nullptr, nullptr),
              "core.fn.draw_mod_icon returns false for all-null arguments");
        // Non-null sentinel pointers verify the stub does not dereference any argument.
        const auto* p1 = reinterpret_cast<const void*>(static_cast<uintptr_t>(0x10));
        const auto* p2 = reinterpret_cast<const void*>(static_cast<uintptr_t>(0x20));
        const auto* p3 = reinterpret_cast<const void*>(static_cast<uintptr_t>(0x30));
        auto* p4 = reinterpret_cast<void*>(static_cast<uintptr_t>(0x40));
        auto* p5 = reinterpret_cast<void*>(static_cast<uintptr_t>(0x50));
        check(!fn(p1, p2, p3, p4, p5), "core.fn.draw_mod_icon returns false for non-null dummy pointers");
    }

    size_t taskCount = 0;
    const olp_binding* tasks = olp::host::taskContainerBindings(&taskCount);
    std::vector<olp_binding> all(core, core + coreCount);
    all.insert(all.end(), tasks, tasks + taskCount);

    g_logs.clear();
    std::string err;
    const bool ok = olp::host::checkCoreFns(all.data(), all.size(), err);
    check(ok && err.empty(), "checkCoreFns succeeds with no error");

    bool sawNullWarning = false;
    bool sawDrawModIconNull = false;
    const std::string expectedWired =
        "OLP-CORE-FN wired=" + std::to_string(std::size(olp::kCoreFns)) + "/" + std::to_string(std::size(olp::kCoreFns));
    bool sawAllWired = false;
    for (const std::string& line : g_logs) {
        if (line.find("OLP-CORE-FN null") != std::string::npos) {
            sawNullWarning = true;
            if (line.find("core.fn.draw_mod_icon") != std::string::npos) sawDrawModIconNull = true;
        }
        if (line == expectedWired) sawAllWired = true;
    }
    check(!sawDrawModIconNull, "no OLP-CORE-FN null warning for core.fn.draw_mod_icon");
    check(!sawNullWarning, "no OLP-CORE-FN null warnings for any core.fn.* entry");
    check(sawAllWired, expectedWired.c_str());

    const olp_binding* serverPktEntry = nullptr;
    const olp_binding* clientPktEntry = nullptr;
    const olp_binding* refreshSettingsEntry = nullptr;
    const olp_binding* activeSaveDirEntry = nullptr;
    for (size_t i = 0; i < coreCount; ++i) {
        if (!core[i].name) continue;
        if (std::strcmp(core[i].name, "core.fn.plugin_channel_server_packet") == 0) serverPktEntry = &core[i];
        if (std::strcmp(core[i].name, "core.fn.plugin_channel_client_packet") == 0) clientPktEntry = &core[i];
        if (std::strcmp(core[i].name, "core.fn.refresh_mod_settings") == 0) refreshSettingsEntry = &core[i];
        if (std::strcmp(core[i].name, "core.fn.active_save_directory") == 0) activeSaveDirEntry = &core[i];
    }
    check(refreshSettingsEntry && refreshSettingsEntry->kind == OLP_BIND_FN &&
              refreshSettingsEntry->value == reinterpret_cast<intptr_t>(&olp::host::refreshModSettings),
          "core.fn.refresh_mod_settings is registered in coreCallbacks");
    uint64_t resolvedSaveDir = 0;
    check(activeSaveDirEntry && activeSaveDirEntry->kind == OLP_BIND_FN && activeSaveDirEntry->value != 0 &&
              olp::host::resolveGameSymbol("core.fn.active_save_directory", OL_SYM_FN, &resolvedSaveDir, nullptr) ==
                  OL_SYM_OK &&
              resolvedSaveDir == static_cast<uint64_t>(static_cast<uintptr_t>(activeSaveDirEntry->value)),
          "core.fn.active_save_directory in coreCallbacks matches resolveGameSymbol");
    check(serverPktEntry && serverPktEntry->kind == OLP_BIND_FN && serverPktEntry->value != 0,
          "core.fn.plugin_channel_server_packet is registered");
    check(clientPktEntry && clientPktEntry->kind == OLP_BIND_FN && clientPktEntry->value != 0,
          "core.fn.plugin_channel_client_packet is registered");
    if (serverPktEntry && clientPktEntry) {
        using ServerPktFn = int32_t (OL_CALL*)(uint32_t, const uint8_t*, uint32_t);
        using ClientPktFn = int (OL_CALL*)(const uint8_t*, uint32_t);
        auto serverFn = reinterpret_cast<ServerPktFn>(serverPktEntry->value);
        auto clientFn = reinterpret_cast<ClientPktFn>(clientPktEntry->value);
        static uint32_t lastClientId = 0;
        static const uint8_t* lastData = nullptr;
        static size_t lastSize = 0;
        static int callCount = 0;
        auto& cb = olp::host::session().callbacks;
        cb = {};
        cb.structSize = sizeof(ol_core_callbacks);
        const uint8_t payload[3] = {0xD0, 0x01, 0x02};
        check(serverFn(42u, payload, 3u) == 0 && callCount == 0,
              "core.fn.plugin_channel_server_packet returns 0 (not consumed) without onPluginPacket");
        cb.onPluginPacket = [](uint32_t clientId, const uint8_t* data, size_t size) noexcept {
            lastClientId = clientId;
            lastData = data;
            lastSize = size;
            ++callCount;
        };
        check(serverFn(42u, payload, 3u) == 1 && callCount == 1 && lastClientId == 42u && lastData == payload &&
                  lastSize == 3u,
              "core.fn.plugin_channel_server_packet forwards clientId, data and size and reports consumed");
        // An id that is not a mapped address: a dereference would fault.
        check(serverFn(0xDEADBEEFu, payload, 2u) == 1 && callCount == 2 && lastClientId == 0xDEADBEEFu && lastSize == 2u,
              "core.fn.plugin_channel_server_packet passes clientId by value");
        check(serverFn(0u, payload, 1u) == 1 && callCount == 3 && lastClientId == 0u,
              "core.fn.plugin_channel_server_packet forwards the hosting player's id 0");
        check(clientFn(payload, 2u) == 1 && callCount == 4 && lastClientId == 0xFFFFFFFFu && lastSize == 2u,
              "core.fn.plugin_channel_client_packet forwards host sentinel and size");
        cb.structSize = OL_CORE_CALLBACKS_V1_SIZE;
        check(serverFn(42u, payload, 3u) == 0 && clientFn(payload, 2u) == 1 && callCount == 4,
              "plugin_channel callbacks skip onPluginPacket when structSize is v1");
        cb = {};
    }

    const olp_binding* readResEntry = nullptr;
    const olp_binding* placeholderEntry = nullptr;
    const olp_binding* modelAssetEntry = nullptr;
    for (size_t i = 0; i < coreCount; ++i) {
        if (!core[i].name) continue;
        if (std::strcmp(core[i].name, "core.fn.read_plugin_resource") == 0) readResEntry = &core[i];
        if (std::strcmp(core[i].name, "core.paths.stash_placeholder_definition") == 0) placeholderEntry = &core[i];
        if (std::strcmp(core[i].name, "game.fn.model_component_asset_name") == 0) modelAssetEntry = &core[i];
    }
    check(readResEntry && readResEntry->kind == OLP_BIND_FN && readResEntry->value != 0,
          "core.fn.read_plugin_resource is registered");
    if (readResEntry && readResEntry->value != 0) {
        using ReadResFn = int32_t (OL_CALL*)(const char*, void*, size_t, size_t*);
        auto readResFn = reinterpret_cast<ReadResFn>(readResEntry->value);
        static const char* lastPath = nullptr;
        static void* lastBuffer = nullptr;
        static size_t lastCapacity = 0;
        static int resCalls = 0;
        auto& cb = olp::host::session().callbacks;
        cb.structSize = sizeof(ol_core_callbacks);
        cb.readPluginResource = [](const char* path, void* buffer, size_t capacity, size_t* outSize) noexcept -> int32_t {
            lastPath = path;
            lastBuffer = buffer;
            lastCapacity = capacity;
            if (outSize) *outSize = 7u;
            ++resCalls;
            return OL_OK;
        };
        char buf[16] = {};
        size_t outSize = 99u;
        const char* kPath = "data/hd/global/ui/panel/test.json";
        check(readResFn(kPath, buf, sizeof buf, &outSize) == OL_OK && resCalls == 1 && lastPath == kPath &&
                  lastBuffer == buf && lastCapacity == sizeof buf && outSize == 7u,
              "core.fn.read_plugin_resource forwards arguments and outSize");
        cb.readPluginResource = nullptr;
        outSize = 99u;
        check(readResFn(kPath, buf, sizeof buf, &outSize) == OL_ERR_NOT_FOUND && outSize == 0u,
              "core.fn.read_plugin_resource returns OL_ERR_NOT_FOUND and zeroes outSize when null");
        cb.readPluginResource = [](const char*, void*, size_t, size_t*) noexcept -> int32_t {
            ++resCalls;
            return OL_OK;
        };
        cb.structSize = OL_CORE_CALLBACKS_V1_SIZE;
        outSize = 99u;
        check(readResFn(kPath, buf, sizeof buf, &outSize) == OL_ERR_NOT_FOUND && outSize == 0u && resCalls == 1,
              "core.fn.read_plugin_resource returns OL_ERR_NOT_FOUND and zeroes outSize when outside structSize");
    }

    check(placeholderEntry && placeholderEntry->kind == OLP_BIND_FN && placeholderEntry->value != 0,
          "core.paths.stash_placeholder_definition is registered");
    if (placeholderEntry && placeholderEntry->value != 0) {
        wchar_t exeBuf[MAX_PATH * 2]{};
        const DWORD exeLen = GetModuleFileNameW(nullptr, exeBuf, static_cast<DWORD>(std::size(exeBuf)));
        const std::filesystem::path placeholderFile =
            std::filesystem::path(std::wstring(exeBuf, exeLen)).parent_path() / L"data" / L"stash" /
            L"openloader_stash_tab_body.json";
        std::error_code ec;
        const bool existed = std::filesystem::is_regular_file(placeholderFile, ec);
        if (!existed) {
            std::filesystem::create_directories(placeholderFile.parent_path(), ec);
            std::ofstream out(placeholderFile, std::ios::binary);
            out << "{}";
        }
        using PlaceholderFn = const char* (*)();
        const char* resolved = reinterpret_cast<PlaceholderFn>(placeholderEntry->value)();
        check(resolved && std::strstr(resolved, "openloader_stash_tab_body.json") != nullptr,
              "core.paths.stash_placeholder_definition returns staged placeholder json path");
        if (!existed) std::filesystem::remove(placeholderFile, ec);
    }

    check(modelAssetEntry && modelAssetEntry->kind == OLP_BIND_FN && modelAssetEntry->value != 0,
          "game.fn.model_component_asset_name is registered");
    if (modelAssetEntry && modelAssetEntry->value != 0) {
        using ModelAssetFn = const char* (*)(void*);
        auto modelAssetFn = reinterpret_cast<ModelAssetFn>(modelAssetEntry->value);
        check(modelAssetFn(nullptr) == nullptr, "model_component_asset_name returns nullptr for null modelRef");
        void* nullModel = nullptr;
        check(modelAssetFn(&nullModel) == nullptr, "model_component_asset_name returns nullptr for null *modelRef");
        struct FakeModel {
            uint64_t header;
            const char* assetName;
        };
        const char* expectedName = "objects/dummy/ambient_sound/model/torso.model";
        FakeModel fakeModel{0, expectedName};
        void* modelPtr = &fakeModel;
        check(modelAssetFn(&modelPtr) == expectedName,
              "model_component_asset_name reads *(const char**)(model + 0x8)");
    }

    auto findBinding = [&](const char* name) -> const olp_binding* {
        for (size_t i = 0; i < coreCount; ++i) {
            if (core[i].name && std::strcmp(core[i].name, name) == 0) return &core[i];
        }
        return nullptr;
    };
    auto hasLog = [](const char* needle) -> bool {
        for (const std::string& line : g_logs) {
            if (line.find(needle) != std::string::npos) return true;
        }
        return false;
    };

    const olp_binding* admitEntry = findBinding("core.tcpenv.admit");
    const olp_binding* classifyEntry = findBinding("core.tcpenv.classify_outgoing");
    const olp_binding* deliverEntry = findBinding("core.tcpenv.deliver_client_manifest");
    const olp_binding* forgetEntry = findBinding("core.tcpenv.forget_client");
    const olp_binding* isAdmittedEntry = findBinding("core.tcpenv.is_admitted");
    const olp_binding* resetEntry = findBinding("core.tcpenv.reset");
    const olp_binding* listenerReadyEntry = findBinding("core.hosting.listener_ready");
    const olp_binding* playerEventEntry = findBinding("core.hosting.player_event");
    const olp_binding* hostingStopEntry = findBinding("core.hosting.stop");
    const olp_binding* syncPlayersEntry = findBinding("core.hosting.sync_players");

    check(admitEntry && admitEntry->kind == OLP_BIND_FN && admitEntry->value != 0, "core.tcpenv.admit is registered");
    check(classifyEntry && classifyEntry->kind == OLP_BIND_FN && classifyEntry->value != 0,
          "core.tcpenv.classify_outgoing is registered");
    check(deliverEntry && deliverEntry->kind == OLP_BIND_FN && deliverEntry->value != 0,
          "core.tcpenv.deliver_client_manifest is registered");
    check(forgetEntry && forgetEntry->kind == OLP_BIND_FN && forgetEntry->value != 0,
          "core.tcpenv.forget_client is registered");
    check(isAdmittedEntry && isAdmittedEntry->kind == OLP_BIND_FN && isAdmittedEntry->value != 0,
          "core.tcpenv.is_admitted is registered");
    check(resetEntry && resetEntry->kind == OLP_BIND_FN && resetEntry->value != 0, "core.tcpenv.reset is registered");
    check(listenerReadyEntry && listenerReadyEntry->kind == OLP_BIND_FN && listenerReadyEntry->value != 0,
          "core.hosting.listener_ready is registered");
    check(playerEventEntry && playerEventEntry->kind == OLP_BIND_FN && playerEventEntry->value != 0,
          "core.hosting.player_event is registered");
    check(hostingStopEntry && hostingStopEntry->kind == OLP_BIND_FN && hostingStopEntry->value != 0,
          "core.hosting.stop is registered");
    check(syncPlayersEntry && syncPlayersEntry->kind == OLP_BIND_FN && syncPlayersEntry->value != 0,
          "core.hosting.sync_players is registered");

    if (admitEntry && classifyEntry && deliverEntry && forgetEntry && isAdmittedEntry && resetEntry &&
        listenerReadyEntry && playerEventEntry && hostingStopEntry && syncPlayersEntry) {
        using AdmitFn = bool (*)(void*, void*);
        using ClassifyFn = int (*)(void*);
        using DeliverFn = bool (*)();
        using ForgetFn = void (*)(int32_t);
        using IsAdmittedFn = bool (*)(void*);
        using ResetFn = void (*)();
        using ListenerReadyFn = void (*)(uint16_t);
        using PlayerEventFn = void (*)(void*, int);
        using HostingStopFn = void (*)();
        using SyncPlayersFn = void (*)(void*);

        auto admitFn = reinterpret_cast<AdmitFn>(admitEntry->value);
        auto classifyFn = reinterpret_cast<ClassifyFn>(classifyEntry->value);
        auto deliverFn = reinterpret_cast<DeliverFn>(deliverEntry->value);
        auto forgetFn = reinterpret_cast<ForgetFn>(forgetEntry->value);
        auto isAdmittedFn = reinterpret_cast<IsAdmittedFn>(isAdmittedEntry->value);
        auto resetFn = reinterpret_cast<ResetFn>(resetEntry->value);
        auto listenerReadyFn = reinterpret_cast<ListenerReadyFn>(listenerReadyEntry->value);
        auto playerEventFn = reinterpret_cast<PlayerEventFn>(playerEventEntry->value);
        auto hostingStopFn = reinterpret_cast<HostingStopFn>(hostingStopEntry->value);
        auto syncPlayersFn = reinterpret_cast<SyncPlayersFn>(syncPlayersEntry->value);

        // The client id sits at a non-zero offset so a hardcoded offset 0 would read the wrong word.
        struct FakeClient {
            uint32_t notTheId[4];
            uint32_t id;
        };
        struct FakeSpan {
            const uint8_t* end;
            const uint8_t* begin;
        };
        static const char kTcpEnvTable[] = R"(schema = "olp-bindings/1"

[image]
key = "tcpenv-test"
time_date_stamp = 0x1
size_of_image = 0x100000
image_base = 0x140000000

[[binding]]
name = "game.field.client.id"
kind = "field"
value = 0x10
groups = ["host"]
evidence = "test"

[[binding]]
name = "game.field.byte_span.begin"
kind = "field"
value = 0x8
groups = ["network"]
evidence = "test"

[[binding]]
name = "game.field.byte_span.end"
kind = "field"
value = 0x0
groups = ["network"]
evidence = "test"
)";
        char parseErr[256] = {};
        olp_bindings_t* table = olp_bindings_parse(kTcpEnvTable, sizeof kTcpEnvTable - 1, parseErr, sizeof parseErr);
        check(table != nullptr, "tcpenv test binding table parses");

        static int deliverCalls = 0, classifyCalls = 0, admitCalls = 0, isAdmittedCalls = 0, forgetCalls = 0,
                   resetCalls = 0;
        static uint8_t deliverResult = 1, admitResult = 1, isAdmittedResult = 1;
        static int32_t classifyResult = OL_TCPENV_OUT_QUEUED;
        static void* seenUd = nullptr;
        static const uint8_t* seenPacket = nullptr;
        static uint32_t seenSize = 0, seenCid = 0, forgotCid = 0;
        static std::vector<uint32_t> forgotten;
        static std::mutex forgottenMutex;

        auto& cb = olp::host::session().callbacks;
        auto installAll = [&cb]() {
            cb = {};
            cb.structSize = sizeof(ol_core_callbacks);
            cb.tcpenvDeliverClientManifest = [](void* ud) noexcept -> uint8_t {
                ++deliverCalls;
                seenUd = ud;
                return deliverResult;
            };
            cb.tcpenvClassifyOutgoing = [](void* ud, const uint8_t* packet, uint32_t size) noexcept -> int32_t {
                ++classifyCalls;
                seenUd = ud;
                seenPacket = packet;
                seenSize = size;
                return classifyResult;
            };
            cb.tcpenvAdmit = [](void* ud, uint32_t cid) noexcept -> uint8_t {
                ++admitCalls;
                seenUd = ud;
                seenCid = cid;
                return admitResult;
            };
            cb.tcpenvIsAdmitted = [](void* ud, uint32_t cid) noexcept -> uint8_t {
                ++isAdmittedCalls;
                seenUd = ud;
                seenCid = cid;
                return isAdmittedResult;
            };
            cb.tcpenvForgetClient = [](void* ud, uint32_t cid) noexcept {
                std::lock_guard<std::mutex> lock(forgottenMutex);
                ++forgetCalls;
                seenUd = ud;
                forgotCid = cid;
                forgotten.push_back(cid);
            };
            cb.tcpenvReset = [](void* ud) noexcept {
                ++resetCalls;
                seenUd = ud;
            };
        };

        FakeClient client1{{0xAAAAAAAAu, 0xAAAAAAAAu, 0xAAAAAAAAu, 0xAAAAAAAAu}, 101u};
        FakeClient client2{{}, 202u};
        int fakeGame = 0;
        const uint8_t bytes[5] = {0x15, 1, 2, 3, 4};
        FakeSpan span{bytes + sizeof bytes, bytes};

        installAll();
        g_logs.clear();
        check(!admitFn(&client1, &fakeGame) && admitCalls == 0 && hasLog("game.field.client.id is unbound"),
              "core.tcpenv.admit fails closed while game.field.client.id is unbound");
        check(classifyFn(&span) == OL_TCPENV_OUT_NO_SESSION && classifyCalls == 0,
              "core.tcpenv.classify_outgoing fails closed while game.field.byte_span is unbound");

        olp::host::bindGameSymbols(table, 0x140000000u);

        seenUd = &fakeGame;
        deliverResult = 1;
        check(deliverFn() && deliverCalls == 1 && seenUd == nullptr, "core.tcpenv.deliver_client_manifest forwards 1");
        deliverResult = 0;
        check(!deliverFn() && deliverCalls == 2, "core.tcpenv.deliver_client_manifest forwards 0");

        classifyResult = OL_TCPENV_OUT_QUEUED;
        check(classifyFn(&span) == OL_TCPENV_OUT_QUEUED && classifyCalls == 1 && seenPacket == bytes &&
                  seenSize == sizeof bytes,
              "core.tcpenv.classify_outgoing forwards the span from game.field.byte_span.{begin,end}");
        classifyResult = OL_TCPENV_OUT_OVERFLOW;
        check(classifyFn(&span) == OL_TCPENV_OUT_OVERFLOW && classifyCalls == 2,
              "core.tcpenv.classify_outgoing returns the core's verdict unchanged");
        FakeSpan reversed{bytes, bytes + 1};
        check(classifyFn(&reversed) == OL_TCPENV_OUT_NO_SESSION && classifyFn(nullptr) == OL_TCPENV_OUT_NO_SESSION &&
                  classifyCalls == 2,
              "core.tcpenv.classify_outgoing ends the session for a null or reversed span");

        admitResult = 1;
        check(admitFn(&client1, &fakeGame) && admitCalls == 1 && seenCid == 101u,
              "core.tcpenv.admit forwards the id at game.field.client.id");
        admitResult = 0;
        check(!admitFn(&client2, &fakeGame) && admitCalls == 2 && seenCid == 202u,
              "core.tcpenv.admit forwards a refusal");
        check(!admitFn(nullptr, &fakeGame) && admitCalls == 2, "core.tcpenv.admit refuses a null client");

        isAdmittedResult = 1;
        check(isAdmittedFn(&client1) && isAdmittedCalls == 1 && seenCid == 101u, "core.tcpenv.is_admitted forwards 1");
        isAdmittedResult = 0;
        check(!isAdmittedFn(&client2) && isAdmittedCalls == 2 && seenCid == 202u, "core.tcpenv.is_admitted forwards 0");
        check(!isAdmittedFn(nullptr) && isAdmittedCalls == 2, "core.tcpenv.is_admitted is false for a null client");

        forgetFn(-1);
        check(forgetCalls == 1 && forgotCid == 0xFFFFFFFFu, "core.tcpenv.forget_client forwards the id as uint32_t");
        resetFn();
        check(resetCalls == 1 && seenUd == nullptr, "core.tcpenv.reset forwards");

        const auto legacyFailsClosed = [&](uint32_t structSize, const char* what) {
            cb.structSize = structSize;
            const int before = deliverCalls + classifyCalls + admitCalls + isAdmittedCalls + forgetCalls + resetCalls;
            deliverResult = admitResult = isAdmittedResult = 1;
            g_logs.clear();
            const bool closed = !deliverFn() && classifyFn(&span) == OL_TCPENV_OUT_NO_SESSION &&
                                !admitFn(&client1, &fakeGame) && !isAdmittedFn(&client1);
            forgetFn(7);
            resetFn();
            const int after = deliverCalls + classifyCalls + admitCalls + isAdmittedCalls + forgetCalls + resetCalls;
            check(closed && after == before && hasLog("no tcpenvDeliverClientManifest") &&
                      hasLog("no tcpenvClassifyOutgoing") && hasLog("no tcpenvAdmit"),
                  what);
        };
        legacyFailsClosed(static_cast<uint32_t>(offsetof(ol_core_callbacks, tcpenvReset)),
                          "a core whose structSize stops short of tcpenvReset fails closed and is never called");
        legacyFailsClosed(OL_CORE_CALLBACKS_V1_SIZE, "a v1 core fails closed for every tcpenv callback");

        cb = {};
        cb.structSize = sizeof(ol_core_callbacks);
        g_logs.clear();
        check(!deliverFn() && classifyFn(&span) == OL_TCPENV_OUT_NO_SESSION && !admitFn(&client1, &fakeGame) &&
                  !isAdmittedFn(&client1),
              "null tcpenv callbacks fail closed");
        forgetFn(7);
        resetFn();
        check(hasLog("no tcpenvDeliverClientManifest") && hasLog("no tcpenvClassifyOutgoing") &&
                  hasLog("no tcpenvAdmit"),
              "null tcpenv callbacks log an error");

        installAll();
        forgotten.clear();
        g_logs.clear();
        listenerReadyFn(4000u);
        check(hasLog("OLP-HOSTING listener_ready port=4000"), "core.hosting.listener_ready logs bound port");
        playerEventFn(nullptr, 0);
        playerEventFn(&client1, 0);
        check(hasLog("OLP-HOSTING player_joined cid=101 players=1"), "core.hosting.player_event tracks join");
        playerEventFn(&client2, 0);
        check(hasLog("OLP-HOSTING player_joined cid=202 players=2"), "core.hosting.player_event tracks second join");
        check(forgotten.empty(), "core.hosting.player_event(joined) forgets nobody");
        const size_t logsBeforeSync = g_logs.size();
        syncPlayersFn(&fakeGame);
        syncPlayersFn(nullptr);
        check(g_logs.size() == logsBeforeSync, "core.hosting.sync_players does not spam logs");
        playerEventFn(&client1, 1);
        check(hasLog("OLP-HOSTING player_left cid=101 players=1"), "core.hosting.player_event tracks leave");
        check(forgotten.size() == 1 && forgotten[0] == 101u,
              "core.hosting.player_event(left) forgets the client's environment record");
        hostingStopFn();
        check(hasLog("OLP-HOSTING stop port=4000 players=1"), "core.hosting.stop logs previous port and player count");
        g_logs.clear();
        hostingStopFn();
        check(hasLog("OLP-HOSTING stop port=0 players=0"), "core.hosting.stop resets listener and player state");

        forgotten.clear();
        std::vector<std::thread> workers;
        for (uint32_t t = 0; t < 4; ++t) {
            workers.emplace_back([&, t]() {
                for (uint32_t i = 0; i < 64; ++i) {
                    FakeClient c{{}, (t + 1u) * 1000u + i};
                    admitFn(&c, &fakeGame);
                    (void)isAdmittedFn(&c);
                    playerEventFn(&c, 0);
                    syncPlayersFn(&fakeGame);
                    playerEventFn(&c, 1);
                }
            });
        }
        for (std::thread& w : workers) w.join();
        hostingStopFn();
        check(forgotten.size() == 4u * 64u, "concurrent leaves each forget their client");

        cb = {};
        olp::host::unbindGameSymbols();
        olp_bindings_free(table);
    }

    const olp_binding* checkInvPageEntry = nullptr;
    const olp_binding* monsterDeathEntry = nullptr;
    for (size_t i = 0; i < coreCount; ++i) {
        if (!core[i].name) continue;
        if (std::strcmp(core[i].name, "core.fn.check_inventory_page") == 0) checkInvPageEntry = &core[i];
        if (std::strcmp(core[i].name, "core.fn.dispatch_monster_death") == 0) monsterDeathEntry = &core[i];
    }
    check(checkInvPageEntry && checkInvPageEntry->kind == OLP_BIND_FN && checkInvPageEntry->value != 0,
          "core.fn.check_inventory_page is registered");
    if (checkInvPageEntry && checkInvPageEntry->value != 0) {
        using CheckInvPageFn = bool (*)(intptr_t);
        auto checkInvPageFn = reinterpret_cast<CheckInvPageFn>(checkInvPageEntry->value);
        static intptr_t lastOwner = 0;
        static int invPageCalls = 0;
        static bool invPageResult = true;
        auto& cb = olp::host::session().callbacks;
        cb = {};
        cb.structSize = sizeof(ol_core_callbacks);
        check(!checkInvPageFn(0x1234), "core.fn.check_inventory_page returns false when callback is null");
        cb.onCheckInventoryPage = [](intptr_t owner) noexcept -> bool {
            lastOwner = owner;
            ++invPageCalls;
            return invPageResult;
        };
        invPageResult = true;
        check(checkInvPageFn(0x1234) && invPageCalls == 1 && lastOwner == 0x1234,
              "core.fn.check_inventory_page forwards owner and returns true");
        invPageResult = false;
        check(!checkInvPageFn(0x5678) && invPageCalls == 2 && lastOwner == 0x5678,
              "core.fn.check_inventory_page forwards owner and returns false");
        invPageResult = true;
        cb.structSize = static_cast<uint32_t>(offsetof(ol_core_callbacks, onCheckInventoryPage));
        check(!checkInvPageFn(0x9999) && invPageCalls == 2,
              "core.fn.check_inventory_page fails closed when outside structSize");
    }

    check(monsterDeathEntry && monsterDeathEntry->kind == OLP_BIND_FN && monsterDeathEntry->value != 0,
          "core.fn.dispatch_monster_death is registered");
    if (monsterDeathEntry && monsterDeathEntry->value != 0) {
        using MonsterDeathFn = void (*)(const void*);
        auto monsterDeathFn = reinterpret_cast<MonsterDeathFn>(monsterDeathEntry->value);
        static const void* lastEvent = nullptr;
        static uint32_t lastEventSize = 0;
        static int deathCalls = 0;
        auto& cb = olp::host::session().callbacks;
        cb = {};
        cb.structSize = sizeof(ol_core_callbacks);
        alignas(8) uint8_t eventBuf[0x38] = {};
        monsterDeathFn(eventBuf);
        check(deathCalls == 0, "core.fn.dispatch_monster_death is a no-op when callback is null");
        cb.onDispatchMonsterDeath = [](const void* eventData, uint32_t eventSize) noexcept {
            lastEvent = eventData;
            lastEventSize = eventSize;
            ++deathCalls;
        };
        monsterDeathFn(nullptr);
        check(deathCalls == 0, "core.fn.dispatch_monster_death is a no-op for nullptr event");
        monsterDeathFn(eventBuf);
        check(deathCalls == 1 && lastEvent == eventBuf && lastEventSize == 0x38u,
              "core.fn.dispatch_monster_death defaults zero structSize to 0x38");
        const uint32_t explicitSize = 0x44u;
        std::memcpy(eventBuf, &explicitSize, sizeof explicitSize);
        monsterDeathFn(eventBuf);
        check(deathCalls == 2 && lastEvent == eventBuf && lastEventSize == 0x44u,
              "core.fn.dispatch_monster_death forwards non-zero leading structSize");
        cb.structSize = static_cast<uint32_t>(offsetof(ol_core_callbacks, onDispatchMonsterDeath));
        monsterDeathFn(eventBuf);
        check(deathCalls == 2, "core.fn.dispatch_monster_death fails closed when outside structSize");
    }

    const olp_binding* kbEnumEntry = findBinding("core.keybind.enum_actions");
    const olp_binding* kbAssignEntry = findBinding("core.keybind.assign");
    const olp_binding* kbClearEntry = findBinding("core.keybind.clear");
    const olp_binding* kbActionNameEntry = findBinding("core.keybind.action_name");
    const olp_binding* kbKeyTextEntry = findBinding("core.keybind.key_text");
    const olp_binding* kbIsBoundEntry = findBinding("core.keybind.is_bound");
    const olp_binding* kbPanelEventEntry = findBinding("core.keybind.panel_event");

    check(kbEnumEntry && kbEnumEntry->kind == OLP_BIND_FN && kbEnumEntry->value != 0,
          "core.keybind.enum_actions is registered");
    check(kbAssignEntry && kbAssignEntry->kind == OLP_BIND_FN && kbAssignEntry->value != 0,
          "core.keybind.assign is registered");
    check(kbClearEntry && kbClearEntry->kind == OLP_BIND_FN && kbClearEntry->value != 0,
          "core.keybind.clear is registered");
    check(kbActionNameEntry && kbActionNameEntry->kind == OLP_BIND_FN && kbActionNameEntry->value != 0,
          "core.keybind.action_name is registered");
    check(kbKeyTextEntry && kbKeyTextEntry->kind == OLP_BIND_FN && kbKeyTextEntry->value != 0,
          "core.keybind.key_text is registered");
    check(kbIsBoundEntry && kbIsBoundEntry->kind == OLP_BIND_FN && kbIsBoundEntry->value != 0,
          "core.keybind.is_bound is registered");
    check(kbPanelEventEntry && kbPanelEventEntry->kind == OLP_BIND_FN && kbPanelEventEntry->value != 0,
          "core.keybind.panel_event is registered");

    if (kbEnumEntry && kbAssignEntry && kbClearEntry && kbActionNameEntry && kbKeyTextEntry && kbIsBoundEntry &&
        kbPanelEventEntry) {
        using EnumActionsFn = uint32_t (OL_CALL*)(ol_keybind_action_visitor_fn, void*);
        using AssignFn = uint8_t (OL_CALL*)(int32_t, int32_t, uint32_t, const char**);
        using ClearFn = uint8_t (OL_CALL*)(int32_t, int32_t);
        using ActionNameFn = const char* (OL_CALL*)(int32_t);
        using KeyTextFn = const char* (OL_CALL*)(int32_t, int32_t);
        using IsBoundFn = uint8_t (OL_CALL*)(int32_t, int32_t);
        using PanelEventFn = void (OL_CALL*)(uint32_t, uint32_t);

        auto enumFn = reinterpret_cast<EnumActionsFn>(kbEnumEntry->value);
        auto assignFn = reinterpret_cast<AssignFn>(kbAssignEntry->value);
        auto clearFn = reinterpret_cast<ClearFn>(kbClearEntry->value);
        auto actionNameFn = reinterpret_cast<ActionNameFn>(kbActionNameEntry->value);
        auto keyTextFn = reinterpret_cast<KeyTextFn>(kbKeyTextEntry->value);
        auto isBoundFn = reinterpret_cast<IsBoundFn>(kbIsBoundEntry->value);
        auto panelEventFn = reinterpret_cast<PanelEventFn>(kbPanelEventEntry->value);

        auto& cb = olp::host::session().callbacks;
        cb = {};
        cb.structSize = sizeof(ol_core_callbacks);

        void* const fakeUd = reinterpret_cast<void*>(static_cast<uintptr_t>(0x9000));
        const char* errOut = "stale";
        check(enumFn(nullptr, fakeUd) == 0u, "null onKeybindEnumActions returns 0");
        check(assignFn(10, 0, 0x41u, &errOut) == 0u && errOut == nullptr,
              "null onKeybindAssign returns 0 and clears errOut");
        check(clearFn(10, 0) == 0u, "null onKeybindClear returns 0");
        check(actionNameFn(10) == nullptr, "null onKeybindActionName returns nullptr");
        check(keyTextFn(10, 0) == nullptr, "null onKeybindKeyText returns nullptr");
        check(isBoundFn(10, 0) == 0u, "null onKeybindIsBound returns 0");
        panelEventFn(1u, 2u);

        static int enumCalls = 0, assignCalls = 0, clearCalls = 0, nameCalls = 0;
        static int keyTextCalls = 0, isBoundCalls = 0, panelEventCalls = 0, visitorCalls = 0;
        static void* seenUd = reinterpret_cast<void*>(static_cast<uintptr_t>(0x1));
        static int32_t seenAction = 0, seenSlot = 0;
        static uint32_t seenKey = 0, seenEventKind = 0, seenEventArg = 0;
        static const char* seenCat = nullptr;
        static const char* seenDisp = nullptr;

        cb.onKeybindEnumActions = [](void* ud, ol_keybind_action_visitor_fn visitor, void* vud) noexcept -> uint32_t {
            ++enumCalls;
            seenUd = ud;
            if (visitor) visitor(100, "Plugin", "Open Bag", vud);
            return 1u;
        };
        cb.onKeybindAssign = [](void* ud, int32_t actionId, int32_t slot, uint32_t encodedKey,
                                const char** err) noexcept -> uint8_t {
            ++assignCalls;
            seenUd = ud;
            seenAction = actionId;
            seenSlot = slot;
            seenKey = encodedKey;
            if (err) *err = "conflict";
            return 1u;
        };
        cb.onKeybindClear = [](void* ud, int32_t actionId, int32_t slot) noexcept -> uint8_t {
            ++clearCalls;
            seenUd = ud;
            seenAction = actionId;
            seenSlot = slot;
            return 1u;
        };
        cb.onKeybindActionName = [](void* ud, int32_t actionId) noexcept -> const char* {
            ++nameCalls;
            seenUd = ud;
            seenAction = actionId;
            return "Open Bag";
        };
        cb.onKeybindKeyText = [](void* ud, int32_t actionId, int32_t slot) noexcept -> const char* {
            ++keyTextCalls;
            seenUd = ud;
            seenAction = actionId;
            seenSlot = slot;
            return "Ctrl+B";
        };
        cb.onKeybindIsBound = [](void* ud, int32_t actionId, int32_t slot) noexcept -> uint8_t {
            ++isBoundCalls;
            seenUd = ud;
            seenAction = actionId;
            seenSlot = slot;
            return 1u;
        };
        cb.onKeybindPanelEvent = [](void* ud, uint32_t eventKind, uint32_t arg) noexcept {
            ++panelEventCalls;
            seenUd = ud;
            seenEventKind = eventKind;
            seenEventArg = arg;
        };

        auto actionVisitor = [](int32_t actionId, const char* category, const char* displayName, void* vud) {
            ++visitorCalls;
            if (vud == reinterpret_cast<void*>(static_cast<uintptr_t>(0x9000))) {
                seenAction = actionId;
                seenCat = category;
                seenDisp = displayName;
            }
        };
        check(enumFn(actionVisitor, fakeUd) == 1u && enumCalls == 1 && seenUd == nullptr && visitorCalls == 1 &&
                  seenAction == 100 && seenCat && std::strcmp(seenCat, "Plugin") == 0 && seenDisp &&
                  std::strcmp(seenDisp, "Open Bag") == 0,
              "core.keybind.enum_actions forwards visitor and userData");

        errOut = nullptr;
        seenUd = fakeUd;
        check(assignFn(101, 1, 0x42u, &errOut) == 1u && assignCalls == 1 && seenUd == nullptr && seenAction == 101 &&
                  seenSlot == 1 && seenKey == 0x42u && errOut && std::strcmp(errOut, "conflict") == 0,
              "core.keybind.assign forwards args and errOut");

        seenUd = fakeUd;
        check(clearFn(102, 2) == 1u && clearCalls == 1 && seenUd == nullptr && seenAction == 102 && seenSlot == 2,
              "core.keybind.clear forwards actionId and slot");

        seenUd = fakeUd;
        const char* gotName = actionNameFn(103);
        check(gotName && std::strcmp(gotName, "Open Bag") == 0 && nameCalls == 1 && seenUd == nullptr &&
                  seenAction == 103,
              "core.keybind.action_name forwards actionId and returns text");

        seenUd = fakeUd;
        const char* gotKey = keyTextFn(104, 0);
        check(gotKey && std::strcmp(gotKey, "Ctrl+B") == 0 && keyTextCalls == 1 && seenUd == nullptr &&
                  seenAction == 104 && seenSlot == 0,
              "core.keybind.key_text forwards actionId and slot and returns text");

        seenUd = fakeUd;
        check(isBoundFn(105, 1) == 1u && isBoundCalls == 1 && seenUd == nullptr && seenAction == 105 && seenSlot == 1,
              "core.keybind.is_bound forwards actionId and slot");

        seenUd = fakeUd;
        panelEventFn(OL_KEYBIND_PANEL_EVENT_RESET_DEFAULTS, 7u);
        check(panelEventCalls == 1 && seenUd == nullptr && seenEventKind == OL_KEYBIND_PANEL_EVENT_RESET_DEFAULTS &&
                  seenEventArg == 7u,
              "core.keybind.panel_event forwards eventKind and arg");

        cb.structSize = static_cast<uint32_t>(offsetof(ol_core_callbacks, onKeybindEnumActions));
        check(enumFn(actionVisitor, fakeUd) == 0u && enumCalls == 1,
              "truncated structSize skips onKeybindEnumActions");

        cb.structSize = static_cast<uint32_t>(offsetof(ol_core_callbacks, onKeybindAssign));
        errOut = "stale";
        check(assignFn(101, 1, 0x42u, &errOut) == 0u && errOut == nullptr && assignCalls == 1,
              "truncated structSize skips onKeybindAssign and clears errOut");

        cb.structSize = static_cast<uint32_t>(offsetof(ol_core_callbacks, onKeybindClear));
        check(clearFn(102, 2) == 0u && clearCalls == 1, "truncated structSize skips onKeybindClear");

        cb.structSize = static_cast<uint32_t>(offsetof(ol_core_callbacks, onKeybindActionName));
        check(actionNameFn(103) == nullptr && nameCalls == 1, "truncated structSize skips onKeybindActionName");

        cb.structSize = static_cast<uint32_t>(offsetof(ol_core_callbacks, onKeybindKeyText));
        check(keyTextFn(104, 0) == nullptr && keyTextCalls == 1, "truncated structSize skips onKeybindKeyText");

        cb.structSize = static_cast<uint32_t>(offsetof(ol_core_callbacks, onKeybindIsBound));
        check(isBoundFn(105, 1) == 0u && isBoundCalls == 1, "truncated structSize skips onKeybindIsBound");

        cb.structSize = static_cast<uint32_t>(offsetof(ol_core_callbacks, onKeybindPanelEvent));
        panelEventFn(OL_KEYBIND_PANEL_EVENT_CAPTURE_STATE, 9u);
        check(panelEventCalls == 1, "truncated structSize skips onKeybindPanelEvent");
    }

    const olp_binding* isLoaderMsgEntry = findBinding("core.fn.is_loader_plugin_message");
    check(isLoaderMsgEntry && isLoaderMsgEntry->kind == OLP_BIND_FN && isLoaderMsgEntry->value != 0,
          "core.fn.is_loader_plugin_message is registered");
    if (isLoaderMsgEntry && isLoaderMsgEntry->value != 0) {
        using IsLoaderPluginMsgFn = bool (*)(void*);
        struct PluginPacketSpan {
            const uint8_t* begin;
            const uint8_t* end;
        };
        static_assert(sizeof(PluginPacketSpan) == 16);
        auto isLoaderMsgFn = reinterpret_cast<IsLoaderPluginMsgFn>(isLoaderMsgEntry->value);
        static int uiMessageCalls = 0;
        auto& cb = olp::host::session().callbacks;
        cb = {};
        cb.structSize = sizeof(ol_core_callbacks);
        cb.onUiMessage = [](void*) noexcept -> int32_t {
            ++uiMessageCalls;
            return 1;
        };
        const uint8_t packet[4] = {0x15, 0x01, 0x02, 0x03};
        PluginPacketSpan stackSpan{packet, packet + sizeof packet};
        check(!isLoaderMsgFn(&stackSpan) && uiMessageCalls == 0,
              "core.fn.is_loader_plugin_message returns false for 16-byte PluginPacketSpan without calling onUiMessage");

        // Place the 16-byte span at the end of a committed page before a PAGE_NOACCESS page to catch any OOB read.
        SYSTEM_INFO si{};
        GetSystemInfo(&si);
        const size_t pageSize = si.dwPageSize ? static_cast<size_t>(si.dwPageSize) : 4096u;
        auto* guardedRegion =
            static_cast<uint8_t*>(VirtualAlloc(nullptr, pageSize * 2, MEM_RESERVE, PAGE_NOACCESS));
        bool guardedOk = false;
        if (guardedRegion && VirtualAlloc(guardedRegion, pageSize, MEM_COMMIT, PAGE_READWRITE)) {
            auto* boundedSpan =
                reinterpret_cast<PluginPacketSpan*>(guardedRegion + pageSize - sizeof(PluginPacketSpan));
            *boundedSpan = PluginPacketSpan{packet, packet + sizeof packet};
            guardedOk = !isLoaderMsgFn(boundedSpan) && uiMessageCalls == 0;
        }
        if (guardedRegion) VirtualFree(guardedRegion, 0, MEM_RELEASE);
        check(guardedOk,
              "core.fn.is_loader_plugin_message does not read past a page-bounded 16-byte PluginPacketSpan");

        check(!isLoaderMsgFn(nullptr) && uiMessageCalls == 0,
              "core.fn.is_loader_plugin_message returns false for nullptr without calling onUiMessage");
        cb = {};
    }

    const olp_binding* leaveCsEntry = findBinding("core.fn.leave_critical_section");
    check(leaveCsEntry && leaveCsEntry->kind == OLP_BIND_FN && leaveCsEntry->value != 0,
          "core.fn.leave_critical_section is registered");
    if (leaveCsEntry && leaveCsEntry->value != 0) {
        using LeaveCsFn = void (*)(void*);
        auto leaveCsFn = reinterpret_cast<LeaveCsFn>(leaveCsEntry->value);

        leaveCsFn(nullptr);
        check(true, "core.fn.leave_critical_section ignores nullptr");

        CRITICAL_SECTION cs{};
        InitializeCriticalSection(&cs);
        EnterCriticalSection(&cs);

        auto probeTryEnter = [&cs]() -> bool {
            bool acquired = false;
            std::thread worker([&cs, &acquired]() {
                if (TryEnterCriticalSection(&cs) != FALSE) {
                    acquired = true;
                    LeaveCriticalSection(&cs);
                }
            });
            worker.join();
            return acquired;
        };

        const bool acquiredBefore = probeTryEnter();
        check(!acquiredBefore, "worker TryEnterCriticalSection returns FALSE while main thread holds lock");

        leaveCsFn(&cs);
        const bool acquiredAfter = probeTryEnter();
        check(acquiredAfter, "worker TryEnterCriticalSection returns TRUE after core.fn.leave_critical_section");
        if (!acquiredAfter) LeaveCriticalSection(&cs);

        DeleteCriticalSection(&cs);
    }

    check(findBinding("core.settings.debug_mode") == nullptr,
          "core.settings.debug_mode is owned by SettingsHost::Table(), not duplicated in coreCallbacks");

    const olp_binding* policyDisabledDebugEntry = findBinding("core.debug.policy_disabled_debug");
    check(policyDisabledDebugEntry && policyDisabledDebugEntry->kind == OLP_BIND_FN &&
              policyDisabledDebugEntry->value != 0,
          "core.debug.policy_disabled_debug is registered");
    if (policyDisabledDebugEntry && policyDisabledDebugEntry->value != 0) {
        using PolicyDisabledDebugFn = bool (*)();
        auto policyDisabledDebugFn = reinterpret_cast<PolicyDisabledDebugFn>(policyDisabledDebugEntry->value);
        check(!policyDisabledDebugFn(), "core.debug.policy_disabled_debug defaults to false");
        olp::host::setCoreDebugModePolicyDisabled(true);
        check(policyDisabledDebugFn(),
              "core.debug.policy_disabled_debug returns true after setCoreDebugModePolicyDisabled(true)");
        olp::host::setCoreDebugModePolicyDisabled(false);
        check(!policyDisabledDebugFn(),
              "core.debug.policy_disabled_debug returns false after setCoreDebugModePolicyDisabled(false)");
    }

    std::printf("%s core_callbacks_test (%d failures)\n", g_failures ? "FAIL" : "PASS", g_failures);
    return g_failures ? 1 : 0;
}
