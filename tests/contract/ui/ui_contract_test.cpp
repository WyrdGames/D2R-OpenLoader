/*
 * Contract tests: Open API v1 UI, overlay, input, and frame listener services.
 *
 * Build: g++ -std=c++20 -Wall -Wextra -Wshadow -Werror -fsanitize=address,undefined
 *        -I<sdk/include> -I<services/frontend/v1/include> -I<services/localization/v1/include>
 *        ui_contract_test.cpp ui_service.cpp overlay_service.cpp input_service.cpp
 *        frame_listener.cpp -o ui_test -lpthread
 */

#include <openloader/frontend/v1/frame_listener.h>
#include <openloader/frontend/v1/input_service.h>
#include <openloader/frontend/v1/overlay_service.h>
#include <openloader/frontend/v1/ui_service.h>

#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace openloader::frontend::v1;

static int g_failures = 0;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "%s(%d): CHECK failed: %s\n", __FILE__,       \
                         __LINE__, #cond);                                     \
            ++g_failures;                                                      \
        }                                                                      \
    } while (0)

#define CHECK_OK(expr) CHECK(OL_SUCCEEDED(expr))
#define CHECK_ERR(expr, code) CHECK((expr) == (code))

static ol_plugin make_plugin(uint64_t id) { return ol_plugin{id}; }

// -- Fake UI backend --
static int32_t OL_CALL fake_create_panel(const char*, uint32_t,
                                          ol_ui_panel_id* out,
                                          void*) OL_NOEXCEPT_TYPE {
    static uint64_t next = 100;
    *out = next++;
    return OL_OK;
}
static int32_t OL_CALL fake_destroy_panel(ol_ui_panel_id,
                                           void*) OL_NOEXCEPT_TYPE {
    return OL_OK;
}
static int32_t OL_CALL fake_set_panel_visible(ol_ui_panel_id, int32_t,
                                               void*) OL_NOEXCEPT_TYPE {
    return OL_OK;
}
static int32_t OL_CALL fake_create_overlay(const char*, uint32_t,
                                            ol_ui_overlay_id* out,
                                            void*) OL_NOEXCEPT_TYPE {
    static uint64_t next = 200;
    *out = next++;
    return OL_OK;
}
static int32_t OL_CALL fake_destroy_overlay(ol_ui_overlay_id,
                                             void*) OL_NOEXCEPT_TYPE {
    return OL_OK;
}
static int32_t OL_CALL fake_get_mode(uint32_t* out,
                                      void*) OL_NOEXCEPT_TYPE {
    *out = static_cast<uint32_t>(OL_UI_MODE_IN_GAME);
    return OL_OK;
}

static ol_ui_backend make_fake_ui_backend() {
    ol_ui_backend b {};
    b.structSize = OL_UI_BACKEND_V1_SIZE;
    b.reserved = 0;
    b.createPanel = fake_create_panel;
    b.destroyPanel = fake_destroy_panel;
    b.setPanelVisible = fake_set_panel_visible;
    b.createOverlay = fake_create_overlay;
    b.destroyOverlay = fake_destroy_overlay;
    b.getMode = fake_get_mode;
    return b;
}

// -- Fake input backend --
static int32_t g_key_down = 0;
static int32_t OL_CALL fake_is_key_down(uint32_t,
                                          void*) OL_NOEXCEPT_TYPE {
    return g_key_down;
}
static int32_t OL_CALL fake_get_pointer(int32_t* x, int32_t* y,
                                         void*) OL_NOEXCEPT_TYPE {
    *x = 42;
    *y = 84;
    return OL_OK;
}
static int32_t OL_CALL fake_register_hotkey(uint32_t, uint32_t,
                                             ol_input_hotkey_cb, void*,
                                             uint32_t* out,
                                             void*) OL_NOEXCEPT_TYPE {
    static uint32_t next = 1;
    *out = next++;
    return OL_OK;
}
static int32_t OL_CALL fake_unregister_hotkey(uint32_t,
                                               void*) OL_NOEXCEPT_TYPE {
    return OL_OK;
}

static ol_input_backend make_fake_input_backend() {
    ol_input_backend b {};
    b.structSize = OL_INPUT_BACKEND_V1_SIZE;
    b.reserved = 0;
    b.isKeyDown = fake_is_key_down;
    b.getPointer = fake_get_pointer;
    b.registerHotkey = fake_register_hotkey;
    b.unregisterHotkey = fake_unregister_hotkey;
    return b;
}

// ---- UI service tests ----

