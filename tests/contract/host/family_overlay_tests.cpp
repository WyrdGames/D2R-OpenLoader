// Contract test: the overlay family over a fake symbol table and a fake game ImGui.
#include "frontend_test.h"
#include "seam_fakes.h"

#include <openloader/core/core_event_hub.h>
#include <openloader/core/game_symbols.h>
#include <openloader/core/host_session.h>
#include <openloader/core/service_family.h>
#include <openloader/frontend/overlay.h>
#include <openloader/gamedata/gamedata.h>

#include <cstddef>
#include <cstring>
#include <format>
#include <string>
#include <vector>

using namespace openloader;
using openloader::frontend::OverlayVec2;
using openloader::frontend::test::FakeOwner;
using openloader::frontend::test::Host;
using internal::compat::QueryResult;

namespace {

struct FakeImGuiContext {
	int         unrelated;
	OverlayVec2 displaySize;
	float       deltaTime;
};

FakeImGuiContext         g_context {0, {1280.0f, 720.0f}, 0.016f};
void*                    g_contextVar = &g_context;
std::vector<std::string> g_calls;
int                      g_drawList = 0;

float GetFontSize() { return 16.0f; }
void  SetNextWindowPos(const OverlayVec2*, int, const OverlayVec2*) {}
void  SetNextWindowSize(const OverlayVec2* size, int) { g_calls.push_back(std::format("size {},{}", size->x, size->y)); }
bool  Begin(const char*, bool*, int) { return true; }
void  End() { g_calls.push_back("end"); }
void* GetWindowDrawList() { return &g_drawList; }

OverlayVec2* CalcTextSize(OverlayVec2* out, const char* begin, const char* end, bool, float) {
	*out = {static_cast<float>(end - begin) * 7.0f, 16.0f};
	return out;
}
void AddLine(void*, const OverlayVec2* a, const OverlayVec2* b, uint32_t color, float thickness) {
	g_calls.push_back(std::format("line {},{} {},{} {:08x} {}", a->x, a->y, b->x, b->y, color, thickness));
}
void AddRect(void*, const OverlayVec2* a, const OverlayVec2* b, uint32_t color, float rounding, int flags, float thickness) {
	g_calls.push_back(std::format("rect {},{} {},{} {:08x} {} {} {}", a->x, a->y, b->x, b->y, color, rounding, flags, thickness));
}
void AddRectFilled(void*, const OverlayVec2* a, const OverlayVec2* b, uint32_t color, float rounding, int flags) {
	g_calls.push_back(std::format("fill {},{} {},{} {:08x} {} {}", a->x, a->y, b->x, b->y, color, rounding, flags));
}
void AddText(void* list, const void*, float size, const OverlayVec2* pos, uint32_t color, const char* begin, const char* end,
             float, const void*) {
	g_calls.push_back(std::format("text {} {} {},{} {:08x} {}", list == &g_drawList, size, pos->x, pos->y, color,
	                              std::string(begin, end)));
}
void PushClipRect(void*, const OverlayVec2* a, const OverlayVec2* b, bool intersect) {
	g_calls.push_back(std::format("push {},{} {},{} {}", a->x, a->y, b->x, b->y, intersect));
}
void PopClipRect(void*) { g_calls.push_back("pop"); }

struct Symbol {
	const char*      name;
	ol_symbol_kind_t kind;
	uint64_t         value;
};

template <class F>
Symbol Function(const char* name, F* function) {
	return {name, OL_SYM_FN, reinterpret_cast<uintptr_t>(function)};
}

std::vector<Symbol> AllSymbols() {
	return {
		{"game.var.imgui_context", OL_SYM_VAR, reinterpret_cast<uintptr_t>(&g_contextVar)},
		{"game.field.imgui_context.display_size", OL_SYM_FIELD, offsetof(FakeImGuiContext, displaySize)},
		{"game.field.imgui_context.delta_time", OL_SYM_FIELD, offsetof(FakeImGuiContext, deltaTime)},
		Function("game.fn.imgui_get_font_size", &GetFontSize),
		Function("game.fn.imgui_set_next_window_pos", &SetNextWindowPos),
		Function("game.fn.imgui_set_next_window_size", &SetNextWindowSize),
		Function("game.fn.imgui_begin", &Begin),
		Function("game.fn.imgui_end", &End),
		Function("game.fn.imgui_get_window_draw_list", &GetWindowDrawList),
		Function("game.fn.imgui_calc_text_size", &CalcTextSize),
		Function("game.fn.imgui_draw_list_add_line", &AddLine),
		Function("game.fn.imgui_draw_list_add_rect", &AddRect),
		Function("game.fn.imgui_draw_list_add_rect_filled", &AddRectFilled),
		Function("game.fn.imgui_draw_list_add_text", &AddText),
		Function("game.fn.imgui_draw_list_push_clip_rect", &PushClipRect),
		Function("game.fn.imgui_draw_list_pop_clip_rect", &PopClipRect),
	};
}

class SymbolHost final : public internal::HostServices {
public:
	std::vector<Symbol>      symbols = AllSymbols();
	internal::AttachSnapshot snapshot;

