#include "overlay_game.h"

#include <openloader/core/game_symbols.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace openloader::core {

namespace {

using frontend::OverlayFrameInputs;
using frontend::OverlayVec2;

struct ImGuiApi {
	void**    context     = nullptr;
	uintptr_t displaySize = 0;
	uintptr_t deltaTime   = 0;

	float (*getFontSize)()                                                                   = nullptr;
	void (*setNextWindowPos)(const OverlayVec2* pos, int cond, const OverlayVec2* pivot)     = nullptr;
	void (*setNextWindowSize)(const OverlayVec2* size, int cond)                             = nullptr;
	bool (*begin)(const char* name, bool* open, int flags)                                   = nullptr;
	void (*end)()                                                                            = nullptr;
	void* (*getWindowDrawList)()                                                             = nullptr;
	OverlayVec2* (*calcTextSize)(OverlayVec2* out, const char* begin, const char* end, bool hideAfterHashes,
	                             float wrapWidth)                                            = nullptr;
	void (*addLine)(void* list, const OverlayVec2* a, const OverlayVec2* b, uint32_t color, float thickness) = nullptr;
	void (*addRect)(void* list, const OverlayVec2* min, const OverlayVec2* max, uint32_t color, float rounding, int flags,
	                float thickness)                                                         = nullptr;
	void (*addRectFilled)(void* list, const OverlayVec2* min, const OverlayVec2* max, uint32_t color, float rounding,
	                      int flags)                                                         = nullptr;
	void (*addText)(void* list, const void* font, float size, const OverlayVec2* pos, uint32_t color, const char* begin,
	                const char* end, float wrapWidth, const void* clipRect)                  = nullptr;
	void (*pushClipRect)(void* list, const OverlayVec2* min, const OverlayVec2* max, bool intersect) = nullptr;
	void (*popClipRect)(void* list)                                                          = nullptr;
};

// Records the first name the host does not bind; later lookups are skipped.
class Binder {
public:
	explicit Binder(const GameSymbols& symbols) noexcept : symbols_(symbols) {}

	template <class F>
	void Fn(const char* name, F& out) noexcept {
		if (missing_ == nullptr && (out = symbols_.Fn<F>(name)) == nullptr) {
			missing_ = name;
		}
	}

	void Var(const char* name, void**& out) noexcept {
		if (missing_ == nullptr && (out = static_cast<void**>(symbols_.Var(name))) == nullptr) {
			missing_ = name;
		}
	}

	void Field(const char* name, uintptr_t& out) noexcept {
		if (missing_ != nullptr) {
			return;
		}
		if (const auto value = symbols_.Field(name)) {
			out = *value;
		} else {
			missing_ = name;
		}
	}

	[[nodiscard]] const char* Missing() const noexcept { return missing_; }

private:
	const GameSymbols& symbols_;
	const char*        missing_ = nullptr;
};

constexpr const char* WindowName = "##D2RLoaderPluginOverlay";
constexpr int         CondAlways = 1;
// ImGuiWindowFlags: no decoration, background, saved settings, mouse or nav input, focus or reordering.
constexpr int WindowFlags = 1 << 0 | 1 << 1 | 1 << 2 | 1 << 3 | 1 << 4 | 1 << 5 | 1 << 7 | 1 << 8 | 1 << 9 | 1 << 12 |
                            1 << 13 | 1 << 18 | 1 << 19;

class ImGuiOverlayGame final : public frontend::OverlayGame {
public:
	explicit ImGuiOverlayGame(const ImGuiApi& api) noexcept : api_(api) {}

	bool ReadFrameInputs(OverlayFrameInputs& inputs) noexcept override {
		const auto* context = static_cast<const std::byte*>(*api_.context);
		if (context == nullptr) {
			return false;
		}
		OverlayVec2 display;
		std::memcpy(&display, context + api_.displaySize, sizeof(display));
		std::memcpy(&inputs.deltaTime, context + api_.deltaTime, sizeof(inputs.deltaTime));
		inputs.displayWidth  = display.x;
		inputs.displayHeight = display.y;
		inputs.fontSize      = api_.getFontSize();
		return true;
	}