static void test_ui_panel_lifecycle() {
    auto backend = make_fake_ui_backend();
    UiService svc;
    svc.SetBackend(&backend, nullptr);
    svc.SetViewport(1920, 1080);

    auto* api = svc.Table();
    ol_plugin p = make_plugin(1);

    ol_panel_desc desc {};
    desc.structSize = OL_PANEL_DESC_V1_SIZE;
    desc.name = "test_panel";
    desc.flags = 0;

    ol_panel panel = {};
    CHECK_OK(api->createPanel(p, &desc, &panel));
    CHECK(!OL_HANDLE_IS_NULL(panel));

    ol_panel found = {};
    CHECK_OK(api->findPanel(p, "test_panel", &found));
    CHECK(found.value == panel.value);

    CHECK_ERR(api->findPanel(p, "nonexistent", &found), OL_ERR_NOT_FOUND);

    CHECK_OK(api->setPanelVisible(p, panel, 1));
    int32_t visible = 0;
    CHECK_OK(api->getPanelVisible(p, panel, &visible));
    CHECK(visible == 1);

    CHECK_OK(api->destroyPanel(p, panel));
    CHECK_ERR(api->getPanelVisible(p, panel, &visible), OL_ERR_STALE_HANDLE);

    ol_panel_desc dup {};
    dup.structSize = OL_PANEL_DESC_V1_SIZE;
    dup.name = "dup_panel";
    ol_panel p1 = {}, p2 = {};
    CHECK_OK(api->createPanel(p, &dup, &p1));
    CHECK_ERR(api->createPanel(p, &dup, &p2), OL_ERR_CONFLICT);

    std::printf("PASS test_ui_panel_lifecycle\n");
}

static void test_ui_widget_ops() {
    auto backend = make_fake_ui_backend();
    UiService svc;
    svc.SetBackend(&backend, nullptr);

    auto* api = svc.Table();
    ol_plugin p = make_plugin(2);

    ol_panel_desc pdesc {};
    pdesc.structSize = OL_PANEL_DESC_V1_SIZE;
    pdesc.name = "widget_panel";
    ol_panel panel = {};
    CHECK_OK(api->createPanel(p, &pdesc, &panel));

    ol_widget widget = {};
    CHECK_OK(api->findWidget(p, panel, "button/ok", &widget));
    CHECK(!OL_HANDLE_IS_NULL(widget));

    ol_widget same = {};
    CHECK_OK(api->findWidget(p, panel, "button/ok", &same));
    CHECK(same.value == widget.value);

    ol_widget_state state {};
    state.structSize = sizeof(ol_widget_state);
    CHECK_OK(api->getWidgetState(p, widget, &state));
    CHECK(state.flags & OL_WIDGET_VISIBLE);

    CHECK_OK(api->setWidgetVisible(p, widget, 0));
    CHECK_OK(api->getWidgetState(p, widget, &state));
    CHECK(!(state.flags & OL_WIDGET_VISIBLE));

    ol_rect rect = {10, 20, 100, 50};
    CHECK_OK(api->setWidgetRect(p, widget, rect));
    CHECK_OK(api->getWidgetState(p, widget, &state));
    CHECK(state.rect.x == 10 && state.rect.width == 100);

    std::printf("PASS test_ui_widget_ops\n");
}

static void test_ui_modes_viewport() {
    auto backend = make_fake_ui_backend();
    UiService svc;
    svc.SetBackend(&backend, nullptr);
    svc.SetViewport(1280, 720);

    auto* api = svc.Table();
    ol_plugin p = make_plugin(3);

    uint64_t modes = 0;
    CHECK_OK(api->getUiModes(p, &modes));
    CHECK(modes & OL_UI_MODE_IN_GAME);

    int32_t w = 0, h = 0;
    CHECK_OK(api->getViewport(p, &w, &h));
    CHECK(w == 1280 && h == 720);

    std::printf("PASS test_ui_modes_viewport\n");
}

static void test_ui_unload_cleanup() {
    auto backend = make_fake_ui_backend();
    UiService svc;
    svc.SetBackend(&backend, nullptr);

    auto* api = svc.Table();
    ol_plugin p = make_plugin(4);

    ol_panel_desc desc {};
    desc.structSize = OL_PANEL_DESC_V1_SIZE;
    desc.name = "cleanup_panel";
    ol_panel panel = {};
    CHECK_OK(api->createPanel(p, &desc, &panel));

    svc.OnPluginUnload(p);

    ol_panel found = {};
    CHECK_ERR(api->findPanel(p, "cleanup_panel", &found), OL_ERR_NOT_FOUND);

    std::printf("PASS test_ui_unload_cleanup\n");
}