	const internal::AttachSnapshot& attach() const noexcept override { return snapshot; }
	bool hasLogSink() const noexcept override { return false; }
	bool hasPostToGameThread() const noexcept override { return false; }
	bool hasVfsRead() const noexcept override { return false; }
	bool hasGameSymbols() const noexcept override { return true; }
	void log(ol_log_level_t, const char*, const char*) noexcept override {}
	int32_t postToGameThread(ol_task_fn, void*) noexcept override { return OL_ERR_UNAVAILABLE; }
	int32_t vfsRead(const char*, void*, size_t, size_t*) noexcept override { return OL_ERR_UNAVAILABLE; }
	int32_t resolveGameSymbol(const char* name, ol_symbol_kind_t kind, uint64_t* outValue) noexcept override {
		for (const Symbol& symbol : symbols) {
			if (symbol.kind == kind && std::strcmp(symbol.name, name) == 0) {
				*outValue = symbol.value;
				return OL_SYM_OK;
			}
		}
		return OL_SYM_NOT_FOUND;
	}
};

struct Rig {
	Host                core;
	core::ServiceTables tables;
	core::CoreEventHub  events;
	SymbolHost          host;
	core::GameSymbols   symbols {host};
	gamedata::GameData  gamedata;
	fake::ThreadQueues  queues;
	fake::LifecycleHub  hub;

	Rig() { tables.Bind(core.core.get()); }

	std::unique_ptr<core::ServiceFamily> Create() {
		core::ServiceFamilyContext context {*core.core, tables, gamedata, &symbols, &events, core.log, host, queues, hub};
		return core::CreateOverlayFamily(context);
	}

