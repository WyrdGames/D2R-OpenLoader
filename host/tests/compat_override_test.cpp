// PRIVATE. Wine check of the stage, archive-mode and UpdateWidget overrides of the private compat DLL.

#include "olp/compat_api.h"

#include "openloader/compat/d2rcore_compose.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr uint16_t kStageOrdinals[OLP_COMPAT_STAGE_OVERRIDES] = {100, 106, 144, 145, 146, 147, 148, 149, 150, 151, 152,
                                                                 153, 154, 155, 156, 157, 158, 162, 163, 164, 204};
constexpr int64_t kArgs[] = {11, 22, 33, 44};
constexpr double kFloat = 5.0;

int g_failures = 0;
std::vector<std::string> g_labels;
std::vector<std::string> g_info;
int g_lastStage = -1;
void* g_firstArg = nullptr;
alignas(8) uint8_t g_renderContext[0x20] = {};
uint8_t g_rotwByteDuringStage19 = 0xff;
uint32_t g_uiThread = 0;
int g_uiFrames = 0;
std::vector<void*> g_updated;
std::vector<void*> g_events;
char g_uiFrameMarker = 0;
void* g_panelManager = nullptr;
void* g_focusManager = nullptr;

void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

template <int I>
int64_t original(void* a, double f, int64_t c, int64_t d, int64_t e) {
    g_lastStage = I;
    g_firstArg = a;
    if constexpr (I == 19) g_rotwByteDuringStage19 = g_renderContext[0x10];
    return (c + d + e) * 1000 + static_cast<int64_t>(f) * 100 + I;
}

using StageFn = int64_t (*)(void*, double, int64_t, int64_t, int64_t);

template <int... I>
constexpr auto originals(std::integer_sequence<int, I...>) {
    return std::array<StageFn, sizeof...(I)>{&original<I>...};
}

void stageLog(const char* label) { g_labels.emplace_back(label ? label : ""); }
void logInfo(const char* m) { g_info.emplace_back(m ? m : ""); }
void setUiThread(uint32_t tid) { g_uiThread = tid; }
void uiFrame() {
    ++g_uiFrames;
    g_events.push_back(&g_uiFrameMarker);
}
void* focusManagerGet() { return g_focusManager; }
bool faultInGameplay() { return false; }
[[noreturn]] void faultEndProcess(const char*) { ExitProcess(1); }

struct FakeWidget {
    void** vtable;
    uint8_t pad[0x48];
    uint8_t active;    // +0x50
    uint8_t visible;   // +0x51
    uint8_t pad2[6];
    void** children;   // +0x58
    uint64_t count;    // +0x60
};
static_assert(offsetof(FakeWidget, active) == 0x50 && offsetof(FakeWidget, children) == 0x58 &&
              offsetof(FakeWidget, count) == 0x60);

void* g_factoryCtx = nullptr;
uintptr_t* platformFactory(void* ctx, uintptr_t* out) {
    g_factoryCtx = ctx;
    *out = 1;
    return out;
}

void* g_keyDownMessage = nullptr;
uint32_t keyDown(void* message) {
    g_keyDownMessage = message;
    return 0x159;
}
void* g_keyUpMessage = nullptr;
intptr_t keyUp(void* message) {
    g_keyUpMessage = message;
    return 0x196;
}
std::vector<std::pair<uint32_t, uint32_t>> g_keyEvents;
bool keyEvent(uint32_t vk, uint32_t down) {
    g_keyEvents.emplace_back(vk, down);
    return vk == 0x42;
}
intptr_t parseLaunchParams(uint32_t argc, void*, void*) { return 0x1000 + argc; }
void* getRenderContext() { return g_renderContext; }
bool rotwLegacyKeybindEnabled() { return true; }
void unusedForward() {}

void widgetUpdate(void* self) {
    g_updated.push_back(self);
    g_events.push_back(self);
}
void* kVtable[3] = {nullptr, nullptr, reinterpret_cast<void*>(&widgetUpdate)};

