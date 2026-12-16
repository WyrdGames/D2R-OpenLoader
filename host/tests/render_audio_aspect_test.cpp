// PRIVATE. Wine check of the RC-03 setAspect backend: aspect math, setAspect state, live hooks, refresh generations and teardown.

#include "render_audio_aspect.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace {

int g_failures = 0;
int g_errorLogs = 0;
int g_modeChanges = 0;
void* g_modeContext = nullptr;

void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

void checkf(bool ok, const char* fmt, ...) {
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    check(ok, line);
}

ol_aspect_override aspect(uint32_t num, uint32_t den, uint32_t flags = 0) {
    ol_aspect_override a{};
    a.structSize = OL_ASPECT_OVERRIDE_V1_SIZE;
    a.numerator = num;
    a.denominator = den;
    a.flags = flags;
    return a;
}

float ratio(uint32_t num, uint32_t den) { return static_cast<float>(num) / static_cast<float>(den); }

void OL_CALL onModeChanged(void* context) noexcept {
    ++g_modeChanges;
    g_modeContext = context;
}

constexpr size_t kFakeImageSize = 0x10000;
constexpr uint32_t kMouseClampRva = 0x1000, kDrawRectRva = 0x1300, kUiUpdateRva = 0x1400;
// Alone on its page, so the install-failure check can make it non-executable.
constexpr uint32_t kVignetteRva = 0x4000;
// Each sidebar wrapper puts its call to draw_rect 24 bytes in.
constexpr uint32_t kWrapperCallOffset = 24;
constexpr uint32_t kLeftCallRva = 0x2000 + kWrapperCallOffset, kRightCallRva = 0x2100 + kWrapperCallOffset;
constexpr uint32_t kRootUiRva = 0x3000, kRendererRva = 0x3008;
constexpr uint32_t kHookRvas[] = {kMouseClampRva, kDrawRectRva, kUiUpdateRva, kVignetteRva};

std::string binding(const char* name, const char* kind, const char* source, uint32_t number, const char* groups) {
    char text[384];
    std::snprintf(text, sizeof text,
                  "[[binding]]\nname = \"%s\"\nkind = \"%s\"\n%s = 0x%x\ngroups = [%s]\nevidence = \"test\"\n\n", name,
                  kind, source, number, groups);
    return text;
}

std::string fakeTable(const char* skip = nullptr) {
    struct Row {
        const char* name;
        const char* kind;
        const char* source;
        uint32_t number;
    };
    const Row rows[] = {
        {"host.render_audio.mouse_clamp", "fn", "rva", 0x1000},
        {"host.render_audio.mouse_viewport", "fn", "rva", 0x1100},
        {"host.render_audio.window_size", "fn", "rva", 0x1200},
        {"host.render_audio.draw_rect", "fn", "rva", kDrawRectRva},
        {"host.render_audio.ui_update_resolution", "fn", "rva", 0x1400},
        {"host.render_audio.ui_set_width", "fn", "rva", 0x1500},
        {"host.render_audio.ui_set_position", "fn", "rva", 0x1600},
        {"host.render_audio.ui_hd_setting", "fn", "rva", 0x1700},
        {"host.render_audio.ui_compact_layout", "fn", "rva", 0x1800},
        {"host.render_audio.ui_compact_suppressed", "fn", "rva", 0x1900},
        {"host.render_audio.vignette_setup", "fn", "rva", kVignetteRva},
        {"host.render_audio.sidebar_left_return", "const", "value", kLeftCallRva + 5},
        {"host.render_audio.sidebar_right_return", "const", "value", kRightCallRva + 5},
        {"host.render_audio.renderer", "var", "rva", kRendererRva},
        {"host.render_audio.ui.hd_flag", "field", "value", 0xb9},
        {"host.render_audio.ui.position", "field", "value", 0x70},
        {"host.render_audio.ui.width", "field", "value", 0x78},
        {"host.render_audio.ui.scale", "field", "value", 0x80},
        {"host.render_audio.ui.screen_width", "field", "value", 0xbc},
        {"host.render_audio.renderer.render_width", "field", "value", 0x11730},
        {"host.render_audio.renderer.render_height", "field", "value", 0x11734},
        {"host.render_audio.renderer.vignette_dirty", "field", "value", 0x139ab8},
        {"host.render_audio.vignette.ctx_renderer", "field", "value", 0x8},
        {"host.render_audio.vignette.pass_allocator", "field", "value", 0x10},
        {"host.render_audio.vignette.allocator_page", "field", "value", 0x0},
        {"host.render_audio.vignette.page_used", "field", "value", 0x18},
        {"host.render_audio.vignette.page_cpu_base", "field", "value", 0x20},
    };
    std::string text = "schema = \"olp-bindings/1\"\n\n[image]\nkey = \"aspect-test\"\ntime_date_stamp = 0x1\n"
                       "size_of_image = 0x10000\nimage_base = 0x140000000\n\n";
    for (const Row& r : rows)
        if (!skip || std::strcmp(skip, r.name) != 0) text += binding(r.name, r.kind, r.source, r.number, "");
    if (!skip || std::strcmp(skip, "game.fn.ui_show_modifier_hints") != 0)
        text += binding("game.fn.ui_show_modifier_hints", "fn", "rva", 0x1b00, "\"items\"");
    if (!skip || std::strcmp(skip, "game.var.root_ui") != 0)
        text += binding("game.var.root_ui", "var", "rva", kRootUiRva, "\"items\"");
    return text;
}

olp_bindings_t* parse(const std::string& text) {
    char err[256] = {};
    olp_bindings_t* table = olp_bindings_parse(text.data(), text.size(), err, sizeof err);
    if (!table) std::printf("FAIL table: %s\n", err);
    return table;
}

void writeCall(uint8_t* image, uint32_t callRva, uint32_t calleeRva) {
    const int32_t rel = static_cast<int32_t>(calleeRva) - static_cast<int32_t>(callRva + 5);
    image[callRva] = 0xE8;
    std::memcpy(image + callRva + 1, &rel, sizeof rel);
}

