// Contract test: the host wire as service families see it, GameSymbols over HostServices and the CoreEventHub fan-out.
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__linux__)
#include <sys/mman.h>
#include <unistd.h>
#endif

#include <openloader/core/core_event_hub.h>
#include <openloader/core/game_symbols.h>
#include <openloader/core/native_ui_helpers.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

static int g_failures = 0;

#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::fprintf(stderr, "%s(%d): FAIL: %s\n", __FILE__, __LINE__, #cond);  \
            ++g_failures;                                                           \
        }                                                                           \
    } while (0)

namespace {

using openloader::core::CoreEventHub;
using openloader::core::GameSymbols;
using openloader::internal::GameEventSink;

int fakeGameFunction(int value) { return value + 1; }
int fakeGlobal = 0;

class FakeHost final : public openloader::internal::HostServices {
public:
    openloader::internal::AttachSnapshot snapshot;

    const openloader::internal::AttachSnapshot& attach() const noexcept override { return snapshot; }
    bool hasLogSink() const noexcept override { return false; }
    bool hasPostToGameThread() const noexcept override { return false; }
    bool hasVfsRead() const noexcept override { return false; }
    bool hasGameSymbols() const noexcept override { return true; }
    void log(ol_log_level_t, const char*, const char*) noexcept override {}
    int32_t postToGameThread(ol_task_fn, void*) noexcept override { return OL_ERR_UNAVAILABLE; }
    int32_t vfsRead(const char*, void*, size_t, size_t*) noexcept override { return OL_ERR_UNAVAILABLE; }

    int32_t resolveGameSymbol(const char* name, ol_symbol_kind_t kind, uint64_t* outValue) noexcept override {
        const struct {
            const char* name;
            ol_symbol_kind_t kind;
            uint64_t value;
        } table[] = {
            {"game.fn.x", OL_SYM_FN, reinterpret_cast<uintptr_t>(&fakeGameFunction)},
            {"game.var.x", OL_SYM_VAR, reinterpret_cast<uintptr_t>(&fakeGlobal)},
            {"game.field.first", OL_SYM_FIELD, 0},
            {"game.const.x", OL_SYM_CONST, 42},
        };
        for (const auto& entry : table) {
            if (entry.kind == kind && std::strcmp(entry.name, name) == 0) {
                *outValue = entry.value;
                return OL_SYM_OK;
            }
        }
        return OL_SYM_NOT_FOUND;
    }
};

void test_game_symbols() {
    FakeHost host;
    const GameSymbols symbols(host);
    CHECK(symbols.Fn<int (*)(int)>("game.fn.x") == &fakeGameFunction);
    CHECK(symbols.Var("game.var.x") == &fakeGlobal);
    CHECK(symbols.Field("game.field.first") == uintptr_t{0});
    CHECK(symbols.Const("game.const.x") == uint64_t{42});
    CHECK(symbols.Fn<int (*)(int)>("game.fn.absent") == nullptr);
    CHECK(symbols.Var("game.fn.x") == nullptr);
    CHECK(!symbols.Field("game.const.x").has_value());
    CHECK(!symbols.Const("game.const.absent").has_value());
}

struct Family final : GameEventSink {
    Family(std::string tag, std::vector<std::string>& seen, bool consumes) : tag_(std::move(tag)), seen_(seen), consumes_(consumes) {}

    void onOverlayFrame() noexcept override { seen_.push_back(tag_ + " overlay"); }
    bool onKeyEvent(uint32_t key, bool down) noexcept override {
        seen_.push_back(tag_ + " key " + std::to_string(key) + (down ? " down" : " up"));
        return consumes_;
    }
    bool onUiMessage(void*) noexcept override {
        seen_.push_back(tag_ + " message");
        return consumes_;
    }
    bool onItemGridEvent(const ol_item_grid_event& event) noexcept override {
        seen_.push_back(tag_ + " item " + std::to_string(event.cellY));
        return consumes_;
    }
    void onPluginPacket(uint32_t client, const uint8_t*, size_t size) noexcept override {
        seen_.push_back(tag_ + " packet " + std::to_string(client) + " " + std::to_string(size));
    }

