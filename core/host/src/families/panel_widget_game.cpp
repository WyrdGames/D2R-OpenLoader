// Game adapters for the Panel (4) and Widget (12) services. Every game address, field offset and layout size
// comes from a name the host binds; a name it does not bind leaves the whole service off.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "panel_widget_game.h"

#include <openloader/core/native_ui_helpers.h>
#include <openloader/runtime/resource_service.h>

#include <climits>
#include <cstring>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::core {

void UiThreadMark::Capture() noexcept {
	thread_.store(GetCurrentThreadId(), std::memory_order_release);
}

bool UiThreadMark::IsCurrent() const noexcept {
	const uint32_t captured = thread_.load(std::memory_order_acquire);
	return captured != 0 && captured == GetCurrentThreadId();
}

namespace {

constexpr size_t MaxLayoutSize = 0x1000;
constexpr size_t MaxChildren   = 0x400;

using FindPanelFn = void* (*)(void* root, const char* name);
using FindChildFn = void* (*)(void* widget, const char* name);
using InputTypeFn = void* (*)();
using RefreshFn   = void (*)(void* widget, uint32_t arg);
using SetSizeFn   = void (*)(void* widget, const int32_t* size);
using SetPageFn   = void (*)(void* widget, const void* page);
using TypeOfFn    = void* (*)(void* widget);
using SetFlagFn   = void (*)(void* widget, bool value);

// Resolves names and remembers the first one the host does not bind.
class Binder {
public:
	explicit Binder(const GameSymbols& symbols) noexcept : symbols_(symbols) {}

	template <class F>
	F Fn(const char* name) noexcept {
		const F fn = symbols_.Fn<F>(name);
		Note(fn != nullptr, name);
		return fn;
	}

	void* Var(const char* name) noexcept {
		void* var = symbols_.Var(name);
		Note(var != nullptr, name);
		return var;
	}

	size_t Field(const char* name) noexcept {
		const auto offset = symbols_.Field(name);
		Note(offset.has_value(), name);
		return offset.value_or(0);
	}

	// A layout size or slot offset the host binds; zero and anything above the layout limit count as unbound.
	size_t Const(const char* name, size_t min = 1, size_t max = MaxLayoutSize) noexcept {
		const auto value = symbols_.Const(name);
		const bool ok    = value.has_value() && *value >= min && *value <= max;
		Note(ok, name);
		return ok ? static_cast<size_t>(*value) : 0;
	}

	// A bound value the layout cannot hold counts as unbound.
	void Reject(const char* name) noexcept { Note(false, name); }

	[[nodiscard]] const GameSymbols& Symbols() const noexcept { return symbols_; }
	[[nodiscard]] bool Ok() const noexcept { return missing_ == nullptr; }
	[[nodiscard]] const char* Missing() const noexcept { return missing_ != nullptr ? missing_ : ""; }

private:
	void Note(bool bound, const char* name) noexcept {
		if (!bound && missing_ == nullptr) {
			missing_ = name;
		}
	}

	const GameSymbols& symbols_;
	const char*        missing_ = nullptr;
};

template <class T>
T Read(const void* object, size_t offset) noexcept {
	T value {};
	std::memcpy(&value, static_cast<const uint8_t*>(object) + offset, sizeof(value));
	return value;
}

template <class T>
void Write(void* object, size_t offset, T value) noexcept {
	std::memcpy(static_cast<uint8_t*>(object) + offset, &value, sizeof(value));
}

// The root UI global and the top-level panel lookup under it.
class RootLookup {
public:
	explicit RootLookup(Binder& bind)
		: root_(static_cast<void**>(bind.Var("game.var.root_ui"))), find_(bind.Fn<FindPanelFn>("game.fn.ui_find_panel")) {}

	[[nodiscard]] void* Root() const noexcept { return root_ != nullptr ? *root_ : nullptr; }