	void* BeginOverlayWindow(float width, float height) noexcept override {
		const OverlayVec2 origin {0.0f, 0.0f};
		const OverlayVec2 size {width, height};
		api_.setNextWindowPos(&origin, CondAlways, &origin);
		api_.setNextWindowSize(&size, CondAlways);
		return api_.begin(WindowName, nullptr, WindowFlags) ? api_.getWindowDrawList() : nullptr;
	}

	void EndOverlayWindow() noexcept override { api_.end(); }

	void AddLine(void* drawList, OverlayVec2 start, OverlayVec2 end, uint32_t color, float thickness) noexcept override {
		api_.addLine(drawList, &start, &end, color, thickness);
	}

	void AddRect(void* drawList, OverlayVec2 min, OverlayVec2 max, uint32_t color, float rounding,
	             float thickness) noexcept override {
		api_.addRect(drawList, &min, &max, color, rounding, 0, thickness);
	}

	void AddRectFilled(void* drawList, OverlayVec2 min, OverlayVec2 max, uint32_t color, float rounding) noexcept override {
		api_.addRectFilled(drawList, &min, &max, color, rounding, 0);
	}

	void AddText(void* drawList, float size, OverlayVec2 position, uint32_t color, const char* begin,
	             const char* end) noexcept override {
		api_.addText(drawList, nullptr, size, &position, color, begin, end, 0.0f, nullptr);
	}

	OverlayVec2 CalcTextSize(const char* begin, const char* end) noexcept override {
		OverlayVec2 size {};
		api_.calcTextSize(&size, begin, end, false, -1.0f);
		return size;
	}

	void PushClipRect(void* drawList, OverlayVec2 min, OverlayVec2 max, bool intersect) noexcept override {
		api_.pushClipRect(drawList, &min, &max, intersect);
	}

	void PopClipRect(void* drawList) noexcept override { api_.popClipRect(drawList); }

private:
	const ImGuiApi api_;
};

}

std::unique_ptr<frontend::OverlayGame> CreateOverlayGame(const GameSymbols& symbols, const char*& missing) {
	ImGuiApi api;
	Binder   bind(symbols);
	bind.Var("game.var.imgui_context", api.context);
	bind.Field("game.field.imgui_context.display_size", api.displaySize);
	bind.Field("game.field.imgui_context.delta_time", api.deltaTime);
	bind.Fn("game.fn.imgui_get_font_size", api.getFontSize);
	bind.Fn("game.fn.imgui_set_next_window_pos", api.setNextWindowPos);
	bind.Fn("game.fn.imgui_set_next_window_size", api.setNextWindowSize);
	bind.Fn("game.fn.imgui_begin", api.begin);
	bind.Fn("game.fn.imgui_end", api.end);
	bind.Fn("game.fn.imgui_get_window_draw_list", api.getWindowDrawList);
	bind.Fn("game.fn.imgui_calc_text_size", api.calcTextSize);
	bind.Fn("game.fn.imgui_draw_list_add_line", api.addLine);
	bind.Fn("game.fn.imgui_draw_list_add_rect", api.addRect);
	bind.Fn("game.fn.imgui_draw_list_add_rect_filled", api.addRectFilled);
	bind.Fn("game.fn.imgui_draw_list_add_text", api.addText);
	bind.Fn("game.fn.imgui_draw_list_push_clip_rect", api.pushClipRect);
	bind.Fn("game.fn.imgui_draw_list_pop_clip_rect", api.popClipRect);
	missing = bind.Missing();
	if (missing != nullptr) {
		return nullptr;
	}
	return std::make_unique<ImGuiOverlayGame>(api);
}

}
