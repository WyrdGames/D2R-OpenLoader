// Contract test: the host wire as service families see it, GameSymbols over HostServices and the CoreEventHub fan-out.
#include <openloader/core/core_event_hub.h>
#include <openloader/core/game_symbols.h>

#include <cstdio>
#include <cstring>
#include <string>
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
}

struct Case {
    const char* name;
    void (*run)();
};

const Case kCases[] = {
    {"game_symbols", test_game_symbols},
    {"event_hub_fan_out", test_event_hub_fan_out},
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