	[[nodiscard]] void* FindPanel(const char* name) const noexcept {
		void* root = Root();
		return root != nullptr && name != nullptr ? find_(root, name) : nullptr;
	}

private:
	void**       root_;
	FindPanelFn  find_;
};

UiMessageSender BindMessageSender(Binder& bind) noexcept {
	const char*     missing = nullptr;
	UiMessageSender sender  = UiMessageSender::TryBind(bind.Symbols(), missing);
	if (!sender.IsBound()) {
		bind.Reject(missing);
	}
	return sender;
}

class RootPresence final : public RootUi {
public:
	explicit RootPresence(RootLookup root) noexcept : root_(root) {}
	[[nodiscard]] bool Present() noexcept override { return root_.Root() != nullptr; }

private:
	RootLookup root_;
};

class HostWidgetGame final : public frontend::WidgetGame {
public:
	HostWidgetGame(Binder& bind, const UiThreadMark& thread)
		: thread_(thread), root_(bind), message_(BindMessageSender(bind)), findChild_(bind.Fn<FindChildFn>("game.fn.widget_find_child")),
		  inputType_(bind.Fn<InputTypeFn>("game.fn.input_text_box_type")), rect_(bind.Field("game.field.widget.rect")),
		  inputText_(bind.Field("game.field.widget.input_text")), setEnabledSlot_(bind.Const("game.const.widget_vtable_set_enabled")),
		  setVisibleSlot_(bind.Const("game.const.widget_vtable_set_visible")), typeSlot_(bind.Const("game.const.widget_vtable_type_info")),
		  typeParent_(bind.Const("game.const.type_info_parent", 0)) {}

	[[nodiscard]] const RootLookup& Root() const noexcept { return root_; }

	[[nodiscard]] bool IsUiThread() const noexcept override { return thread_.IsCurrent(); }
	[[nodiscard]] frontend::NativeWidget FindPanel(const char* name) noexcept override { return root_.FindPanel(name); }

	[[nodiscard]] frontend::NativeWidget FindChild(frontend::NativeWidget parent, const char* name) noexcept override {
		return parent != nullptr && name != nullptr ? findChild_(parent, name) : nullptr;
	}

	[[nodiscard]] D2RL::Widgets::Rect GetRect(frontend::NativeWidget widget) noexcept override {
		return Read<D2RL::Widgets::Rect>(widget, rect_);
	}

	bool SetVisible(frontend::NativeWidget widget, bool visible) noexcept override { return CallSetter(widget, setVisibleSlot_, visible); }
	bool SetEnabled(frontend::NativeWidget widget, bool enabled) noexcept override { return CallSetter(widget, setEnabledSlot_, enabled); }

	[[nodiscard]] bool IsInputTextBox(frontend::NativeWidget widget) noexcept override {
		const auto typeOf = reinterpret_cast<TypeOfFn>(VirtualSlot(widget, typeSlot_));
		if (typeOf == nullptr) {
			return false;
		}
		void* wanted = inputType_();
		if (wanted == nullptr) {
			return false;
		}
		// The type descriptors form a base chain; bounded so a corrupt chain cannot loop.
		void* type = typeOf(widget);
		for (size_t depth = 0; type != nullptr && depth < MaxChildren; ++depth) {
			if (type == wanted) {
				return true;
			}
			type = Read<void*>(type, typeParent_);
		}
		return false;
	}

	void ReadInputText(frontend::NativeWidget widget, const char** data, size_t* size) noexcept override {
		*data = Read<const char*>(widget, inputText_);
		*size = Read<size_t>(widget, inputText_ + sizeof(void*));
	}

	void BroadcastUiMessage(const char* target, const char* command, const char* text) noexcept override {
		(void)message_.Send(target, command, text);
	}

private:
	static void* VirtualSlot(void* widget, size_t slot) noexcept {
		if (widget == nullptr) {
			return nullptr;
		}
		const auto vtable = Read<const uint8_t*>(widget, 0);
		return vtable != nullptr ? Read<void*>(vtable, slot) : nullptr;
	}

	static bool CallSetter(void* widget, size_t slot, bool value) noexcept {
		const auto setter = reinterpret_cast<SetFlagFn>(VirtualSlot(widget, slot));
		if (setter == nullptr) {
			return false;
		}
		setter(widget, value);
		return true;
	}