std::vector<uint8_t> fakeImage() {
    std::vector<uint8_t> image(kFakeImageSize, 0xCC);
    for (uint32_t rva : kHookRvas)
        for (uint32_t i = 0; i < 16; ++i) image[rva + i] = static_cast<uint8_t>(rva + i);
    writeCall(image.data(), kLeftCallRva, kDrawRectRva);
    writeCall(image.data(), kRightCallRva, kDrawRectRva);
    std::memset(image.data() + kRootUiRva, 0, 16);
    return image;
}

// ---- pure math -------------------------------------------------------------------

struct Screen {
    int32_t w, h;
};
constexpr Screen k1080p{1920, 1080}, k1720{1720, 720}, k2560x1080{2560, 1080}, k3440{3440, 1440}, k2560x720{2560, 720};
const Screen kScreens[] = {k1080p, k1720, k2560x1080, k3440, k2560x720};

void testEffectiveAspect() {
    check(!olp::host::effectiveAspect(nullptr).active, "null aspect is stock");
    const ol_aspect_override zero = aspect(0, 0);
    check(!olp::host::effectiveAspect(&zero).active, "0/0 is stock");
    const ol_aspect_override wide = aspect(21, 9);
    const olp::host::EffectiveAspect a = olp::host::effectiveAspect(&wide);
    check(a.active && a.aspect == ratio(21, 9) && !a.pillarbox, "21:9 is active with float(21)/float(9)");
    const ol_aspect_override boxed = aspect(32, 9, OL_ASPECT_PILLARBOX);
    check(olp::host::effectiveAspect(&boxed).pillarbox, "OL_ASPECT_PILLARBOX sets pillarbox");
    check(std::memcmp(&olp::host::kStockAspect, "\x72\x1c\x07\x40", 4) == 0, "stock aspect is the game's 0x40071c72");
}

void testValidate() {
    using olp::host::validateAspectOverride;
    const ol_aspect_override ok[] = {aspect(0, 0), aspect(21, 9), aspect(1, 4), aspect(8, 1),
                                     aspect(32, 9, OL_ASPECT_PILLARBOX)};
    for (const ol_aspect_override& a : ok)
        checkf(validateAspectOverride(&a) == OL_OK, "valid %u:%u flags=%u", a.numerator, a.denominator, a.flags);
    check(validateAspectOverride(nullptr) == OL_OK, "null is valid (stock)");
    const ol_aspect_override bad[] = {aspect(21, 0), aspect(0, 9), aspect(9, 1), aspect(1, 5), aspect(21, 9, 0x2)};
    for (const ol_aspect_override& a : bad)
        checkf(validateAspectOverride(&a) == OL_ERR_INVALID_ARG, "invalid %u:%u flags=%u is refused", a.numerator,
               a.denominator, a.flags);
    ol_aspect_override reserved = aspect(21, 9);
    reserved.reserved = 1;
    check(validateAspectOverride(&reserved) == OL_ERR_INVALID_ARG, "reserved != 0 is refused");
    ol_aspect_override small = aspect(21, 9);
    small.structSize = 8;
    check(validateAspectOverride(&small) == OL_ERR_BAD_STRUCT_SIZE, "short structSize is refused");
}

void testSidebars() {
    using olp::host::sidebarWidth;
    const float stock = olp::host::kStockAspect;
    check(sidebarWidth(1920, 1080, stock) <= 0, "stock 1920x1080 (16:9) draws no bars");
    checkf(sidebarWidth(1720, 720, stock) == 100, "stock 1720x720 bars 100 (got %d)", sidebarWidth(1720, 720, stock));
    checkf(sidebarWidth(2560, 1080, stock) == 140, "stock 2560x1080 bars 140 (got %d)", sidebarWidth(2560, 1080, stock));
    checkf(sidebarWidth(3440, 1440, stock) == 200, "stock 3440x1440 bars 200 (got %d)", sidebarWidth(3440, 1440, stock));
    checkf(sidebarWidth(2560, 720, stock) == 520, "stock 2560x720 bars 520 (got %d)", sidebarWidth(2560, 720, stock));
    for (const Screen& s : kScreens)
        checkf(sidebarWidth(s.w, s.h, ratio(8, 1)) <= 0, "8:1 on %dx%d draws no bars", s.w, s.h);
    checkf(sidebarWidth(2560, 1080, ratio(21, 9)) == 20, "21:9 on 2560x1080 bars 20 (got %d)",
           sidebarWidth(2560, 1080, ratio(21, 9)));
    checkf(sidebarWidth(3440, 1440, ratio(43, 18)) == 0, "43:18 on 3440x1440 bars 0");
    checkf(sidebarWidth(1720, 720, ratio(43, 18)) == 0, "43:18 on 1720x720 bars 0");
    checkf(sidebarWidth(2560, 1080, ratio(64, 27)) == 0, "64:27 on 2560x1080 bars 0");
    checkf(sidebarWidth(2560, 720, ratio(32, 9)) == 0, "32:9 on 2560x720 bars 0");
    checkf(sidebarWidth(2560, 1080, ratio(16, 9)) == 320, "16:9 on 2560x1080 bars 320");
}

void testMouseClamp() {
    using olp::host::mouseClampBounds;
    const float stock = olp::host::kStockAspect;
    olp::host::MouseClampBounds b = mouseClampBounds(2560, 720, stock);
    checkf(b.minX == 520 && b.maxX == 2040, "stock 2560x720 clamps x to [520, 2040] (got [%d, %d])", b.minX, b.maxX);
    b = mouseClampBounds(2560, 1080, stock);
    checkf(b.minX == 140 && b.maxX == 2420, "stock 2560x1080 clamps x to [140, 2420] (got [%d, %d])", b.minX, b.maxX);
    b = mouseClampBounds(3440, 1440, stock);
    checkf(b.minX == 200 && b.maxX == 3240, "stock 3440x1440 clamps x to [200, 3240] (got [%d, %d])", b.minX, b.maxX);
    b = mouseClampBounds(1720, 720, stock);
    checkf(b.minX == 100 && b.maxX == 1620, "stock 1720x720 clamps x to [100, 1620] (got [%d, %d])", b.minX, b.maxX);
    b = mouseClampBounds(1920, 1080, stock);
    check(b.minX <= 0 && b.maxX >= 1920, "stock 1920x1080 leaves [0, W] unclamped");
    for (const Screen& s : kScreens) {
        b = mouseClampBounds(s.w, s.h, ratio(8, 1));
        checkf(b.minX <= 0 && b.maxX >= s.w, "8:1 on %dx%d leaves [0, W] unclamped", s.w, s.h);
    }
    b = mouseClampBounds(2560, 1080, ratio(21, 9));
    checkf(b.minX == 20 && b.maxX == 2540, "21:9 on 2560x1080 clamps x to [20, 2540] (got [%d, %d])", b.minX, b.maxX);
    b = mouseClampBounds(2560, 720, ratio(32, 9));
    checkf(b.minX == 0 && b.maxX == 2560, "32:9 on 2560x720 clamps x to [0, 2560] (got [%d, %d])", b.minX, b.maxX);
}