FakeWidget* g_mutRoot = nullptr;
std::vector<void*> g_mutStorage;
FakeWidget* g_mutRemoved = nullptr;
FakeWidget* g_mutAdded = nullptr;
void mutatingWidgetUpdate(void* self) {
    g_updated.push_back(self);
    if (g_mutRoot) {
        // Reallocate child array, drop g_mutRemoved, rotate remaining, and append g_mutAdded.
        std::vector<void*> next;
        for (uint64_t i = 0; i < g_mutRoot->count; ++i) {
            if (g_mutRoot->children[i] != g_mutRemoved) next.push_back(g_mutRoot->children[i]);
        }
        if (g_mutAdded) next.push_back(g_mutAdded);
        g_mutStorage = std::move(next);
        g_mutRoot->children = g_mutStorage.data();
        g_mutRoot->count = g_mutStorage.size();
    }
}
void* kMutVtable[3] = {nullptr, nullptr, reinterpret_cast<void*>(&mutatingWidgetUpdate)};

void throwingWidgetUpdate(void*) { throw 42; }
void* kThrowVtable[3] = {nullptr, nullptr, reinterpret_cast<void*>(&throwingWidgetUpdate)};

HMODULE loadAndBindCompat(uintptr_t base, const IMAGE_NT_HEADERS64* nt,
                          const std::array<StageFn, OLP_COMPAT_STAGE_OVERRIDES>& origs, bool bindFocusManagerGet,
                          olp_compat_report& report, int32_t& rcOut, char* err, size_t errCap) {
    std::string table = "schema = \"olp-bindings/1\"\n\n[image]\nkey = \"override-test\"\ntime_date_stamp = 0x1\n";
    char line[256];
    std::snprintf(line, sizeof line, "size_of_image = 0x%x\nimage_base = 0x%llx\n", nt->OptionalHeader.SizeOfImage,
                  static_cast<unsigned long long>(base));
    table += line;
    std::set<std::string> bound;
    auto binding = [&](const char* name, const char* kind, const char* key, uint64_t v, const char* groups) {
        bound.insert(name);
        std::snprintf(line, sizeof line,
                      "\n[[binding]]\nname = \"%s\"\nkind = \"%s\"\n%s = 0x%llx\ngroups = [%s]\nevidence = \"test\"\n", name,
                      kind, key, static_cast<unsigned long long>(v), groups);
        table += line;
    };
    for (size_t i = 0; i < OLP_COMPAT_STAGE_OVERRIDES; ++i) {
        char name[32];
        std::snprintf(name, sizeof name, "host.stage.%u", kStageOrdinals[i]);
        binding(name, "fn", "rva", reinterpret_cast<uintptr_t>(origs[i]) - base, "");
    }
    binding("game.fn.platform_factory", "fn", "rva", reinterpret_cast<uintptr_t>(&platformFactory) - base, "\"noname\"");
    binding("game.fn.key_down", "fn", "rva", reinterpret_cast<uintptr_t>(&keyDown) - base, "\"noname\"");
    binding("game.fn.key_up", "fn", "rva", reinterpret_cast<uintptr_t>(&keyUp) - base, "\"noname\"");
    binding("game.fn.parse_launch_params", "fn", "rva", reinterpret_cast<uintptr_t>(&parseLaunchParams) - base,
            "\"noname\"");
    binding("game.fn.get_render_context", "fn", "rva", reinterpret_cast<uintptr_t>(&getRenderContext) - base,
            "\"noname\"");
    binding("game.field.render_context.rotw_legacy_graphics", "field", "value", 0x10, "\"noname\"");
    for (const char* name : {"game.fn.begin_thread", "game.fn.text_locale", "game.fn.audio_locale",
                             "game.fn.memory_budget", "game.fn.table_bin_build", "game.fn.native_game_task",
                             "game.fn.panel_186", "game.fn.panel_187", "game.fn.panel_188",
                             "game.fn.panel_189", "game.fn.panel_190", "game.fn.panel_1068"})
        binding(name, "fn", "rva", reinterpret_cast<uintptr_t>(&unusedForward) - base, "\"noname\"");
    binding("game.field.archive_request.build_info_path", "field", "value", 0x80, "\"noname\"");
    binding("game.field.archive_request.data_path", "field", "value", 0x58, "\"noname\"");
    binding("game.field.archive_request.app_id_backed", "field", "value", 0xd0, "\"noname\"");
    binding("game.field.archive_request.static_config", "field", "value", 0xd1, "\"noname\"");
    binding("host.launch.archive_mode", "field", "value", 0xf8, "");
    binding("host.launch.archive_mode_tact", "const", "value", 2, "");
    binding("host.widget.update_vslot", "const", "value", 0x10, "");
    binding("game.var.panel_manager", "var", "rva", reinterpret_cast<uintptr_t>(&g_panelManager) - base, "\"ui\"");
    binding("game.field.widget.active", "field", "value", 0x50, "\"ui\"");
    binding("game.field.widget.children", "field", "value", 0x58, "\"ui\"");
    binding("game.field.widget.children_count", "field", "value", 0x60, "\"ui\"");
    if (bindFocusManagerGet) {
        binding("game.fn.focus_manager_get", "fn", "rva", reinterpret_cast<uintptr_t>(&focusManagerGet) - base,
                "\"noname\"");
    }

    // Every other binding a compat group requires gets an inert stand-in, so the registry accepts the table.
    size_t groupCount = 0;
    const ol_cr_group_desc_t* groups = ol_cr_groups(&groupCount);
    for (size_t g = 0; g < groupCount; ++g) {
        for (const ol_cr_required_binding_t* r = groups[g].required; r && r->name; ++r) {
            if (std::strncmp(r->name, "core.", 5) == 0 || bound.count(r->name)) continue;
            const uintptr_t fnRva = reinterpret_cast<uintptr_t>(&unusedForward) - base;
            const uintptr_t varRva = reinterpret_cast<uintptr_t>(&g_panelManager) - base;
            switch (r->kind) {
            case OL_CR_BIND_FN: binding(r->name, "fn", "rva", fnRva, "\"noname\""); break;
            case OL_CR_BIND_VAR: binding(r->name, "var", "rva", varRva, "\"noname\""); break;
            case OL_CR_BIND_FIELD: binding(r->name, "field", "value", 1, "\"noname\""); break;
            case OL_CR_BIND_CONST: binding(r->name, "const", "value", 1, "\"noname\""); break;
            }
        }
    }

    wchar_t tmp[MAX_PATH], path[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    GetTempFileNameW(tmp, L"olp", 0, path);
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"wb") != 0 || !f) return nullptr;
    std::fwrite(table.data(), 1, table.size(), f);
    std::fclose(f);
    char pathUtf8[MAX_PATH * 3];
    WideCharToMultiByte(CP_UTF8, 0, path, -1, pathUtf8, sizeof pathUtf8, nullptr, nullptr);

    const HMODULE compat = LoadLibraryW(L"OpenLoaderCompatCore.dll");
    const auto setBindings =
        compat ? reinterpret_cast<olp_set_bindings_fn>(GetProcAddress(compat, "olp_set_bindings")) : nullptr;
    if (!setBindings) {
        DeleteFileW(path);
        if (compat) FreeLibrary(compat);
        return nullptr;
    }
    const olp_binding extras[] = {
        {"core.fn.log_init_stage", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&stageLog)},
        {"core.log.info", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&logInfo)},
        {"core.thread.set_ui_thread", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&setUiThread)},
        {"core.lifecycle.ui_frame", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&uiFrame)},
        {"core.fault.in_gameplay", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&faultInGameplay)},
        {"core.fault.end_process", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&faultEndProcess)},
        {"core.input.key_event", OLP_BIND_FN, 0, reinterpret_cast<intptr_t>(&keyEvent)},
        {"core.settings.player_always_enable_rotw_legacy_graphics_keybind", OLP_BIND_FN, 0,
         reinterpret_cast<intptr_t>(&rotwLegacyKeybindEnabled)},
    };
    olp_bind_request req{sizeof req, 0, pathUtf8, base, extras, sizeof extras / sizeof extras[0]};
    report = {};
    report.structSize = sizeof report;
    rcOut = setBindings(&req, &report, err, errCap);
    DeleteFileW(path);
    return compat;
}

}  // namespace