    std::string tag_;
    std::vector<std::string>& seen_;
    bool consumes_;
};

void test_event_hub_fan_out() {
    std::vector<std::string> seen;
    Family first("a", seen, false);
    Family second("b", seen, true);
    Family third("c", seen, false);
    CoreEventHub hub;
    CHECK(!hub.onKeyEvent(1, true));
    CHECK(hub.Subscribe(first) && hub.Subscribe(second) && hub.Subscribe(third));
    CHECK(!hub.Subscribe(first));

    hub.onOverlayFrame();
    const uint8_t packet[3]{};
    hub.onPluginPacket(2, packet, sizeof(packet));
    CHECK((seen == std::vector<std::string>{"a overlay", "b overlay", "c overlay", "a packet 2 3", "b packet 2 3", "c packet 2 3"}));

    seen.clear();
    int message = 0;
    ol_item_grid_event item{};
    item.cellY = 5;
    CHECK(hub.onKeyEvent(65, false));
    CHECK(hub.onUiMessage(&message));
    CHECK(hub.onItemGridEvent(item));
    CHECK((seen == std::vector<std::string>{"a key 65 up", "b key 65 up", "a message", "b message", "a item 5", "b item 5"}));

    seen.clear();
    hub.Unsubscribe(second);
    CHECK(!hub.onUiMessage(&message));
    CHECK((seen == std::vector<std::string>{"a message", "c message"}));

    struct RouteSink final : GameEventSink {
        RouteSink(std::string tag, std::vector<std::string>& log, bool handles, const char* panel, const char* label)
            : tag_(std::move(tag)), log_(log), handles_(handles), panel_(panel), label_(label) {}

        bool onPanelVisitControllerRoutes(bool clearDirty, ol_panel_controller_route_visitor_fn visitor,
                                          void* visitorUserData) noexcept override {
            log_.push_back(tag_ + " visit " + (clearDirty ? "clear" : "peek") +
                           (visitor != nullptr ? " fn" : " null"));
            if (!handles_) {
                return false;
            }
            if (visitor != nullptr) {
                ol_panel_controller_route route{};
                route.structSize = sizeof(route);
                route.placement  = 1u;
                route.flags      = 1u;
                route.panelName  = panel_;
                route.labelKey   = label_;
                route.dirty      = dirty_ ? 1u : 0u;
                route.applied    = applied_ ? 1u : 0u;
                route.active     = active_ ? 1u : 0u;
                visitor(&route, visitorUserData);
            }
            if (clearDirty) {
                dirty_ = false;
            }
            return true;
        }

        bool onPanelSetControllerRouteActive(bool active) noexcept override {
            log_.push_back(tag_ + " active " + (active ? "1" : "0"));
            if (!handles_) {
                return false;
            }
            active_ = active;
            return true;
        }

        std::string               tag_;
        std::vector<std::string>& log_;
        bool                      handles_ = false;
        const char*               panel_   = nullptr;
        const char*               label_   = nullptr;
        bool                      dirty_   = true;
        bool                      applied_ = true;
        bool                      active_  = false;
    };

    struct RouteCapture {
        struct Entry {
            uint32_t    structSize = 0;
            uint32_t    placement  = 0;
            uint32_t    flags      = 0;
            std::string panelName;
            std::string labelKey;
            uint8_t     dirty   = 0;
            uint8_t     applied = 0;
            uint8_t     active  = 0;
        };
        std::vector<Entry> entries;
    };

    auto routeVisitor = [](const ol_panel_controller_route* route, void* userData) {
        auto* cap = static_cast<RouteCapture*>(userData);
        cap->entries.push_back({
            route->structSize,
            route->placement,
            route->flags,
            route->panelName != nullptr ? route->panelName : "",
            route->labelKey != nullptr ? route->labelKey : "",
            route->dirty,
            route->applied,
            route->active,
        });
    };

    CoreEventHub             routeHub;
    RouteCapture             capture;
    std::vector<std::string> routeLog;
    CHECK(!routeHub.onPanelVisitControllerRoutes(false, routeVisitor, &capture));
    CHECK(!routeHub.onPanelVisitControllerRoutes(true, routeVisitor, &capture));
    CHECK(!routeHub.onPanelVisitControllerRoutes(true, nullptr, nullptr));
    CHECK(!routeHub.onPanelSetControllerRouteActive(false));
    CHECK(!routeHub.onPanelSetControllerRouteActive(true));
    CHECK(capture.entries.empty());

    RouteSink ignored("r0", routeLog, false, "ignored/panel", "@ignored");
    RouteSink primary("r1", routeLog, true, "p1/panel", "@p1:tab");
    RouteSink secondary("r2", routeLog, true, "p2/panel", "@p2:tab");
    CHECK(routeHub.Subscribe(ignored));
    CHECK(!routeHub.onPanelVisitControllerRoutes(false, routeVisitor, &capture));
    CHECK(!routeHub.onPanelVisitControllerRoutes(true, nullptr, nullptr));
    CHECK(!routeHub.onPanelSetControllerRouteActive(true));
    CHECK(capture.entries.empty());
    CHECK((routeLog == std::vector<std::string>{"r0 visit peek fn", "r0 visit clear null", "r0 active 1"}));

    CHECK(routeHub.Subscribe(primary) && routeHub.Subscribe(secondary));
    routeLog.clear();
    capture.entries.clear();
    CHECK(routeHub.onPanelVisitControllerRoutes(false, routeVisitor, &capture));
    CHECK((routeLog == std::vector<std::string>{"r0 visit peek fn", "r1 visit peek fn", "r2 visit peek fn"}));
    CHECK(capture.entries.size() == 2u);
    CHECK(capture.entries[0].structSize == sizeof(ol_panel_controller_route) &&
          capture.entries[0].placement == 1u && capture.entries[0].flags == 1u &&
          capture.entries[0].panelName == "p1/panel" && capture.entries[0].labelKey == "@p1:tab" &&
          capture.entries[0].dirty == 1u && capture.entries[0].applied == 1u && capture.entries[0].active == 0u);
    CHECK(capture.entries[1].panelName == "p2/panel" && capture.entries[1].labelKey == "@p2:tab" &&
          capture.entries[1].dirty == 1u && capture.entries[1].active == 0u);
    CHECK(primary.dirty_ && secondary.dirty_);

    routeLog.clear();
    CHECK(routeHub.onPanelSetControllerRouteActive(true));
    CHECK((routeLog == std::vector<std::string>{"r0 active 1", "r1 active 1", "r2 active 1"}));
    CHECK(primary.active_ && secondary.active_);

    routeLog.clear();
    capture.entries.clear();
    CHECK(routeHub.onPanelVisitControllerRoutes(true, routeVisitor, &capture));
    CHECK((routeLog == std::vector<std::string>{"r0 visit clear fn", "r1 visit clear fn", "r2 visit clear fn"}));
    CHECK(capture.entries.size() == 2u);
    CHECK(capture.entries[0].dirty == 1u && capture.entries[0].active == 1u);
    CHECK(capture.entries[1].dirty == 1u && capture.entries[1].active == 1u);
    CHECK(!primary.dirty_ && !secondary.dirty_);

    primary.dirty_   = true;
    secondary.dirty_ = true;
    routeLog.clear();
    capture.entries.clear();
    CHECK(routeHub.onPanelVisitControllerRoutes(true, nullptr, nullptr));
    CHECK((routeLog == std::vector<std::string>{"r0 visit clear null", "r1 visit clear null", "r2 visit clear null"}));
    CHECK(capture.entries.empty());
    CHECK(!primary.dirty_ && !secondary.dirty_);

    routeLog.clear();
    CHECK(routeHub.onPanelSetControllerRouteActive(false));
    CHECK((routeLog == std::vector<std::string>{"r0 active 0", "r1 active 0", "r2 active 0"}));
    CHECK(!primary.active_ && !secondary.active_);

    routeHub.Unsubscribe(primary);
    routeHub.Unsubscribe(secondary);
    routeLog.clear();
    CHECK(!routeHub.onPanelVisitControllerRoutes(false, routeVisitor, &capture));
    CHECK(!routeHub.onPanelSetControllerRouteActive(true));
    CHECK((routeLog == std::vector<std::string>{"r0 visit peek fn", "r0 active 1"}));
}

struct FakeNativeUiMessage {
    static constexpr size_t kNameSize = 0x80;
    char        target[kNameSize]{};
    char        command[kNameSize]{};
    const char* text    = nullptr;
    uint8_t     hasText = 0;
};

void copy_ui_name(char* dst, const char* src) {
    std::memset(dst, 0, FakeNativeUiMessage::kNameSize);
    const size_t len = std::strlen(src);
    std::memcpy(dst, src, len < FakeNativeUiMessage::kNameSize ? len : FakeNativeUiMessage::kNameSize - 1u);
}

class UiMessageSymbolHost final : public openloader::internal::HostServices {
public:
    openloader::internal::AttachSnapshot snapshot;
    bool bindTarget   = true;
    bool bindCommand  = true;
    bool bindText     = true;
    bool bindHasText  = true;
    bool     bindNameSize  = true;
    uint64_t nameSizeValue = FakeNativeUiMessage::kNameSize;