void checkUi(const Screen& s, float a, bool pillarbox, int32_t logical, int32_t width, int32_t offset, const char* what) {
    const float scale = static_cast<float>(s.h) / static_cast<float>(olp::host::kUiLogicalHeight);
    const olp::host::UiRootLayout l = olp::host::uiRootLayout(30, s.w, scale, a, pillarbox);
    checkf(l.logicalWidth == logical && l.width == width && l.posX == 30 + offset,
           "%s %dx%d%s: logical %d width %d posX %d (got %d %d %d)", what, s.w, s.h, pillarbox ? " pillarbox" : "",
           logical, width, 30 + offset, l.logicalWidth, l.width, l.posX);
}

void testUiLayout() {
    const float stock = olp::host::kStockAspect;
    checkUi(k1080p, stock, false, 3840, 3840, 0, "stock");
    checkUi(k1720, stock, false, 5160, 4560, 100, "stock");
    checkUi(k2560x1080, stock, false, 5120, 4560, 140, "stock");
    checkUi(k3440, stock, false, 5160, 4560, 200, "stock");
    checkUi(k2560x720, stock, false, 7680, 4560, 520, "stock");
    checkUi(k2560x1080, ratio(21, 9), false, 5120, 5040, 20, "21:9");
    checkUi(k2560x1080, ratio(21, 9), true, 5120, 4560, 140, "21:9");
    checkUi(k3440, ratio(43, 18), false, 5160, 5160, 0, "43:18");
    checkUi(k3440, ratio(43, 18), true, 5160, 4560, 200, "43:18");
    checkUi(k1720, ratio(43, 18), false, 5160, 5160, 0, "43:18");
    checkUi(k2560x1080, ratio(64, 27), false, 5120, 5120, 0, "64:27");
    checkUi(k2560x720, ratio(32, 9), false, 7680, 7680, 0, "32:9");
    checkUi(k2560x720, ratio(32, 9), true, 7680, 4560, 520, "32:9");
    checkUi(k2560x720, ratio(8, 1), false, 7680, 7680, 0, "8:1");
    checkUi(k1080p, ratio(8, 1), false, 3840, 3840, 0, "8:1");
    checkUi(k3440, ratio(16, 9), false, 5160, 3840, 440, "16:9");
    checkUi(k3440, ratio(16, 9), true, 5160, 3840, 440, "16:9");
}

// ---- backend lifecycle ---------------------------------------------------------

void testUnavailable() {
    olp::host::prepareAspectHooks(nullptr, nullptr, 0);
    check(olp::host::renderAudioAspectBackend() == nullptr, "no table: no backend");

    std::vector<uint8_t> image = fakeImage();
    const char* required[] = {"host.render_audio.vignette_setup", "host.render_audio.sidebar_right_return",
                              "host.render_audio.renderer.vignette_dirty", "game.fn.ui_show_modifier_hints",
                              "game.var.root_ui"};
    for (const char* name : required) {
        olp_bindings_t* table = parse(fakeTable(name));
        olp::host::prepareAspectHooks(table, image.data(), image.size());
        checkf(olp::host::renderAudioAspectBackend() == nullptr, "without %s: no backend", name);
        uint32_t checked = 0, restored = 0;
        olp::host::verifyAspectSites(checked, restored);
        checkf(checked == 0 && restored == 0, "without %s: no site is snapshotted", name);
        olp_bindings_free(table);
    }

    olp_bindings_t* table = parse(fakeTable());
    image[kLeftCallRva] = 0x90;
    olp::host::prepareAspectHooks(table, image.data(), image.size());
    check(olp::host::renderAudioAspectBackend() == nullptr, "a sidebar return that follows no call to draw_rect: no backend");
    image = fakeImage();
    writeCall(image.data(), kRightCallRva, 0x1400);
    olp::host::prepareAspectHooks(table, image.data(), image.size());
    check(olp::host::renderAudioAspectBackend() == nullptr, "a sidebar call to another function: no backend");
    uint32_t checked = 0, restored = 0;
    olp::host::verifyAspectSites(checked, restored);
    olp_bindings_free(table);
}