static void test_ui_ownership() {
    auto backend = make_fake_ui_backend();
    UiService svc;
    svc.SetBackend(&backend, nullptr);

    auto* api = svc.Table();
    ol_plugin p1 = make_plugin(10);
    ol_plugin p2 = make_plugin(20);

    ol_panel_desc desc {};
    desc.structSize = OL_PANEL_DESC_V1_SIZE;
    desc.name = "owned_panel";
    ol_panel panel = {};
    CHECK_OK(api->createPanel(p1, &desc, &panel));

    CHECK_ERR(api->destroyPanel(p2, panel), OL_ERR_DENIED);
    CHECK_ERR(api->setPanelVisible(p2, panel, 1), OL_ERR_DENIED);

    CHECK_OK(api->destroyPanel(p1, panel));

    std::printf("PASS test_ui_ownership\n");
}

// ---- Input service tests ----

static void test_input_key_hooks() {
    auto backend = make_fake_input_backend();
    InputService svc;
    svc.SetBackend(&backend, nullptr);

    auto* api = svc.Table();
    ol_plugin p = make_plugin(50);

    static int called_count = 0;
    called_count = 0;

    struct KeyCb {
        static uint32_t OL_CALL fn(const ol_key_event*, void*) noexcept {
            ++called_count;
            return OL_INPUT_CONSUME;
        }
    };

    ol_input_hook hook = {};
    CHECK_OK(api->addKeyHook(p, 0, KeyCb::fn, nullptr, &hook));
    CHECK(!OL_HANDLE_IS_NULL(hook));
    CHECK(svc.KeyHookCount() == 1);

    ol_key_event ev {};
    ev.structSize = sizeof(ol_key_event);
    ev.action = OL_KEY_DOWN;
    ev.key = 0x41;
    uint32_t result = svc.DispatchKey(&ev);
    CHECK(result == OL_INPUT_CONSUME);
    CHECK(called_count == 1);

    CHECK_OK(api->removeHook(p, hook));
    CHECK(svc.KeyHookCount() == 0);

    std::printf("PASS test_input_key_hooks\n");
}

static void test_input_hook_priority() {
    auto backend = make_fake_input_backend();
    InputService svc;
    svc.SetBackend(&backend, nullptr);

    auto* api = svc.Table();
    ol_plugin p = make_plugin(51);

    static std::vector<int> order;
    order.clear();

    struct HighCb {
        static uint32_t OL_CALL fn(const ol_key_event*, void*) noexcept {
            order.push_back(1);
            return OL_INPUT_PASS;
        }
    };
    struct LowCb {
        static uint32_t OL_CALL fn(const ol_key_event*, void*) noexcept {
            order.push_back(2);
            return OL_INPUT_PASS;
        }
    };

    ol_input_hook h1 = {}, h2 = {};
    CHECK_OK(api->addKeyHook(p, 10, LowCb::fn, nullptr, &h2));
    CHECK_OK(api->addKeyHook(p, 0, HighCb::fn, nullptr, &h1));

    ol_key_event ev {};
    ev.structSize = sizeof(ol_key_event);
    ev.action = OL_KEY_DOWN;
    svc.DispatchKey(&ev);

    CHECK(order.size() == 2);
    CHECK(order[0] == 1);
    CHECK(order[1] == 2);

    std::printf("PASS test_input_hook_priority\n");
}

static void test_input_hotkeys() {
    auto backend = make_fake_input_backend();
    InputService svc;
    svc.SetBackend(&backend, nullptr);

    auto* api = svc.Table();
    ol_plugin p = make_plugin(52);

    static int fired = 0;
    fired = 0;
    struct HkCb {
        static void OL_CALL fn(ol_hotkey, void*) noexcept { ++fired; }
    };

    ol_hotkey_desc desc {};
    desc.structSize = OL_HOTKEY_DESC_V1_SIZE;
    desc.name = "test.hotkey";
    desc.label = "Test Hotkey";
    desc.defaultKey = 0x70;
    desc.defaultModifiers = OL_MOD_CTRL;
    desc.callback = HkCb::fn;
    desc.userData = nullptr;

    ol_hotkey hk = {};
    CHECK_OK(api->registerHotkey(p, &desc, &hk));
    CHECK(!OL_HANDLE_IS_NULL(hk));
    CHECK(svc.HotkeyCount() == 1);

    uint32_t key = 0, mods = 0;
    CHECK_OK(api->getHotkeyBinding(p, hk, &key, &mods));
    CHECK(key == 0x70);
    CHECK(mods == OL_MOD_CTRL);

    ol_hotkey_desc dup = desc;
    ol_hotkey hk2 = {};
    CHECK_ERR(api->registerHotkey(p, &dup, &hk2), OL_ERR_CONFLICT);

    CHECK_OK(api->unregisterHotkey(p, hk));
    CHECK(svc.HotkeyCount() == 0);

    std::printf("PASS test_input_hotkeys\n");
}

