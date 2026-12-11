// Contract test: the layout of the host-attach structs that carry game symbols and game events, and their growth rule.
#include <openloader_internal/attach_contract.h>

#include <cstdio>
#include <cstring>
#include <type_traits>

static int g_failures = 0;

#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::fprintf(stderr, "%s(%d): FAIL: %s\n", __FILE__, __LINE__, #cond);  \
            ++g_failures;                                                           \
        }                                                                           \
    } while (0)

namespace {

using openloader::internal::clearCallbacks;
using openloader::internal::snapshotServices;
using openloader::internal::writeCallbacks;

static_assert(sizeof(void*) == 8);

static_assert(OL_HOST_SERVICES_V1_SIZE == 40);
static_assert(offsetof(ol_host_services, resolveGameSymbol) == 40);
static_assert(sizeof(ol_host_services) == 48);

static_assert(OL_CORE_CALLBACKS_V1_SIZE == 48);
static_assert(offsetof(ol_core_callbacks, onOverlayFrame) == 48);
static_assert(offsetof(ol_core_callbacks, onKeyEvent) == 56);
static_assert(offsetof(ol_core_callbacks, onUiMessage) == 64);
static_assert(offsetof(ol_core_callbacks, onItemGridEvent) == 72);
static_assert(offsetof(ol_core_callbacks, onPluginPacket) == 80);
static_assert(offsetof(ol_core_callbacks, onSavedPageLoadBegin) == 88);
static_assert(offsetof(ol_core_callbacks, onSavedPagePlace) == 96);
static_assert(offsetof(ol_core_callbacks, onSavedPageLoadEnd) == 104);
static_assert(offsetof(ol_core_callbacks, onNativePageGridDimensions) == 112);
static_assert(offsetof(ol_core_callbacks, readPluginResource) == 120);
static_assert(sizeof(ol_core_callbacks) == 128);

static_assert(offsetof(ol_item_grid_event, structSize) == 0);
static_assert(offsetof(ol_item_grid_event, flags) == 4);
static_assert(offsetof(ol_item_grid_event, player) == 8);
static_assert(offsetof(ol_item_grid_event, item) == 16);
static_assert(offsetof(ol_item_grid_event, action) == 24);
static_assert(offsetof(ol_item_grid_event, inputSource) == 28);
static_assert(offsetof(ol_item_grid_event, modifiers) == 32);
static_assert(offsetof(ol_item_grid_event, container) == 36);
static_assert(offsetof(ol_item_grid_event, inventoryPage) == 40);
static_assert(offsetof(ol_item_grid_event, cellX) == 44);
static_assert(offsetof(ol_item_grid_event, cellY) == 48);
static_assert(OL_ITEM_GRID_EVENT_V1_SIZE == 52);
static_assert(sizeof(ol_item_grid_event) == 56);

static_assert(OL_SYM_FN == 1 && OL_SYM_FIELD == 2 && OL_SYM_CONST == 3 && OL_SYM_VAR == 4);
static_assert(OL_SYM_OK == 0 && OL_SYM_NOT_FOUND == 1 && OL_SYM_BAD_ARGS == 2);

static_assert(std::is_nothrow_invocable_r_v<void, ol_overlay_frame_cb>);
static_assert(std::is_nothrow_invocable_r_v<int32_t, ol_key_event_cb, uint32_t, uint32_t>);
static_assert(std::is_nothrow_invocable_r_v<int32_t, ol_ui_message_cb, void*>);
static_assert(std::is_nothrow_invocable_r_v<int32_t, ol_item_grid_event_cb, const ol_item_grid_event*>);
static_assert(std::is_nothrow_invocable_r_v<void, ol_plugin_packet_cb, uint32_t, const uint8_t*, size_t>);
static_assert(std::is_nothrow_invocable_r_v<void*, ol_saved_page_load_begin_cb, void*, void*>);
static_assert(std::is_nothrow_invocable_r_v<int32_t, ol_saved_page_place_cb, void*, void*, void*, void**, void**>);
static_assert(std::is_nothrow_invocable_r_v<int32_t, ol_saved_page_load_end_cb, void*, int32_t>);
static_assert(std::is_nothrow_invocable_r_v<int32_t, ol_native_page_grid_dimensions_cb, uint32_t*, uint32_t*>);
static_assert(std::is_nothrow_invocable_r_v<int32_t, ol_read_plugin_resource_cb, const char*, void*, size_t, size_t*>);

int32_t resolveNothing(const char*, uint32_t, uint64_t*, void*) { return OL_SYM_NOT_FOUND; }

ol_core_callbacks everyCallback() {
    ol_core_callbacks core{};
    core.onShutdown = []() noexcept {};
    core.onOverlayFrame = []() noexcept {};
    core.onKeyEvent = [](uint32_t, uint32_t) noexcept -> int32_t { return 0; };
    core.onUiMessage = [](void*) noexcept -> int32_t { return 0; };
    core.onItemGridEvent = [](const ol_item_grid_event*) noexcept -> int32_t { return 0; };
    core.onPluginPacket = [](uint32_t, const uint8_t*, size_t) noexcept {};
    core.onSavedPageLoadBegin = [](void*, void*) noexcept -> void* { return nullptr; };
    core.onSavedPagePlace = [](void*, void*, void*, void**, void**) noexcept -> int32_t { return 0; };
    core.onSavedPageLoadEnd = [](void*, int32_t) noexcept -> int32_t { return 0; };
    core.onNativePageGridDimensions = [](uint32_t*, uint32_t*) noexcept -> int32_t { return 0; };
    core.readPluginResource = [](const char*, void*, size_t, size_t*) noexcept -> int32_t { return OL_OK; };
    return core;
}

void test_resolver_needs_struct_size() {
    ol_host_services host{};
    host.resolveGameSymbol = &resolveNothing;
    host.structSize = sizeof(host);
    CHECK(snapshotServices(host).resolveGameSymbol == &resolveNothing);
    host.structSize = OL_HOST_SERVICES_V1_SIZE;
    CHECK(snapshotServices(host).resolveGameSymbol == nullptr);
    CHECK(snapshotServices(host).structSize == OL_HOST_SERVICES_V1_SIZE);
    host.structSize = sizeof(host) - 1;
    CHECK(snapshotServices(host).resolveGameSymbol == nullptr);
}

void test_older_host_keeps_its_tail() {
    ol_core_callbacks out;
    std::memset(&out, 0xAB, sizeof(out));
    out.structSize = OL_CORE_CALLBACKS_V1_SIZE;
    writeCallbacks(out, everyCallback());
    CHECK(out.structSize == OL_CORE_CALLBACKS_V1_SIZE);
    CHECK(!OL_STRUCT_HAS_FIELD(&out, ol_core_callbacks, onOverlayFrame));
    unsigned char bytes[sizeof(out)];
    std::memcpy(bytes, &out, sizeof(out));
    for (size_t i = OL_CORE_CALLBACKS_V1_SIZE; i < sizeof(out); ++i) {
        CHECK(bytes[i] == 0xAB);
    }
}

void test_newer_host_gets_every_event() {
    const ol_core_callbacks core = everyCallback();
    ol_core_callbacks out{};
    out.structSize = sizeof(out);
    writeCallbacks(out, core);
    CHECK(out.structSize == sizeof(out));
    CHECK(OL_STRUCT_HAS_FIELD(&out, ol_core_callbacks, onPluginPacket));
    CHECK(OL_STRUCT_HAS_FIELD(&out, ol_core_callbacks, onNativePageGridDimensions));
    CHECK(OL_STRUCT_HAS_FIELD(&out, ol_core_callbacks, readPluginResource));
    CHECK(out.onOverlayFrame == core.onOverlayFrame && out.onKeyEvent == core.onKeyEvent);
    CHECK(out.onUiMessage == core.onUiMessage && out.onItemGridEvent == core.onItemGridEvent);
    CHECK(out.onPluginPacket == core.onPluginPacket);
    CHECK(out.onSavedPageLoadBegin == core.onSavedPageLoadBegin && out.onSavedPagePlace == core.onSavedPagePlace);
    CHECK(out.onSavedPageLoadEnd == core.onSavedPageLoadEnd && out.onNativePageGridDimensions == core.onNativePageGridDimensions);
    CHECK(out.readPluginResource == core.readPluginResource);
    clearCallbacks(&out);
    CHECK(out.onOverlayFrame == nullptr && out.onKeyEvent == nullptr && out.onUiMessage == nullptr);
    CHECK(out.onItemGridEvent == nullptr && out.onPluginPacket == nullptr);
    CHECK(out.onSavedPageLoadBegin == nullptr && out.onSavedPagePlace == nullptr);
    CHECK(out.onSavedPageLoadEnd == nullptr && out.onNativePageGridDimensions == nullptr);
    CHECK(out.readPluginResource == nullptr);
}

struct Case {
    const char* name;
    void (*run)();
};

const Case kCases[] = {
    {"resolver_needs_struct_size", test_resolver_needs_struct_size},
    {"older_host_keeps_its_tail", test_older_host_keeps_its_tail},
    {"newer_host_gets_every_event", test_newer_host_gets_every_event},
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