void testBackend() {
    std::vector<uint8_t> image = fakeImage();
    alignas(16) static uint8_t fakeUi[0x100] = {};
    *reinterpret_cast<int32_t*>(fakeUi + 0xbc) = 1234;
    void* uiPtr = fakeUi;
    std::memcpy(image.data() + kRootUiRva, &uiPtr, sizeof uiPtr);

    olp_bindings_t* table = parse(fakeTable());
    olp::host::prepareAspectHooks(table, image.data(), image.size());
    const ol_render_audio_backend* be = olp::host::renderAudioAspectBackend();
    check(be != nullptr, "all sites bound: backend available");
    if (!be) {
        olp_bindings_free(table);
        return;
    }
    check(be->structSize == OL_RENDER_AUDIO_BACKEND_V1_SIZE && be->reserved == 0, "backend structSize is V1, reserved 0");
    check(be->bindCore && be->setAspect, "bindCore and setAspect are served");
    check(!be->setActiveHooks && !be->setCamera && !be->setVisual && !be->attachUnitEffect && !be->detachUnitEffect &&
              !be->getStats && !be->getSettings && !be->playSound && !be->stopSound && !be->lookupSound &&
              !be->getVolumes && !be->getSoundTableInfo,
          "every other slot is null");

    check(be->bindCore(nullptr, nullptr, nullptr) == OL_ERR_INVALID_ARG, "bindCore(null) is refused");
    ol_render_audio_core_hooks hooks{};
    hooks.structSize = 8;
    check(be->bindCore(&hooks, nullptr, nullptr) == OL_ERR_BAD_STRUCT_SIZE, "bindCore with a short struct is refused");
    hooks.structSize = OL_RENDER_AUDIO_CORE_HOOKS_V1_SIZE;
    hooks.renderModeChanged = &onModeChanged;
    int coreContext = 0;
    check(be->bindCore(&hooks, &coreContext, nullptr) == OL_OK, "bindCore with V1 hooks binds");

    check(!olp::host::currentAspect().active, "starts on stock");
    const ol_aspect_override wide = aspect(21, 9);
    check(be->setAspect(&wide, nullptr) == OL_OK, "setAspect 21:9 before the hooks are installed succeeds");
    olp::host::EffectiveAspect a = olp::host::currentAspect();
    check(a.active && a.aspect == ratio(21, 9) && !a.pillarbox, "state is 21:9");
    check(g_modeChanges == 1 && g_modeContext == &coreContext, "renderModeChanged told the core with its context");
    check(be->setAspect(&wide, nullptr) == OL_OK && g_modeChanges == 1, "the same aspect again does not notify");
    check(*reinterpret_cast<int32_t*>(fakeUi + 0xbc) == 1234, "without installed hooks the game ui is not touched");

    const ol_aspect_override super = aspect(32, 9);
    check(be->setAspect(&super, nullptr) == OL_OK, "setAspect 32:9");
    a = olp::host::currentAspect();
    check(a.active && a.aspect == ratio(32, 9) && !a.pillarbox && g_modeChanges == 2, "state is 32:9, notified");
    const ol_aspect_override boxed = aspect(32, 9, OL_ASPECT_PILLARBOX);
    check(be->setAspect(&boxed, nullptr) == OL_OK, "setAspect 32:9 pillarbox");
    a = olp::host::currentAspect();
    check(a.active && a.aspect == ratio(32, 9) && a.pillarbox && g_modeChanges == 3, "state is 32:9 pillarbox, notified");

    const ol_aspect_override bad[] = {aspect(21, 0), aspect(9, 1), aspect(1, 5), aspect(21, 9, 0x4)};
    for (const ol_aspect_override& b : bad)
        checkf(be->setAspect(&b, nullptr) == OL_ERR_INVALID_ARG, "setAspect %u:%u flags=%u is refused", b.numerator,
               b.denominator, b.flags);
    a = olp::host::currentAspect();
    check(a.active && a.aspect == ratio(32, 9) && a.pillarbox && g_modeChanges == 3, "a refused aspect keeps the state");

    const ol_aspect_override zero = aspect(0, 0);
    check(be->setAspect(&zero, nullptr) == OL_OK && !olp::host::currentAspect().active && g_modeChanges == 4,
          "0/0 restores stock and notifies");
    check(be->setAspect(nullptr, nullptr) == OL_OK && !olp::host::currentAspect().active && g_modeChanges == 4,
          "null on stock is a no-op");
    check(be->setAspect(&wide, nullptr) == OL_OK && g_modeChanges == 5, "21:9 again");
    check(be->setAspect(nullptr, nullptr) == OL_OK && !olp::host::currentAspect().active && g_modeChanges == 6,
          "null restores stock and notifies");
    check(be->setAspect(&wide, nullptr) == OL_OK && olp::host::currentAspect().active, "21:9 held into shutdown");

    olp::host::removeAspectHooks();
    check(!olp::host::currentAspect().active, "removeAspectHooks resets to stock");
    const int changesAtShutdown = g_modeChanges;
    check(be->setAspect(nullptr, nullptr) == OL_OK, "setAspect(null) after shutdown succeeds");
    check(be->setAspect(&wide, nullptr) == OL_ERR_UNAVAILABLE, "setAspect 21:9 after shutdown is unavailable");
    check(g_modeChanges == changesAtShutdown && !olp::host::currentAspect().active, "shutdown calls stay stock and silent");
    check(!olp::host::installAspectHooks(), "no install after shutdown");
    check(*reinterpret_cast<int32_t*>(fakeUi + 0xbc) == 1234, "shutdown never touched the game ui");

    uint32_t checked = 0, restored = 0;
    olp::host::verifyAspectSites(checked, restored);
    check(checked == 4 && restored == 4, "four prepared sites are checked and unchanged");
    check(olp::host::renderAudioAspectBackend() == nullptr, "after verify the session is gone");
    check(be->setAspect(nullptr, nullptr) == OL_OK, "setAspect(null) through the kept table after close succeeds");

    olp::host::prepareAspectHooks(table, image.data(), image.size());
    check(olp::host::renderAudioAspectBackend() == be, "a new session serves the same table");
    image[0x1400 + 3] ^= 0xFF;
    const int errorsBefore = g_errorLogs;
    checked = restored = 0;
    olp::host::verifyAspectSites(checked, restored);
    check(checked == 4 && restored == 3 && g_errorLogs == errorsBefore + 1, "a changed site is reported");
    olp_bindings_free(table);
}