	QueryResult Query(const FakeOwner& owner, const void** table) {
		return tables.query(&owner.context, static_cast<uint32_t>(D2RL::ServiceId::Overlay), 1, table);
	}
};

void __cdecl DrawEverything(const D2RL::PluginContext* context, const D2RL::Overlay::Frame* frame, void* userData) noexcept {
	const auto* overlay = static_cast<const D2RL::OverlayService*>(userData);
	const auto  canvas  = frame->canvas;
	D2RL::Overlay::LineRequest line {D2RL::Overlay::LineRequestSize, 0, canvas, {1, 2}, {3, 4}, {1, 0, 0, 1}, 2.0f, 0};
	D2RL::Overlay::RectangleRequest rect {D2RL::Overlay::RectangleRequestSize, 0, canvas, {1, 2, 3, 4}, {0, 1, 0, 1}, 5.0f, 6.0f};
	D2RL::Overlay::FilledRectangleRequest fill {D2RL::Overlay::FilledRectangleRequestSize, 0, canvas, {1, 2, 3, 4},
	                                            {0, 0, 1, 1}, 2.0f, 0};
	D2RL::Overlay::TextRequest text {D2RL::Overlay::TextRequestSize, 0, canvas, {5, 6}, {1, 1, 1, 1}, 0.0f, 0, "hello", 5, 0};
	D2RL::Overlay::MeasureTextRequest measure {D2RL::Overlay::MeasureTextRequestSize, 0, canvas, 32.0f, 0, "hello", 5, 0};
	D2RL::Overlay::TextMetrics        size {D2RL::Overlay::TextMetricsSize};
	D2RL::Overlay::ClipRequest        clip {D2RL::Overlay::ClipRequestSize, 0, canvas, {7, 8, 9, 10}};
	overlay->drawLine(context, &line);
	overlay->drawRectangle(context, &rect);
	overlay->drawFilledRectangle(context, &fill);
	overlay->drawText(context, &text);
	if (overlay->measureText(context, &measure, &size) == D2RL::Overlay::Result::Success) {
		g_calls.push_back(std::format("measured {},{}", size.width, size.height));
	}
	overlay->pushClip(context, &clip);
	overlay->popClip(context, canvas);
}

}

FRONTEND_TEST(family_overlay_missing_symbol) {
	for (size_t absent = 0; absent < AllSymbols().size(); ++absent) {
		Rig               rig;
		const std::string name = rig.host.symbols[absent].name;
		rig.host.symbols.erase(rig.host.symbols.begin() + static_cast<std::ptrdiff_t>(absent));
		CHECK(rig.Create() == nullptr);
		CHECK_EQ(rig.core.log.Lines().size(), size_t {1});
		CHECK(rig.core.log.Contains(name + " is not bound"));
		FakeOwner   owner(*rig.core.core, "overlay.query");
		const void* table = nullptr;
		CHECK(rig.Query(owner, &table) == QueryResult::Unavailable);
		CHECK(table == nullptr);
	}
}

FRONTEND_TEST(family_overlay_frame_reaches_game) {
	Rig  rig;
	auto family = rig.Create();
	CHECK(family != nullptr);
	FakeOwner   owner(*rig.core.core, "overlay.draw", false);
	const void* table = nullptr;
	CHECK(rig.Query(owner, &table) == QueryResult::Success);
	const auto* overlay = static_cast<const D2RL::OverlayService*>(table);
	D2RL::Overlay::CallbackRegistration registration {D2RL::Overlay::CallbackRegistrationSize, 0,
	                                                  D2RL::Overlay::Phase::AfterGameUi, 0, DrawEverything,
	                                                  const_cast<void*>(table)};
	D2RL::Overlay::CallbackHandle handle = 0;
	CHECK(overlay->registerFrameCallback(&owner.context, &registration, &handle) == D2RL::Overlay::Result::Success);
	CHECK(rig.core.core->Owners().Publish(owner.key));

	g_calls.clear();
	rig.events.onOverlayFrame();
	const std::vector<std::string> expected {
		"size 1280,720",
		"push 0,0 1280,720 false",
		"line 1,2 3,4 ff0000ff 2",
		"rect 1,2 3,4 ff00ff00 5 0 6",
		"fill 1,2 3,4 ffff0000 2 0",
		"text true 16 5,6 ffffffff hello",
		"measured 70,32",
		"push 7,8 9,10 true",
		"pop",
		"pop",
		"end",
	};
	CHECK(g_calls == expected);
	D2RL::Overlay::Metrics metrics {D2RL::Overlay::MetricsSize};
	CHECK(overlay->getMetrics(&owner.context, &metrics) == D2RL::Overlay::Result::Success);
	CHECK(metrics.screenWidth == 1280.0f && metrics.screenHeight == 720.0f && metrics.deltaTimeSeconds == 0.016f);

	family.reset();
	g_calls.clear();
	rig.events.onOverlayFrame();
	CHECK(g_calls.empty());
	CHECK(rig.Query(owner, &table) == QueryResult::Unavailable);
}