static void test_input_key_state() {
    auto backend = make_fake_input_backend();
    InputService svc;
    svc.SetBackend(&backend, nullptr);

    auto* api = svc.Table();
    ol_plugin p = make_plugin(53);

    g_key_down = 1;
    int32_t down = 0;
    CHECK_OK(api->isKeyDown(p, 0x41, &down));
    CHECK(down == 1);

    g_key_down = 0;
    CHECK_OK(api->isKeyDown(p, 0x41, &down));
    CHECK(down == 0);

    int32_t x = 0, y = 0;
    uint32_t buttons = 0;
    CHECK_OK(api->getPointer(p, &x, &y, &buttons));
    CHECK(x == 42 && y == 84);

    std::printf("PASS test_input_key_state\n");
}

static void test_input_unload_cleanup() {
    auto backend = make_fake_input_backend();
    InputService svc;
    svc.SetBackend(&backend, nullptr);

    auto* api = svc.Table();
    ol_plugin p = make_plugin(54);

    struct NoopKey {
        static uint32_t OL_CALL fn(const ol_key_event*, void*) noexcept { return OL_INPUT_PASS; }
    };
    ol_input_hook h = {};
    CHECK_OK(api->addKeyHook(p, 0, NoopKey::fn, nullptr, &h));

    ol_hotkey_desc desc {};
    desc.structSize = OL_HOTKEY_DESC_V1_SIZE;
    desc.name = "cleanup.hk";
    desc.label = "x";
    desc.defaultKey = 0x41;
    struct NoopHk {
        static void OL_CALL fn(ol_hotkey, void*) noexcept {}
    };
    desc.callback = NoopHk::fn;
    ol_hotkey hk = {};
    CHECK_OK(api->registerHotkey(p, &desc, &hk));

    CHECK(svc.KeyHookCount() == 1);
    CHECK(svc.HotkeyCount() == 1);

    svc.OnPluginUnload(p);

    CHECK(svc.KeyHookCount() == 0);
    CHECK(svc.HotkeyCount() == 0);

    std::printf("PASS test_input_unload_cleanup\n");
}

// ---- Overlay service tests ----

static void test_overlay_lifecycle() {
    auto backend = make_fake_ui_backend();
    OverlayService svc;
    svc.SetBackend(&backend, nullptr);

    auto* api = svc.Table();
    ol_plugin p = make_plugin(60);

    static int draw_count = 0;
    draw_count = 0;
    struct DrawCb {
        static void OL_CALL fn(const ol_draw_context*, void*) noexcept { ++draw_count; }
    };

    ol_overlay_desc desc {};
    desc.structSize = OL_OVERLAY_DESC_V1_SIZE;
    desc.layer = OL_LAYER_HUD;
    desc.zOrder = 0;
    desc.name = "test_overlay";
    desc.draw = DrawCb::fn;

    ol_overlay overlay = {};
    CHECK_OK(api->addOverlay(p, &desc, &overlay));
    CHECK(!OL_HANDLE_IS_NULL(overlay));
    CHECK(svc.OverlayCount() == 1);

    svc.RunFrame(1, 1920, 1080);
    CHECK(draw_count == 1);

    CHECK_OK(api->setOverlayEnabled(p, overlay, 0));
    svc.RunFrame(2, 1920, 1080);
    CHECK(draw_count == 1);

    CHECK_OK(api->setOverlayEnabled(p, overlay, 1));
    svc.RunFrame(3, 1920, 1080);
    CHECK(draw_count == 2);

    CHECK_OK(api->removeOverlay(p, overlay));
    CHECK(svc.OverlayCount() == 0);

    std::printf("PASS test_overlay_lifecycle\n");
}