    const openloader::internal::AttachSnapshot& attach() const noexcept override { return snapshot; }
    bool hasLogSink() const noexcept override { return false; }
    bool hasPostToGameThread() const noexcept override { return false; }
    bool hasVfsRead() const noexcept override { return false; }
    bool hasGameSymbols() const noexcept override { return true; }
    void log(ol_log_level_t, const char*, const char*) noexcept override {}
    int32_t postToGameThread(ol_task_fn, void*) noexcept override { return OL_ERR_UNAVAILABLE; }
    int32_t vfsRead(const char*, void*, size_t, size_t*) noexcept override { return OL_ERR_UNAVAILABLE; }

    int32_t resolveGameSymbol(const char* name, ol_symbol_kind_t kind, uint64_t* outValue) noexcept override {
        if (kind == OL_SYM_FIELD) {
            if (bindTarget && std::strcmp(name, "game.field.ui_message.target") == 0) {
                *outValue = offsetof(FakeNativeUiMessage, target);
                return OL_SYM_OK;
            }
            if (bindCommand && std::strcmp(name, "game.field.ui_message.command") == 0) {
                *outValue = offsetof(FakeNativeUiMessage, command);
                return OL_SYM_OK;
            }
            if (bindText && std::strcmp(name, "game.field.ui_message.text") == 0) {
                *outValue = offsetof(FakeNativeUiMessage, text);
                return OL_SYM_OK;
            }
            if (bindHasText && std::strcmp(name, "game.field.ui_message.has_text") == 0) {
                *outValue = offsetof(FakeNativeUiMessage, hasText);
                return OL_SYM_OK;
            }
        } else if (kind == OL_SYM_CONST && bindNameSize && std::strcmp(name, "game.const.ui_message_name_size") == 0) {
            *outValue = nameSizeValue;
            return OL_SYM_OK;
        }
        return OL_SYM_NOT_FOUND;
    }
};

struct GuardedPagePair {
    void*  region   = nullptr;
    size_t pageSize = 0;