	const UiThreadMark& thread_;
	RootLookup          root_;
	UiMessageSender     message_;
	FindChildFn         findChild_;
	InputTypeFn         inputType_;
	size_t              rect_;
	size_t              inputText_;
	size_t              setEnabledSlot_;
	size_t              setVisibleSlot_;
	size_t              typeSlot_;
	size_t              typeParent_;
};

constexpr const char* PanelCommands[] = {"OpenPanel", "ClosePanel", "TogglePanel"};

// The grid widget the panel service binds a player page to.
struct GridLayout {
	explicit GridLayout(Binder& bind)
		: vtable(static_cast<const uint8_t*>(bind.Var("game.var.inventory_grid_vtable"))),
		  setSize(bind.Fn<SetSizeFn>("game.fn.grid_widget_set_size")), setPage(bind.Fn<SetPageFn>("game.fn.grid_widget_set_page")),
		  children(bind.Field("game.field.widget.children")), childCount(bind.Field("game.field.widget.children_count")),
		  name(bind.Field("game.field.widget.name")), parent(bind.Field("game.field.widget.parent")),
		  width(bind.Field("game.field.widget.width")), height(bind.Field("game.field.widget.height")),
		  cellWidth(bind.Field("game.field.grid_widget.cell_width")), cellHeight(bind.Field("game.field.grid_widget.cell_height")),
		  pageIndex(bind.Field("game.field.grid_widget.page_index")), pageKind(bind.Field("game.field.grid_widget.page_kind")),
		  page(bind.Field("game.field.grid_widget.page")), columns(bind.Field("game.field.grid_widget.columns")),
		  rows(bind.Field("game.field.grid_widget.rows")), mode(bind.Field("game.field.grid_widget.mode")),
		  playerPageMode(bind.Const("game.const.grid_mode_player_page", 1, 0xFF)),
		  recordIndex(bind.Field("game.field.grid_page.index")), recordKind(bind.Field("game.field.grid_page.kind")) {}

	const uint8_t* vtable;
	SetSizeFn      setSize;
	SetPageFn      setPage;
	size_t         children, childCount, name, parent, width, height;
	size_t         cellWidth, cellHeight, pageIndex, pageKind, page, columns, rows, mode;
	size_t         playerPageMode;
	size_t         recordIndex, recordKind;
};

class HostPanelGame final : public frontend::PanelGame {
public:
	explicit HostPanelGame(Binder& bind, runtime::ResourceServiceProvider* resources = nullptr)
		: root_(bind), visible_(bind.Field("game.field.widget.visible")), active_(bind.Field("game.field.widget.active")),
		  message_(BindMessageSender(bind)), refresh_(bind.Fn<RefreshFn>("game.fn.controller_overlay_refresh")),
		  refreshArg_(bind.Field("game.field.controller_overlay.refresh_arg")), grid_(bind), resources_(resources) {}

	[[nodiscard]] bool HasRootUi() noexcept override { return root_.Root() != nullptr; }

	[[nodiscard]] std::optional<frontend::PanelWidgetState> FindPanel(const std::string& name) noexcept override {
		const void* widget = root_.FindPanel(name.c_str());
		if (widget == nullptr) {
			return std::nullopt;
		}
		return frontend::PanelWidgetState {Read<uint8_t>(widget, visible_) != 0, Read<uint8_t>(widget, active_) != 0};
	}

	frontend::PanelMessageReport SendPanelMessage(frontend::PanelOp op, const std::string& name) noexcept override {
		const auto index = static_cast<size_t>(op);
		if (index >= std::size(PanelCommands)) {
			return {};
		}
		return frontend::PanelMessageReport {message_.Send("PanelManager", PanelCommands[index], name.c_str())};
	}

	[[nodiscard]] uint32_t ResourceStatus(const std::string& name) noexcept override {
		if (resources_ == nullptr) {
			return 3;
		}
		try {
			if (resources_->Resolve("data/global/ui/layouts/" + name + "hd.json")
			    || resources_->Resolve("data/global/ui/layouts/" + name + ".json")) {
				return 1;
			}
			return 0;
		} catch (...) {
			return 3;
		}
	}

	void RefreshControllerOverlay() noexcept override {
		auto* widget = static_cast<uint8_t*>(root_.FindPanel("ControllerOverlay"));
		if (widget != nullptr) {
			refresh_(widget, Read<uint32_t>(widget, refreshArg_));
		}
	}

	[[nodiscard]] uint32_t ApplyPlayerPageGrid(const std::string& panel, const std::string& childName,
	                                           const frontend::PanelPageGrid& grid) noexcept override {
		auto* widget = static_cast<uint8_t*>(root_.FindPanel(panel.c_str()));
		if (widget == nullptr) {
			return 5;
		}
		auto* child = FindGridChild(widget, childName.c_str());
		return child != nullptr ? ApplyGrid(child, grid) : 5u;
	}