static void test_overlay_images() {
    auto backend = make_fake_ui_backend();
    OverlayService svc;
    svc.SetBackend(&backend, nullptr);

    auto* api = svc.Table();
    ol_plugin p = make_plugin(61);

    uint32_t pixels[4] = {0xFF000000, 0xFF0000FF, 0xFF00FF00, 0xFFFF0000};
    ol_image img = {};
    CHECK_OK(api->createImage(p, 2, 2, pixels, &img));
    CHECK(!OL_HANDLE_IS_NULL(img));

    uint32_t w = 0, h = 0;
    CHECK_OK(api->getImageSize(p, img, &w, &h));
    CHECK(w == 2 && h == 2);

    CHECK_OK(api->releaseImage(p, img));
    CHECK_ERR(api->getImageSize(p, img, &w, &h), OL_ERR_STALE_HANDLE);

    std::printf("PASS test_overlay_images\n");
}

static void test_overlay_unload_cleanup() {
    auto backend = make_fake_ui_backend();
    OverlayService svc;
    svc.SetBackend(&backend, nullptr);

    auto* api = svc.Table();
    ol_plugin p = make_plugin(62);

    struct NoopDraw {
        static void OL_CALL fn(const ol_draw_context*, void*) noexcept {}
    };
    ol_overlay_desc desc {};
    desc.structSize = OL_OVERLAY_DESC_V1_SIZE;
    desc.layer = OL_LAYER_WORLD;
    desc.draw = NoopDraw::fn;
    desc.name = "cleanup_overlay";
    ol_overlay overlay = {};
    CHECK_OK(api->addOverlay(p, &desc, &overlay));

    uint32_t pixels[1] = {0xFFFFFFFF};
    ol_image img = {};
    CHECK_OK(api->createImage(p, 1, 1, pixels, &img));

    svc.OnPluginUnload(p);

    CHECK(svc.OverlayCount() == 0);
    CHECK(svc.ImageCount() == 0);

    std::printf("PASS test_overlay_unload_cleanup\n");
}

static void test_overlay_imgui_unsupported() {
    auto backend = make_fake_ui_backend();
    OverlayService svc;
    svc.SetBackend(&backend, nullptr);

    auto* api = svc.Table();
    ol_plugin p = make_plugin(63);

    struct NoopDraw2 {
        static void OL_CALL fn(const ol_draw_context*, void*) noexcept {}
    };
    ol_overlay_desc desc {};
    desc.structSize = OL_OVERLAY_DESC_V1_SIZE;
    desc.layer = OL_LAYER_IMGUI;
    desc.draw = NoopDraw2::fn;
    desc.name = "imgui_test";
    ol_overlay overlay = {};
    CHECK_ERR(api->addOverlay(p, &desc, &overlay), OL_ERR_UNSUPPORTED);

    std::printf("PASS test_overlay_imgui_unsupported\n");
}

// ---- Frame listener tests ----

static void test_frame_listener() {
    FrameListener fl;

    std::vector<uint32_t> received_events;
    fl.SetEventDelivery([&](const ol_event* event) {
        received_events.push_back(event->eventId);
    });

    fl.OnUiFrame(1, 1920, 1080);
    CHECK(fl.FrameCount() == 1);
    CHECK(received_events.size() >= 1);
    CHECK(received_events[0] == OL_EVENT_UI_FRAME);

    received_events.clear();
    fl.OnUiFrame(2, 1920, 1080);
    CHECK(fl.FrameCount() == 2);
    CHECK(received_events.size() == 1);
    CHECK(received_events[0] == OL_EVENT_UI_FRAME);

    received_events.clear();
    fl.OnUiFrame(3, 1280, 720);
    CHECK(received_events.size() == 2);
    CHECK(received_events[0] == OL_EVENT_UI_FRAME);
    CHECK(received_events[1] == OL_EVENT_VIEWPORT);

    std::printf("PASS test_frame_listener\n");
}

int main() {
    // UI tests
    test_ui_panel_lifecycle();
    test_ui_widget_ops();
    test_ui_modes_viewport();
    test_ui_unload_cleanup();
    test_ui_ownership();

    // Input tests
    test_input_key_hooks();
    test_input_hook_priority();
    test_input_hotkeys();
    test_input_key_state();
    test_input_unload_cleanup();

    // Overlay tests
    test_overlay_lifecycle();
    test_overlay_images();
    test_overlay_unload_cleanup();
    test_overlay_imgui_unsupported();

    // Frame listener
    test_frame_listener();

    if (g_failures == 0) {
        std::printf("OK: all UI contract tests passed\n");
    } else {
        std::printf("FAILED: %d UI contract test(s) failed\n", g_failures);
    }
    return g_failures == 0 ? 0 : 1;
}