    GuardedPagePair() {
#if defined(_WIN32)
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        pageSize = static_cast<size_t>(info.dwPageSize);
        region   = VirtualAlloc(nullptr, pageSize * 2u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (region != nullptr) {
            DWORD oldProtect = 0;
            if (VirtualProtect(static_cast<char*>(region) + pageSize, pageSize, PAGE_NOACCESS, &oldProtect) == 0) {
                VirtualFree(region, 0, MEM_RELEASE);
                region = nullptr;
            }
        }
#elif defined(__linux__)
        const long sz = sysconf(_SC_PAGESIZE);
        if (sz > 0) {
            pageSize  = static_cast<size_t>(sz);
            void* mem = mmap(nullptr, pageSize * 2u, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (mem != MAP_FAILED) {
                if (mprotect(static_cast<char*>(mem) + pageSize, pageSize, PROT_NONE) != 0) {
                    munmap(mem, pageSize * 2u);
                } else {
                    region = mem;
                }
            }
        }
#endif
    }

    GuardedPagePair(const GuardedPagePair&)            = delete;
    GuardedPagePair& operator=(const GuardedPagePair&) = delete;

    ~GuardedPagePair() {
        if (region != nullptr) {
#if defined(_WIN32)
            VirtualFree(region, 0, MEM_RELEASE);
#elif defined(__linux__)
            munmap(region, pageSize * 2u);
#endif
        }
    }

    char* Base() const noexcept { return static_cast<char*>(region); }
};

void test_native_ui_message_fields() {
    using openloader::core::BindNativeUiMessageFields;
    using openloader::core::kNativeUiMaxMessageNameSize;
    using openloader::core::kNativeUiMaxMessageTextLength;
    using openloader::core::NativeUiMessageFieldOffsets;
    using openloader::core::ReadNativeUiMessageFields;

    UiMessageSymbolHost host;
    const GameSymbols   symbols(host);
    const auto          fields = BindNativeUiMessageFields(symbols);
    CHECK(fields.bound);
    CHECK(fields.hasTextBound);
    CHECK(fields.targetOffset == offsetof(FakeNativeUiMessage, target));
    CHECK(fields.commandOffset == offsetof(FakeNativeUiMessage, command));
    CHECK(fields.textOffset == offsetof(FakeNativeUiMessage, text));
    CHECK(fields.hasTextOffset == offsetof(FakeNativeUiMessage, hasText));
    CHECK(fields.nameSize == FakeNativeUiMessage::kNameSize);

    UiMessageSymbolHost noHasTextHost;
    noHasTextHost.bindHasText = false;
    const GameSymbols noHasTextSymbols(noHasTextHost);
    const auto        fieldsNoHasText = BindNativeUiMessageFields(noHasTextSymbols);
    CHECK(fieldsNoHasText.bound);
    CHECK(!fieldsNoHasText.hasTextBound);

    UiMessageSymbolHost noTextHost;
    noTextHost.bindText = false;
    const GameSymbols noTextSymbols(noTextHost);
    const auto        fieldsNoText = BindNativeUiMessageFields(noTextSymbols);
    CHECK(fieldsNoText.bound);
    CHECK(!fieldsNoText.hasTextBound);

    UiMessageSymbolHost incompleteHost;
    incompleteHost.bindNameSize = false;
    const GameSymbols incompleteSymbols(incompleteHost);
    const auto        unboundFields = BindNativeUiMessageFields(incompleteSymbols);
    CHECK(!unboundFields.bound);
    CHECK(!unboundFields.hasTextBound);

    UiMessageSymbolHost zeroNameSizeHost;
    zeroNameSizeHost.nameSizeValue = 0u;
    const GameSymbols zeroNameSizeSymbols(zeroNameSizeHost);
    const auto        zeroNameSizeFields = BindNativeUiMessageFields(zeroNameSizeSymbols);
    CHECK(!zeroNameSizeFields.bound);
    CHECK(!zeroNameSizeFields.hasTextBound);

    UiMessageSymbolHost hugeNameSizeHost;
    hugeNameSizeHost.nameSizeValue = kNativeUiMaxMessageNameSize + 1u;
    const GameSymbols hugeNameSizeSymbols(hugeNameSizeHost);
    const auto        hugeNameSizeFields = BindNativeUiMessageFields(hugeNameSizeSymbols);
    CHECK(!hugeNameSizeFields.bound);
    CHECK(!hugeNameSizeFields.hasTextBound);

    const auto* bogusText = reinterpret_cast<const char*>(uintptr_t{0x189a});

    FakeNativeUiMessage msg{};
    copy_ui_name(msg.target, "SomeOtherPanel");
    copy_ui_name(msg.command, "Tick");
    msg.hasText = 1u;
    msg.text    = bogusText;

    std::string                outTarget;
    std::string                outCommand;
    std::optional<std::string> outText         = "stale";
    bool                       sawExpectedArgs = false;
    CHECK(!ReadNativeUiMessageFields(unboundFields, &msg, outTarget, outCommand, outText));
    CHECK(!ReadNativeUiMessageFields(fields, nullptr, outTarget, outCommand, outText));

    CHECK(ReadNativeUiMessageFields(fields, &msg, outTarget, outCommand, outText,
                                    [&](std::string_view t, std::string_view c) noexcept {
                                        sawExpectedArgs = (t == "SomeOtherPanel" && c == "Tick");
                                        return false;
                                    }));
    CHECK(outTarget == "SomeOtherPanel");
    CHECK(outCommand == "Tick");
    CHECK(sawExpectedArgs);
    CHECK(!outText.has_value());

    CHECK(ReadNativeUiMessageFields(fieldsNoText, &msg, outTarget, outCommand, outText,
                                    [](std::string_view, std::string_view) noexcept { return true; }));
    CHECK(outTarget == "SomeOtherPanel");
    CHECK(outCommand == "Tick");
    CHECK(!outText.has_value());

    outTarget = "keep-target";
    outCommand = "keep-command";
    outText = "keep-text";
    CHECK(!ReadNativeUiMessageFields(fields, &msg, outTarget, outCommand, outText,
                                     [](std::string_view, std::string_view) -> bool { throw 1; }));
    CHECK(outTarget == "keep-target");
    CHECK(outCommand == "keep-command");
    CHECK(outText.has_value() && *outText == "keep-text");

    GuardedPagePair guard;
#if defined(_WIN32) || defined(__linux__)
    CHECK(guard.region != nullptr);
    CHECK(guard.pageSize >= kNativeUiMaxMessageTextLength);
    if (guard.region != nullptr && guard.pageSize >= kNativeUiMaxMessageTextLength) {
        std::memset(guard.Base(), 'Z', FakeNativeUiMessage::kNameSize);
        NativeUiMessageFieldOffsets unterminatedTargetFields{};
        unterminatedTargetFields.targetOffset  = 0u;
        unterminatedTargetFields.commandOffset = guard.pageSize;
        unterminatedTargetFields.nameSize      = FakeNativeUiMessage::kNameSize;
        unterminatedTargetFields.bound         = true;
        outTarget  = "preserve-target";
        outCommand = "preserve-command";
        outText    = "preserve-text";
        CHECK(!ReadNativeUiMessageFields(unterminatedTargetFields, guard.Base(), outTarget, outCommand, outText,
                                         [](std::string_view, std::string_view) noexcept { return true; }));
        CHECK(outTarget == "preserve-target");
        CHECK(outCommand == "preserve-command");
        CHECK(outText.has_value() && *outText == "preserve-text");

        std::memset(guard.Base(), 0, FakeNativeUiMessage::kNameSize * 2u);
        copy_ui_name(guard.Base(), "FrontEndNavigation");
        copy_ui_name(guard.Base() + FakeNativeUiMessage::kNameSize, "ToLobby");
        NativeUiMessageFieldOffsets guardedFields{};
        guardedFields.targetOffset  = 0u;
        guardedFields.commandOffset = FakeNativeUiMessage::kNameSize;
        guardedFields.hasTextOffset = guard.pageSize;
        guardedFields.textOffset    = guard.pageSize + sizeof(uintptr_t);
        guardedFields.nameSize      = FakeNativeUiMessage::kNameSize;
        guardedFields.hasTextBound  = true;
        guardedFields.bound         = true;
        outText                     = "stale";
        CHECK(ReadNativeUiMessageFields(guardedFields, guard.Base(), outTarget, outCommand, outText,
                                        [](std::string_view, std::string_view) noexcept { return false; }));
        CHECK(outTarget == "FrontEndNavigation");
        CHECK(outCommand == "ToLobby");
        CHECK(!outText.has_value());

        char* guardedText = guard.Base() + guard.pageSize - kNativeUiMaxMessageTextLength;
        std::memset(guardedText, 'A', kNativeUiMaxMessageTextLength);
        FakeNativeUiMessage guardedMsg{};
        copy_ui_name(guardedMsg.target, "PanelManager");
        copy_ui_name(guardedMsg.command, "OpenPanel");
        guardedMsg.hasText = 1u;
        guardedMsg.text    = guardedText;
        CHECK(ReadNativeUiMessageFields(fields, &guardedMsg, outTarget, outCommand, outText,
                                        [](std::string_view, std::string_view) noexcept { return true; }));
        CHECK(outTarget == "PanelManager");
        CHECK(outCommand == "OpenPanel");
        CHECK(outText.has_value());
        CHECK(outText->size() == kNativeUiMaxMessageTextLength);
        CHECK(*outText == std::string(kNativeUiMaxMessageTextLength, 'A'));
    }
#endif

    const std::string   longBuf(kNativeUiMaxMessageTextLength + 176u, 'B');
    FakeNativeUiMessage longMsg{};
    copy_ui_name(longMsg.target, "OpenLoaderSettings");
    copy_ui_name(longMsg.command, "Tab");
    longMsg.hasText = 1u;
    longMsg.text    = longBuf.c_str();
    CHECK(ReadNativeUiMessageFields(fields, &longMsg, outTarget, outCommand, outText,
                                    [](std::string_view, std::string_view) noexcept { return true; }));
    CHECK(outText.has_value());
    CHECK(outText->size() == kNativeUiMaxMessageTextLength);
    CHECK(*outText == std::string(kNativeUiMaxMessageTextLength, 'B'));

    outText.reset();
    CHECK(ReadNativeUiMessageFields(fields, &longMsg, outTarget, outCommand, outText));
    CHECK(outText.has_value());
    CHECK(outText->size() == kNativeUiMaxMessageTextLength);

    FakeNativeUiMessage normalMsg{};
    copy_ui_name(normalMsg.target, "PanelManager");
    copy_ui_name(normalMsg.command, "OpenPanel");
    normalMsg.hasText = 1u;
    normalMsg.text    = "fx.input/main";
    CHECK(ReadNativeUiMessageFields(fields, &normalMsg, outTarget, outCommand, outText,
                                    [](std::string_view, std::string_view) noexcept { return true; }));
    CHECK(outText.has_value() && *outText == "fx.input/main");

    FakeNativeUiMessage bogusMsg{};
    copy_ui_name(bogusMsg.target, "PanelManager");
    copy_ui_name(bogusMsg.command, "OpenPanel");
    bogusMsg.hasText = 1u;
    bogusMsg.text    = bogusText;
    outText          = "stale";
    CHECK(ReadNativeUiMessageFields(fieldsNoHasText, &bogusMsg, outTarget, outCommand, outText,
                                    [](std::string_view, std::string_view) noexcept { return true; }));
    CHECK(!outText.has_value());

    bogusMsg.hasText = 0u;
    outText          = "stale";
    CHECK(ReadNativeUiMessageFields(fields, &bogusMsg, outTarget, outCommand, outText,
                                    [](std::string_view, std::string_view) noexcept { return true; }));
    CHECK(!outText.has_value());

    bogusMsg.hasText = 2u;
    outText          = "stale";
    CHECK(ReadNativeUiMessageFields(fields, &bogusMsg, outTarget, outCommand, outText,
                                    [](std::string_view, std::string_view) noexcept { return true; }));
    CHECK(!outText.has_value());

    bogusMsg.hasText = 1u;
    bogusMsg.text    = nullptr;
    outText          = "stale";
    CHECK(ReadNativeUiMessageFields(fields, &bogusMsg, outTarget, outCommand, outText,
                                    [](std::string_view, std::string_view) noexcept { return true; }));
    CHECK(!outText.has_value());

    FakeNativeUiMessage badTarget = bogusMsg;
    badTarget.text                = bogusText;
    std::memset(badTarget.target, 'x', sizeof(badTarget.target));
    CHECK(!ReadNativeUiMessageFields(fields, &badTarget, outTarget, outCommand, outText));

    FakeNativeUiMessage badCommand = bogusMsg;
    badCommand.text                = bogusText;
    std::memset(badCommand.command, 'y', sizeof(badCommand.command));
    CHECK(!ReadNativeUiMessageFields(fields, &badCommand, outTarget, outCommand, outText));
}

struct Case {
    const char* name;
    void (*run)();
};

const Case kCases[] = {
    {"game_symbols", test_game_symbols},
    {"event_hub_fan_out", test_event_hub_fan_out},
    {"native_ui_message_fields", test_native_ui_message_fields},
};

} // namespace

int main(int argc, char** argv) {
    for (const Case& test : kCases) {
        if (argc < 2 || std::strcmp(argv[1], test.name) == 0) {
            test.run();
            if (argc >= 2) {
                return g_failures == 0 ? 0 : 1;
            }
        }
    }
    return argc < 2 && g_failures == 0 ? 0 : 2;
}