int main() {
    const HMODULE exe = GetModuleHandleW(nullptr);
    const auto base = reinterpret_cast<uintptr_t>(exe);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(
        base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const auto origs = originals(std::make_integer_sequence<int, OLP_COMPAT_STAGE_OVERRIDES>{});

    olp_compat_report report{};
    int32_t rc = OLP_COMPAT_ERR_INVALID_ARG;
    char err[640] = {};
    const HMODULE compat = loadAndBindCompat(base, nt, origs, false, report, rc, err, sizeof err);
    if (!compat) return 3;
    if (rc != OLP_COMPAT_OK) std::printf("olp_set_bindings: %d %s\n", rc, err);
    check(rc == OLP_COMPAT_OK, "olp_set_bindings accepts the override table");
    check(report.stageOverrides == OLP_COMPAT_STAGE_OVERRIDES && report.widgetOverrides == 1 && report.keyOverrides == 2,
          "all overrides installed");
    if (rc != OLP_COMPAT_OK) return 1;

    bool forwarded = true;
    for (int i = 0; i < static_cast<int>(OLP_COMPAT_STAGE_OVERRIDES); ++i) {
        const auto stage = reinterpret_cast<StageFn>(GetProcAddress(compat, MAKEINTRESOURCEA(kStageOrdinals[i])));
        if (!stage) {
            forwarded = false;
            continue;
        }
        uint8_t params[0x100] = {};
        params[0xf8] = 1;
        const int64_t r = stage(params, kFloat, kArgs[1], kArgs[2], kArgs[3]);
        const int64_t want = (kArgs[1] + kArgs[2] + kArgs[3]) * 1000 + static_cast<int64_t>(kFloat) * 100 + i;
        forwarded = forwarded && r == want && g_lastStage == i && g_firstArg == params && params[0xf8] == 1;
    }
    check(forwarded, "each stage export reaches its original with registers, stack argument and result intact");
    check(g_rotwByteDuringStage19 == 0 && g_renderContext[0x10] == 1,
          "RenderContext (ordinal 164) applies ROTW legacy graphics keybind after host.stage.164 returns");
    check(g_labels.size() == OLP_COMPAT_STAGE_OVERRIDES && g_labels[3] == "MountArchives" && g_labels[2] == "ConsoleAndPlugins",
          "each stage is reported once with its label");
    check(g_info.empty(), "a non-zero archive mode is left alone");

    const auto mount = reinterpret_cast<StageFn>(GetProcAddress(compat, MAKEINTRESOURCEA(145)));
    alignas(8) uint8_t launch[0x100] = {};
    mount(launch, kFloat, 0, 0, 0);
    int32_t mode = 0;
    std::memcpy(&mode, launch + 0xf8, sizeof mode);
    check(mode == 2 && g_info.size() == 1, "MountArchives sets archive mode 0 to 2 before the original runs");

    FakeWidget shown{kVtable}, hidden{kVtable}, root{};
    shown.active = 1;
    void* children[3] = {&shown, &hidden, nullptr};
    root.active = 1;
    root.visible = 1;
    root.children = children;
    root.count = 3;
    g_panelManager = &root;
    const auto updateWidget = reinterpret_cast<void (*)(void*)>(GetProcAddress(compat, MAKEINTRESOURCEA(1002)));
    g_events.clear();
    updateWidget(&root);
    check(g_updated.size() == 1 && g_updated[0] == &shown, "UpdateWidget updates only active children (root shown)");
    check(g_uiFrames == 1 && g_uiThread == GetCurrentThreadId(), "UpdateWidget on the panel manager drives one UI frame");
    check(g_events == std::vector<void*>{&shown, &g_uiFrameMarker},
          "without focus_manager_get bound, uiFrame runs once after the child loop");
    updateWidget(&shown);
    updateWidget(nullptr);
    check(g_uiFrames == 1 && g_updated.size() == 1, "UpdateWidget on other widgets does not drive the UI frame");

    // Snapshot + liveness walk: child mutation (reallocation + removal + append) never UAFs or updates removed children.
    g_updated.clear();
    FakeWidget mutChild{kMutVtable}, removedChild{kVtable}, survivingChild{kVtable}, addedChild{kVtable}, mutRoot{};
    mutChild.active = 1;
    removedChild.active = 1;
    survivingChild.active = 1;
    addedChild.active = 1;
    g_mutStorage = {&mutChild, &removedChild, &survivingChild};
    mutRoot.active = 1;
    mutRoot.visible = 1;
    mutRoot.children = g_mutStorage.data();
    mutRoot.count = g_mutStorage.size();
    g_mutRoot = &mutRoot;
    g_mutRemoved = &removedChild;
    g_mutAdded = &addedChild;
    updateWidget(&mutRoot);
    g_mutRoot = nullptr;
    check(g_updated.size() == 2 && g_updated[0] == &mutChild && g_updated[1] == &survivingChild,
          "UpdateWidget snapshots children and skips children removed during reallocation");

    // Exception barrier: throwing child update never unwinds out of UpdateWidget.
    FakeWidget throwChild{kThrowVtable}, throwRoot{};
    throwChild.active = 1;
    void* throwChildren[1] = {&throwChild};
    throwRoot.active = 1;
    throwRoot.children = throwChildren;
    throwRoot.count = 1;
    updateWidget(&throwRoot);
    check(true, "UpdateWidget catches C++ exceptions without unwinding into game frames");

    using FactoryFn = uintptr_t* (*)(void*, uintptr_t*);
    const auto factory = reinterpret_cast<FactoryFn>(GetProcAddress(compat, MAKEINTRESOURCEA(125)));
    int factoryCtx = 0;
    uintptr_t platform = 0;
    check(factory && factory(&factoryCtx, &platform) == &platform && platform == 1 && g_factoryCtx == &factoryCtx,
          "ordinal 125 forwards (ctx, out) to game.fn.platform_factory and returns out");

    using KeyDownFn = uint32_t (*)(void*);
    using KeyUpFn = intptr_t (*)(void*);
    const auto onKeyDown = reinterpret_cast<KeyDownFn>(GetProcAddress(compat, MAKEINTRESOURCEA(159)));
    const auto onKeyUp = reinterpret_cast<KeyUpFn>(GetProcAddress(compat, MAKEINTRESOURCEA(196)));
    alignas(8) uint8_t message[0x20] = {};
    const uint16_t keyA = 0x41, keyB = 0x42;
    std::memcpy(message + 0x10, &keyA, sizeof keyA);
    check(onKeyDown && onKeyDown(message) == 0x159 && g_keyDownMessage == message,
          "ordinal 159 forwards an unconsumed message to game.fn.key_down and returns its result");
    check(onKeyUp && onKeyUp(message) == 0x196 && g_keyUpMessage == message,
          "ordinal 196 forwards an unconsumed message to game.fn.key_up and returns its result");
    check(g_keyEvents.size() == 2 && g_keyEvents[0] == std::make_pair(0x41u, 1u) && g_keyEvents[1] == std::make_pair(0x41u, 0u),
          "the core sees the virtual key at message+0x10, down for 159 and up for 196");
    g_keyDownMessage = g_keyUpMessage = nullptr;
    std::memcpy(message + 0x10, &keyB, sizeof keyB);
    check(onKeyDown(message) == 1 && onKeyUp(message) == 1 && !g_keyDownMessage && !g_keyUpMessage,
          "a consumed key returns handled and never reaches the game");
    using ParseFn = intptr_t (*)(uint32_t, void*, void*);
    const auto parse = reinterpret_cast<ParseFn>(GetProcAddress(compat, MAKEINTRESOURCEA(111)));
    check(parse && parse(3, nullptr, nullptr) == 0x1003, "ordinal 111 forwards to game.fn.parse_launch_params");

    FreeLibrary(compat);
    check(GetModuleHandleW(L"OpenLoaderCompatCore.dll") == nullptr, "compat DLL unloads cleanly before focus_manager_get check");

    err[0] = '\0';
    const HMODULE compatFocus = loadAndBindCompat(base, nt, origs, true, report, rc, err, sizeof err);
    if (!compatFocus) return 3;
    if (rc != OLP_COMPAT_OK) std::printf("olp_set_bindings (focus_manager_get): %d %s\n", rc, err);
    check(rc == OLP_COMPAT_OK && report.widgetOverrides == 1,
          "olp_set_bindings accepts game.fn.focus_manager_get alongside UpdateWidget override");
    if (rc == OLP_COMPAT_OK) {
        const auto updateWithFocus =
            reinterpret_cast<void (*)(void*)>(GetProcAddress(compatFocus, MAKEINTRESOURCEA(1002)));
        FakeWidget mainMenuPanel{kVtable}, focusMgr{kVtable}, afterFocus{kVtable}, unrelated{kVtable}, focusRoot{};
        mainMenuPanel.active = 1;
        focusMgr.active = 1;
        afterFocus.active = 1;
        unrelated.active = 1;
        void* focusChildren[3] = {&mainMenuPanel, &focusMgr, &afterFocus};
        focusRoot.active = 1;
        focusRoot.visible = 1;
        focusRoot.children = focusChildren;
        focusRoot.count = 3;
        g_panelManager = &focusRoot;
        g_focusManager = &focusMgr;

        g_uiFrames = 0;
        g_events.clear();
        updateWithFocus(&focusRoot);
        check(g_uiFrames == 1 &&
                  g_events == std::vector<void*>{&mainMenuPanel, &g_uiFrameMarker, &focusMgr, &afterFocus},
              "uiFrame runs once after earlier children and immediately before FocusManager::Update");

        void* noFocusChildren[2] = {&mainMenuPanel, &afterFocus};
        focusRoot.children = noFocusChildren;
        focusRoot.count = 2;
        g_focusManager = &unrelated;
        g_uiFrames = 0;
        g_events.clear();
        updateWithFocus(&focusRoot);
        check(g_uiFrames == 1 && g_events == std::vector<void*>{&mainMenuPanel, &afterFocus, &g_uiFrameMarker},
              "when FocusManager is absent from RootUI children, uiFrame falls back to once post-loop");

        g_focusManager = nullptr;
        g_uiFrames = 0;
        g_events.clear();
        updateWithFocus(&focusRoot);
        check(g_uiFrames == 1 && g_events == std::vector<void*>{&mainMenuPanel, &afterFocus, &g_uiFrameMarker},
              "when focus_manager_get returns null, uiFrame falls back to once post-loop");

        focusMgr.active = 0;
        focusRoot.children = focusChildren;
        focusRoot.count = 3;
        g_focusManager = &focusMgr;
        g_uiFrames = 0;
        g_events.clear();
        updateWithFocus(&focusRoot);
        check(g_uiFrames == 1 && g_events == std::vector<void*>{&mainMenuPanel, &afterFocus, &g_uiFrameMarker},
              "when FocusManager is inactive, uiFrame falls back to once post-loop");

        focusMgr.active = 1;
        FakeWidget nonRoot{};
        void* nonRootChildren[1] = {&focusMgr};
        nonRoot.active = 1;
        nonRoot.children = nonRootChildren;
        nonRoot.count = 1;
        g_uiFrames = 0;
        g_events.clear();
        updateWithFocus(&nonRoot);
        check(g_uiFrames == 0 && g_events == std::vector<void*>{&focusMgr},
              "non-root UpdateWidget containing FocusManager does not run uiFrame");
    }
    FreeLibrary(compatFocus);

    std::printf("%s compat overrides (%d failure(s))\n", g_failures ? "FAIL" : "PASS", g_failures);
    return g_failures ? 1 : 0;
}