	[[nodiscard]] const void* FindBoundGrid(const std::string& panel, const std::string& childName) noexcept override {
		auto* widget = static_cast<uint8_t*>(root_.FindPanel(panel.c_str()));
		if (widget == nullptr || (Read<uint8_t>(widget, visible_) & Read<uint8_t>(widget, active_)) == 0) {
			return nullptr;
		}
		return FindGridChild(widget, childName.c_str());
	}

	[[nodiscard]] uint8_t GridMode(const void* widget) noexcept override {
		return widget != nullptr ? Read<uint8_t>(widget, grid_.mode) : uint8_t {0};
	}

	// Scales the cell size by the page size, hands size and page to the game, then checks the widget took both.
	[[nodiscard]] uint32_t ApplyGrid(void* widgetPtr, const frontend::PanelPageGrid& grid) noexcept override {
		if (widgetPtr == nullptr) {
			return 1u;
		}
		auto*      widget  = static_cast<uint8_t*>(widgetPtr);
		const auto columns = static_cast<int32_t>(grid.width);
		const auto rows    = static_cast<int32_t>(grid.height);
		const auto cellW   = Read<int32_t>(widget, grid_.cellWidth);
		const auto cellH   = Read<int32_t>(widget, grid_.cellHeight);
		if (grid.page == nullptr || columns <= 0 || rows <= 0 || cellW <= 0 || cellH <= 0 || cellW > INT32_MAX / int64_t {columns}
		    || cellH > INT32_MAX / int64_t {rows}) {
			return 2;
		}
		const int32_t size[2] = {cellW * columns, cellH * rows};
		Write<int32_t>(widget, grid_.columns, columns);
		Write<int32_t>(widget, grid_.rows, rows);
		grid_.setSize(widget, size);
		grid_.setPage(widget, grid.page);
		Write<const void*>(widget, grid_.page, grid.page);
		Write<uint8_t>(widget, grid_.mode, static_cast<uint8_t>(grid_.playerPageMode));

		const bool ok = Read<int32_t>(widget, grid_.pageIndex) == Read<int32_t>(grid.page, grid_.recordIndex)
		                && Read<int32_t>(widget, grid_.pageKind) == Read<int32_t>(grid.page, grid_.recordKind)
		                && Read<int32_t>(widget, grid_.columns) == columns && Read<int32_t>(widget, grid_.rows) == rows
		                && Read<int32_t>(widget, grid_.width) == size[0] && Read<int32_t>(widget, grid_.height) == size[1];
		return ok ? 0u : 3u;
	}

	[[nodiscard]] bool GridAcceptsPage(const void* widget, const frontend::PanelPageGrid& page) noexcept override {
		return widget != nullptr && page.page != nullptr && page.width > 0 && page.height > 0 && GridMode(widget) == 0;
	}

	[[nodiscard]] bool IsStockInventoryOpen() noexcept override {
		const auto panel = FindPanel("InventoryPanel");
		return panel && panel->visible && panel->active;
	}

private:
	// The panel's child of the grid widget type whose parent is the panel and whose name matches.
	[[nodiscard]] uint8_t* FindGridChild(uint8_t* panel, const char* name) const noexcept {
		const auto children = Read<uint8_t* const*>(panel, grid_.children);
		const auto count    = Read<uint64_t>(panel, grid_.childCount);
		if (name == nullptr || count == 0 || count > MaxChildren || children == nullptr) {
			return nullptr;
		}
		for (uint64_t i = 0; i < count; ++i) {
			uint8_t* child = children[i];
			if (child == nullptr || Read<const uint8_t*>(child, 0) != grid_.vtable || Read<uint8_t*>(child, grid_.parent) != panel) {
				continue;
			}
			const auto childName = Read<const char*>(child, grid_.name);
			if (std::strcmp(childName != nullptr ? childName : "", name) == 0) {
				return child;
			}
		}
		return nullptr;
	}

	RootLookup      root_;
	size_t          visible_;
	size_t          active_;
	UiMessageSender message_;
	RefreshFn     refresh_;
	size_t                            refreshArg_;
	GridLayout                        grid_;
	runtime::ResourceServiceProvider* resources_;
};

class HostUiMessageReader final : public UiMessageReader {
public:
	explicit HostUiMessageReader(Binder& bind) {
		fields_.targetOffset  = bind.Field("game.field.ui_message.target");
		fields_.commandOffset = bind.Field("game.field.ui_message.command");
		fields_.textOffset    = bind.Field("game.field.ui_message.text");
		fields_.hasTextOffset = bind.Field("game.field.ui_message.has_text");
		fields_.nameSize      = bind.Const("game.const.ui_message_name_size");
		fields_.hasTextBound  = true;
		fields_.bound         = true;
	}