void testRealTable(const char* path) {
    char err[512] = {};
    olp_bindings_t* table = olp_bindings_load(path, err, sizeof err);
    check(table != nullptr, "d2r-91923-clean binding table loads");
    if (!table) {
        std::printf("     %s\n", err);
        return;
    }
    const olp_image_info_t* info = olp_bindings_image(table);
    auto* image = static_cast<uint8_t*>(VirtualAlloc(nullptr, info->size_of_image, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    check(image != nullptr, "zeroed image of SizeOfImage");
    if (image) {
        olp::host::prepareAspectHooks(table, image, info->size_of_image);
        check(olp::host::renderAudioAspectBackend() == nullptr, "zero bytes at the sidebar calls: no backend");
        writeCall(image, 0x8441dc, 0x657b90);
        writeCall(image, 0x844200, 0x657b90);
        olp::host::prepareAspectHooks(table, image, info->size_of_image);
        check(olp::host::renderAudioAspectBackend() != nullptr, "the d2r-91923-clean table carries every aspect binding");
        uint32_t checked = 0, restored = 0;
        olp::host::verifyAspectSites(checked, restored);
        check(checked == 4 && restored == 4, "the d2r-91923-clean table prepares four sites");
        VirtualFree(image, 0, MEM_RELEASE);
    }
    olp_bindings_free(table);
}

// ---- live hooks on executable stubs ------------------------------------------------

constexpr ptrdiff_t kUiPosition = 0x70, kUiWidth = 0x78, kUiScale = 0x80, kUiHd = 0xb9, kUiScreenWidth = 0xbc;
constexpr ptrdiff_t kRenderWidth = 0x11730, kRenderHeight = 0x11734, kVignetteDirty = 0x139ab8;

using MouseFn = uint64_t (*)(uint64_t);
using RectFn = void (*)(int32_t, int32_t, int32_t, int32_t, const float*, int32_t);
using UiFn = void (*)(void*);
using VignetteFn = void (*)(void*, void*, void*);

struct FakeGame {
    int32_t winW = 2560, winH = 1080;
    int mouseCalls = 0, rectCalls = 0, bakes = 0, setups = 0;
    int32_t rect[4] = {};
    void (*duringBake)() = nullptr;
    void (*duringSetup)() = nullptr;
    std::atomic<bool> blockHd{false};
    HANDLE hdEntered = nullptr, hdRelease = nullptr;
};
FakeGame g_game;
const ol_render_audio_backend* g_be = nullptr;
alignas(16) uint8_t g_ui[0x100];
std::vector<uint8_t> g_renderer(0x140000);
alignas(16) uint8_t g_cpu[0x40];
alignas(16) uint8_t g_page[0x28];
void* g_allocator[1] = {g_page};
alignas(16) uint8_t g_pass[0x18];
alignas(16) uint8_t g_ctx[0x10];

template <typename T>
T& field(void* object, ptrdiff_t offset) {
    return *reinterpret_cast<T*>(static_cast<uint8_t*>(object) + offset);
}
uint64_t pack(int32_t x, int32_t y) { return (static_cast<uint64_t>(static_cast<uint32_t>(y)) << 32) | static_cast<uint32_t>(x); }

uint64_t gameMouseClamp(uint64_t point) {
    ++g_game.mouseCalls;
    return point;
}
uint64_t gameWindowSize() { return pack(g_game.winW, g_game.winH); }
void gameDrawRect(int32_t x0, int32_t y0, int32_t x1, int32_t y1, const float*, int32_t) {
    ++g_game.rectCalls;
    const int32_t r[4] = {x0, y0, x1, y1};
    std::memcpy(g_game.rect, r, sizeof r);
}
// The game's own HD bake: stock 19:9 width, centred.
void gameUiUpdate(void* ui) {
    ++g_game.bakes;
    const float scale = static_cast<float>(g_game.winH) / static_cast<float>(olp::host::kUiLogicalHeight);
    const olp::host::UiRootLayout l = olp::host::uiRootLayout(0, g_game.winW, scale, olp::host::kStockAspect, false);
    field<int32_t>(ui, kUiScreenWidth) = g_game.winW;
    field<float>(ui, kUiScale) = scale;
    field<uint8_t>(ui, kUiHd) = 1;
    field<int32_t>(ui, kUiWidth) = l.width;
    field<int32_t>(ui, kUiPosition) = l.posX;
    field<int32_t>(ui, kUiPosition + 4) = 0;
    if (auto f = std::exchange(g_game.duringBake, nullptr)) f();
}
void gameUiSetWidth(void* ui, int32_t width) { field<int32_t>(ui, kUiWidth) = width; }
void gameUiSetPosition(void* ui, const int32_t* xy) {
    field<int32_t>(ui, kUiPosition) = xy[0];
    field<int32_t>(ui, kUiPosition + 4) = xy[1];
}
bool gameTrue() { return true; }
bool gameFalse() { return false; }
bool gameIsHd() {
    if (!g_game.blockHd.exchange(false)) return true;
    SetEvent(g_game.hdEntered);
    WaitForSingleObject(g_game.hdRelease, INFINITE);
    return false;
}
void gameVignetteSetup(void*, void* pass, void*) {
    ++g_game.setups;
    void* page = *field<void**>(pass, 0x10);
    uint32_t& used = field<uint32_t>(page, 0x18);
    auto* constant = reinterpret_cast<float*>(field<uint8_t*>(page, 0x20) + used);
    constant[0] = static_cast<float>(static_cast<uint64_t>(field<uint32_t>(g_renderer.data(), kRenderWidth)));
    constant[1] = static_cast<float>(static_cast<uint64_t>(field<uint32_t>(g_renderer.data(), kRenderHeight)));
    constant[2] = olp::host::kStockAspect;
    constant[3] = 0.0f;
    used += 16;
    if (auto f = std::exchange(g_game.duringSetup, nullptr)) f();
}

// mov rax, imm64; jmp rax: a relocatable 10-byte prologue in front of the C++ stand-in.
void writeThunk(uint8_t* image, uint32_t rva, const void* fn) {
    image[rva] = 0x48;
    image[rva + 1] = 0xB8;
    std::memcpy(image + rva + 2, &fn, sizeof fn);
    image[rva + 10] = 0xFF;
    image[rva + 11] = 0xE0;
}

// Copies the two stack arguments and calls draw_rect from callRva, so the detour sees the bound return address.
void writeSidebarWrapper(uint8_t* image, uint32_t callRva) {
    static const uint8_t pre[] = {0x48, 0x83, 0xEC, 0x38, 0x48, 0x8B, 0x44, 0x24, 0x60, 0x48, 0x89, 0x44,
                                  0x24, 0x20, 0x48, 0x8B, 0x44, 0x24, 0x68, 0x48, 0x89, 0x44, 0x24, 0x28};
    static_assert(sizeof pre == kWrapperCallOffset);
    static const uint8_t post[] = {0x48, 0x83, 0xC4, 0x38, 0xC3};
    std::memcpy(image + callRva - kWrapperCallOffset, pre, sizeof pre);
    writeCall(image, callRva, kDrawRectRva);
    std::memcpy(image + callRva + 5, post, sizeof post);
}

uint8_t* liveImage() {
    auto* image = static_cast<uint8_t*>(
        VirtualAlloc(nullptr, kFakeImageSize, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!image) return nullptr;
    std::memset(image, 0xCC, kFakeImageSize);
    const struct {
        uint32_t rva;
        const void* fn;
    } thunks[] = {
        {kMouseClampRva, reinterpret_cast<const void*>(&gameMouseClamp)},
        {0x1100, reinterpret_cast<const void*>(&gameWindowSize)},
        {0x1200, reinterpret_cast<const void*>(&gameWindowSize)},
        {kDrawRectRva, reinterpret_cast<const void*>(&gameDrawRect)},
        {kUiUpdateRva, reinterpret_cast<const void*>(&gameUiUpdate)},
        {0x1500, reinterpret_cast<const void*>(&gameUiSetWidth)},
        {0x1600, reinterpret_cast<const void*>(&gameUiSetPosition)},
        {0x1700, reinterpret_cast<const void*>(&gameTrue)},
        {0x1800, reinterpret_cast<const void*>(&gameFalse)},
        {0x1900, reinterpret_cast<const void*>(&gameFalse)},
        {kVignetteRva, reinterpret_cast<const void*>(&gameVignetteSetup)},
        {0x1b00, reinterpret_cast<const void*>(&gameIsHd)},
    };
    for (const auto& t : thunks) writeThunk(image, t.rva, t.fn);
    writeSidebarWrapper(image, kLeftCallRva);
    writeSidebarWrapper(image, kRightCallRva);
    void* ui = g_ui;
    void* renderer = g_renderer.data();
    std::memcpy(image + kRootUiRva, &ui, sizeof ui);
    std::memcpy(image + kRendererRva, &renderer, sizeof renderer);
    FlushInstructionCache(GetCurrentProcess(), image, kFakeImageSize);

    std::memset(g_ui, 0, sizeof g_ui);
    field<uint32_t>(g_renderer.data(), kRenderWidth) = 2560;
    field<uint32_t>(g_renderer.data(), kRenderHeight) = 1080;
    field<uint8_t>(g_renderer.data(), kVignetteDirty) = 0;
    void* page = g_page;
    uint8_t* cpu = g_cpu;
    std::memcpy(g_page + 0x20, &cpu, sizeof cpu);
    g_allocator[0] = page;
    void* allocator = g_allocator;
    std::memcpy(g_pass + 0x10, &allocator, sizeof allocator);
    std::memcpy(g_ctx + 0x8, &renderer, sizeof renderer);
    return image;
}

struct Live {
    uint8_t* image = nullptr;
    olp_bindings_t* table = nullptr;
    uint8_t entries[4][16] = {};

    bool open() {
        image = liveImage();
        table = parse(fakeTable());
        if (!image || !table) return false;
        for (int k = 0; k < 4; ++k) std::memcpy(entries[k], image + kHookRvas[k], 16);
        olp::host::prepareAspectHooks(table, image, kFakeImageSize);
        g_be = olp::host::renderAudioAspectBackend();
        return g_be != nullptr;
    }
    bool restored(int k) const { return std::memcmp(entries[k], image + kHookRvas[k], 16) == 0; }
    void close() {
        if (table) olp_bindings_free(table);
        // Retained disabled trampolines still jump into `image` until process exit, so keep the 64 KB stub alive.
        table = nullptr;
        image = nullptr;
    }
    uint64_t mouse(int32_t x, int32_t y) const { return reinterpret_cast<MouseFn>(image + kMouseClampRva)(pack(x, y)); }
    void drawRect(uint32_t entryRva, int32_t x0, int32_t y0, int32_t x1, int32_t y1) const {
        static const float black[4] = {};
        reinterpret_cast<RectFn>(image + entryRva)(x0, y0, x1, y1, black, 0);
    }
    void left() const { drawRect(kLeftCallRva - kWrapperCallOffset, 1, 2, 3, 4); }
    void right() const { drawRect(kRightCallRva - kWrapperCallOffset, 1, 2, 3, 4); }
    void bake() const { reinterpret_cast<UiFn>(image + kUiUpdateRva)(g_ui); }
    float vignette() const {
        field<uint32_t>(g_page, 0x18) = 0;
        reinterpret_cast<VignetteFn>(image + kVignetteRva)(g_ctx, g_pass, nullptr);
        return reinterpret_cast<const float*>(g_cpu)[2];
    }
};

int32_t& uiScreenWidth() { return field<int32_t>(g_ui, kUiScreenWidth); }
int32_t uiWidth() { return field<int32_t>(g_ui, kUiWidth); }
int32_t uiX() { return field<int32_t>(g_ui, kUiPosition); }
uint8_t& vignetteDirty() { return field<uint8_t>(g_renderer.data(), kVignetteDirty); }
bool rectIs(int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    return g_game.rect[0] == x0 && g_game.rect[1] == y0 && g_game.rect[2] == x1 && g_game.rect[3] == y1;
}

// The game clears both requests itself once it re-baked; the test plays that part.
void gameConsumedRequests() {
    vignetteDirty() = 0;
    if (uiScreenWidth() == 0) uiScreenWidth() = g_game.winW;
}

bool pollAsks(bool ui, bool vignette) {
    gameConsumedRequests();
    olp::host::pollAspectRefresh();
    return (uiScreenWidth() == 0) == ui && (vignetteDirty() == 1) == vignette;
}

const ol_aspect_override& wideAspect() {
    static const ol_aspect_override a = aspect(21, 9);
    return a;
}
const ol_aspect_override& eightAspect() {
    static const ol_aspect_override a = aspect(8, 1);
    return a;
}

void bakeBoth(const Live& live, float& vignetteAspect) {
    gameConsumedRequests();
    live.bake();
    vignetteAspect = live.vignette();
}

void testLiveHooks() {
    Live live;
    check(live.open(), "live: executable stub image binds");
    if (!g_be) return live.close();
    check(olp::host::installAspectHooks(), "live: the four hooks install on executable stubs");
    bool patched = true;
    for (int k = 0; k < 4; ++k) patched = patched && !live.restored(k);
    check(patched, "live: every hooked entry is patched");

    float v = 0.0f;
    check(pollAsks(false, false), "stock from the start: poll asks for nothing");
    check(live.mouse(5, 500) == pack(5, 500) && g_game.mouseCalls == 1, "stock: mouse clamp calls through to the game");
    live.left();
    check(g_game.rectCalls == 1 && rectIs(1, 2, 3, 4), "stock: the left sidebar call passes through");
    bakeBoth(live, v);
    check(uiWidth() == 4560 && uiX() == 140 && v == olp::host::kStockAspect, "stock: ui root 4560 at 140, vignette 19:9");

    const ol_aspect_override wide = aspect(21, 9);
    check(g_be->setAspect(&wide, nullptr) == OL_OK, "setAspect 21:9 on installed hooks");
    check(uiScreenWidth() == 2560 && vignetteDirty() == 0, "setAspect writes no game memory");
    check(pollAsks(true, true), "21:9: the UI-thread poll asks the ui root and the vignette to re-bake");
    check(pollAsks(true, true), "21:9: it keeps asking until they re-bake");
    live.bake();
    checkf(uiWidth() == 5040 && uiX() == 20, "21:9: ui root 5040 at 20 (got %d at %d)", uiWidth(), uiX());
    check(pollAsks(false, true), "21:9: after the ui re-bake only the vignette is asked");
    check(live.vignette() == ratio(21, 9), "21:9: the vignette constant carries 21/9");
    check(pollAsks(false, false), "21:9: both re-baked, the poll stops");
    const int mouseCalls = g_game.mouseCalls;
    check(live.mouse(5, 500) == pack(20, 500) && live.mouse(2555, 500) == pack(2540, 500) &&
              g_game.mouseCalls == mouseCalls,
          "21:9: the detour clamps x to [20, 2540]");
    live.left();
    check(rectIs(0, 0, 20, 1080), "21:9: left sidebar is (0, 0, 20, 1080)");
    live.right();
    check(rectIs(2540, 0, 2560, 1080), "21:9: right sidebar is (2540, 0, 2560, 1080)");
    live.drawRect(kDrawRectRva, 7, 8, 9, 10);
    check(rectIs(7, 8, 9, 10), "21:9: a draw_rect from elsewhere passes through");

    const ol_aspect_override eight = aspect(8, 1);
    check(g_be->setAspect(&eight, nullptr) == OL_OK && pollAsks(true, true), "8:1: poll asks for a re-bake");
    bakeBoth(live, v);
    checkf(uiWidth() == 5120 && uiX() == 0 && v == 8.0f, "8:1: ui root 5120 at 0, vignette 8 (got %d at %d, %g)",
           uiWidth(), uiX(), v);
    check(pollAsks(false, false), "8:1: re-baked, the poll stops");
    check(live.mouse(5, 500) == pack(5, 500), "8:1: no mouse clamp");
    const int rects = g_game.rectCalls;
    live.left();
    live.right();
    check(g_game.rectCalls == rects, "8:1: no sidebars are drawn");

    const ol_aspect_override boxed = aspect(21, 9, OL_ASPECT_PILLARBOX);
    check(g_be->setAspect(&boxed, nullptr) == OL_OK && pollAsks(true, true), "21:9 pillarbox: poll asks for a re-bake");
    bakeBoth(live, v);
    checkf(uiWidth() == 4560 && uiX() == 140 && v == ratio(21, 9), "21:9 pillarbox: ui root 4560 at 140, vignette 21/9");
    check(live.mouse(5, 500) == pack(20, 500), "21:9 pillarbox: mouse clamps at 20");
    check(pollAsks(false, false), "21:9 pillarbox: re-baked, the poll stops");

    g_game.duringBake = [] { g_be->setAspect(&wideAspect(), nullptr); };
    check(g_be->setAspect(&eight, nullptr) == OL_OK && pollAsks(true, true), "race: 8:1 asks for a re-bake");
    live.bake();
    check(pollAsks(true, true), "race: 21:9 set during the ui re-bake: the poll asks again");
    live.bake();
    checkf(uiWidth() == 5040 && uiX() == 20, "race: the second ui re-bake lands 21:9 (got %d at %d)", uiWidth(), uiX());
    check(pollAsks(false, true), "race: the ui root is current, the vignette still asked");
    g_game.duringSetup = [] { g_be->setAspect(&eightAspect(), nullptr); };
    live.vignette();
    check(pollAsks(true, true), "race: 8:1 set during the vignette setup: both are asked again");
    bakeBoth(live, v);
    check(uiWidth() == 5120 && v == 8.0f && pollAsks(false, false), "race: after one more re-bake the poll stops");

    check(g_be->setAspect(nullptr, nullptr) == OL_OK && pollAsks(true, true), "stock again: poll asks for a re-bake");
    bakeBoth(live, v);
    check(uiWidth() == 4560 && uiX() == 140 && v == olp::host::kStockAspect, "stock again: game layout and 19:9 vignette");
    check(pollAsks(false, false), "stock again: the stock re-bake counts, the poll stops");

    olp::host::removeAspectHooks();
    bool restored = true;
    for (int k = 0; k < 4; ++k) restored = restored && live.restored(k);
    check(restored, "live: removeAspectHooks restores every entry byte for byte");
    const int before = g_game.mouseCalls;
    check(live.mouse(2555, 500) == pack(2555, 500) && g_game.mouseCalls == before + 1, "live: after removal the game runs alone");
    check(pollAsks(false, false), "live: after removal the poll writes nothing");
    uint32_t checked = 0, restoredSites = 0;
    olp::host::verifyAspectSites(checked, restoredSites);
    check(checked == 4 && restoredSites == 4, "live: verifyAspectSites reports 4/4");
    live.close();
}

void testInstallFailure() {
    Live live;
    check(live.open(), "install failure: executable stub image binds");
    if (!g_be) return live.close();
    ol_render_audio_core_hooks hooks{};
    hooks.structSize = OL_RENDER_AUDIO_CORE_HOOKS_V1_SIZE;
    hooks.renderModeChanged = &onModeChanged;
    int coreContext = 0;
    check(g_be->bindCore(&hooks, &coreContext, &coreContext) == OL_OK, "install failure: bindCore with a userData");
    const ol_aspect_override wide = aspect(21, 9);
    check(g_be->setAspect(&wide, &coreContext) == OL_OK, "install failure: 21:9 accepted before the install");
    const int changes = g_modeChanges;
    DWORD old = 0;
    check(VirtualProtect(live.image + kVignetteRva, 0x1000, PAGE_READWRITE, &old) != 0, "vignette_setup made non-executable");
    const int errors = g_errorLogs;
    check(!olp::host::installAspectHooks(), "install failure: installAspectHooks fails");
    check(g_errorLogs > errors, "install failure: the failure is logged as an error");
    check(live.restored(0) && live.restored(1) && live.restored(2), "install failure: the three installed hooks are rolled back byte for byte");
    check(!olp::host::currentAspect().active, "install failure: the accepted aspect drops to stock");
    check(g_modeChanges == changes + 1 && g_modeContext == &coreContext, "install failure: the core is told the mode changed");
    check(g_be->setAspect(&wide, &coreContext) == OL_ERR_UNAVAILABLE, "install failure: setAspect 21:9 is unavailable");
    check(g_be->setAspect(nullptr, &coreContext) == OL_OK, "install failure: setAspect(null) still succeeds");
    check(!olp::host::installAspectHooks(), "install failure: no second attempt");
    check(live.mouse(2555, 500) == pack(2555, 500), "install failure: the game runs alone");
    uiScreenWidth() = 1234;
    olp::host::pollAspectRefresh();
    check(uiScreenWidth() == 1234 && vignetteDirty() == 0, "install failure: the poll writes nothing");
    olp::host::removeAspectHooks();
    VirtualProtect(live.image + kVignetteRva, 0x1000, old, &old);
    uint32_t checked = 0, restored = 0;
    olp::host::verifyAspectSites(checked, restored);
    check(checked == 4 && restored == 4, "install failure: verifyAspectSites reports 4/4");
    live.close();
}

struct Worker {
    const Live* live;
    uint64_t result = 0;
};

DWORD WINAPI mouseWorker(void* p) {
    auto* w = static_cast<Worker*>(p);
    w->result = w->live->mouse(2555, 500);
    return 0;
}

DWORD WINAPI removeWorker(void*) {
    olp::host::removeAspectHooks();
    return 0;
}

void testConcurrentRemoval() {
    Live live;
    check(live.open(), "drain: executable stub image binds");
    if (!g_be) return live.close();
    check(olp::host::installAspectHooks(), "drain: hooks install");
    const ol_aspect_override wide = aspect(21, 9);
    check(g_be->setAspect(&wide, nullptr) == OL_OK, "drain: 21:9 active");
    g_game.hdEntered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_game.hdRelease = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_game.blockHd.store(true);
    Worker worker{&live};
    HANDLE mouse = CreateThread(nullptr, 0, &mouseWorker, &worker, 0, nullptr);
    check(WaitForSingleObject(g_game.hdEntered, 5000) == WAIT_OBJECT_0, "drain: a worker is held inside the mouse_clamp detour");
    HANDLE remover = CreateThread(nullptr, 0, &removeWorker, nullptr, 0, nullptr);
    check(WaitForSingleObject(remover, 300) == WAIT_TIMEOUT, "drain: removeAspectHooks waits for the detour");
    bool restored = true;
    for (int k = 0; k < 4; ++k) restored = restored && live.restored(k);
    check(restored, "drain: the entries are already restored while it waits");
    const int before = g_game.mouseCalls;
    check(live.mouse(5, 500) == pack(5, 500) && g_game.mouseCalls == before + 1, "drain: a new call skips the detour");
    SetEvent(g_game.hdRelease);
    check(WaitForSingleObject(mouse, 5000) == WAIT_OBJECT_0 && worker.result == pack(2555, 500),
          "drain: the worker calls through the kept trampoline and returns");
    check(WaitForSingleObject(remover, 5000) == WAIT_OBJECT_0, "drain: removeAspectHooks finishes once drained");
    uint32_t checked = 0, restoredSites = 0;
    olp::host::verifyAspectSites(checked, restoredSites);
    check(checked == 4 && restoredSites == 4, "drain: verifyAspectSites reports 4/4");
    // Simulate a thread that jumped into the detour before DisableHostInlineHook, was descheduled before InFlight++,
    // and resumes only after both removeAspectHooks() and verifyAspectSites() have completed.
    const int beforeLate = g_game.mouseCalls;
    check(olp::host::invokeMouseClampDetourForTest(pack(2555, 500)) == pack(2555, 500) &&
              g_game.mouseCalls == beforeLate + 1,
          "drain: a pre-counter late-resuming detour calls through the retained trampoline safely");
    // Re-preparing and re-installing on the same address re-enables the retained trampolines cleanly.
    olp::host::prepareAspectHooks(live.table, live.image, kFakeImageSize);
    check(olp::host::installAspectHooks(), "drain: same-address re-install re-enables retained trampolines");
    olp::host::removeAspectHooks();
    checked = restoredSites = 0;
    olp::host::verifyAspectSites(checked, restoredSites);
    check(checked == 4 && restoredSites == 4, "drain: re-enabled hooks disable and verify 4/4");
    for (HANDLE h : {mouse, remover, g_game.hdEntered, g_game.hdRelease}) CloseHandle(h);
    g_game.hdEntered = g_game.hdRelease = nullptr;
    live.close();
}

}  // namespace

namespace olp::host {
void logf(int32_t level, const char* fmt, ...) noexcept {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (level >= OL_LOG_ERROR) ++g_errorLogs;
    std::printf("     log[%d] %s\n", level, line);
}
}  // namespace olp::host

int main(int argc, char** argv) {
    testEffectiveAspect();
    testValidate();
    testSidebars();
    testMouseClamp();
    testUiLayout();
    testUnavailable();
    testBackend();
    testLiveHooks();
    testInstallFailure();
    testConcurrentRemoval();
    if (argc > 1) testRealTable(argv[1]);
    std::printf("%s: %d failure(s)\n", g_failures ? "FAIL" : "PASS", g_failures);
    return g_failures ? 1 : 0;
}