	[[nodiscard]] bool Read(void* nativeMessage, UiMessage& message,
	                        UiMessageNeedTextFn needText = nullptr) noexcept override {
		if (nativeMessage == nullptr) {
			return false;
		}
		bool ok = false;
		if (!TryRunSeh(faulted_, [&]() {
			    ok = ReadNativeUiMessageFields(
			        fields_, nativeMessage, message.target, message.command, message.text,
			        [needText](std::string_view target, std::string_view command) noexcept {
				        return needText == nullptr || needText(target, command);
			        });
		    })) {
			return false;
		}
		return ok;
	}

private:
	NativeUiMessageFieldOffsets fields_ {};
	bool                        faulted_ = false;
};

}

UiMessageSender UiMessageSender::TryBind(const GameSymbols& symbols, const char*& missing) noexcept {
	Binder          bind(symbols);
	UiMessageSender sender;
	sender.makeKey_      = bind.Fn<MakeKeyFn>("game.fn.ui_message_make_key");
	sender.make_         = bind.Fn<MakeMessageFn>("game.fn.ui_message_make");
	sender.setText_      = bind.Fn<SetTextFn>("game.fn.ui_message_set_argument");
	sender.post_         = bind.Fn<PostFn>("game.fn.ui_message_post");
	sender.release_      = bind.Fn<ReleaseFn>("game.fn.ui_message_release");
	sender.messageSize_  = bind.Const("game.const.ui_message_size");
	sender.keySize_      = bind.Const("game.const.ui_message_key_size");
	sender.releaseField_ = bind.Field("game.field.ui_message.release");
	if (sender.messageSize_ < sizeof(uintptr_t) || sender.releaseField_ > sender.messageSize_ - sizeof(uintptr_t)) {
		bind.Reject("game.field.ui_message.release");
	}
	if (!bind.Ok()) {
		missing = bind.Missing();
		return {};
	}
	missing = nullptr;
	return sender;
}

UiMessageSender UiMessageSender::TryBind(const GameSymbols& symbols) noexcept {
	const char* missing = nullptr;
	return TryBind(symbols, missing);
}

bool UiMessageSender::IsBound() const noexcept {
	return makeKey_ != nullptr && make_ != nullptr && setText_ != nullptr && post_ != nullptr && release_ != nullptr
	       && messageSize_ >= sizeof(uintptr_t) && keySize_ != 0 && releaseField_ <= messageSize_ - sizeof(uintptr_t);
}

bool UiMessageSender::Send(const char* target, const char* command, const char* text) const noexcept {
	if (!IsBound() || target == nullptr || command == nullptr) {
		return false;
	}
	try {
		std::vector<uint8_t> targetKey(keySize_), commandKey(keySize_), message(messageSize_);
		makeKey_(targetKey.data(), target);
		makeKey_(commandKey.data(), command);
		make_(message.data(), targetKey.data(), commandKey.data());
		if (text != nullptr) {
			setText_(message.data(), text);
		}
		post_(message.data());
		const auto field = Read<uintptr_t>(message.data(), releaseField_);
		if (field != 0) {
			release_(nullptr, field);
		}
		return field != 0;
	} catch (...) {
		return false;
	}
}

PanelBackend CreatePanelBackend(const GameSymbols& symbols, std::string& missing,
                                runtime::ResourceServiceProvider* resources) {
	Binder bind(symbols);
	auto   game   = std::make_unique<HostPanelGame>(bind, resources);
	auto   reader = std::make_unique<HostUiMessageReader>(bind);
	if (!bind.Ok()) {
		missing = bind.Missing();
		return {};
	}
	return {std::move(game), std::move(reader)};
}

WidgetBackend CreateWidgetBackend(const GameSymbols& symbols, const UiThreadMark& thread, std::string& missing) {
	Binder bind(symbols);
	auto   game = std::make_unique<HostWidgetGame>(bind, thread);
	if (!bind.Ok()) {
		missing = bind.Missing();
		return {};
	}
	auto root = std::make_unique<RootPresence>(game->Root());
	return {std::move(game), std::move(root)};
}

}
