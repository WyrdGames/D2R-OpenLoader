#include <openloader/core/plugin_settings_store.h>

#include "../../../services/chat/src/text_sink.h"
#include "../../../services/frontend/panel/ui_ext/src/settings_value.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <tuple>
#include <type_traits>
#include <utility>

namespace openloader::core::settings_ui {

namespace {

using openloader::ui_ext::CheckSettingRange;
using openloader::ui_ext::ConfigType;
using openloader::ui_ext::ConfigValue;
using openloader::ui_ext::FormatConfigValue;
using openloader::ui_ext::ParseSettingValue;
using openloader::ui_ext::SameConfigValue;
using PageDraft = PluginSettingsDraftState::PageDraft;

constexpr uint64_t kHookGate = 1;

constexpr uint32_t kColorPresets[] = {0xFFFFFFFFu, 0xFFFF4040u, 0xFFFF8000u, 0xFFFFD700u, 0xFF40FF40u,
                                      0xFF00FFFFu, 0xFF4080FFu, 0xFFC060FFu, 0xFF808080u, 0xFF000000u};

constexpr const char* kHotkeyNames[] = {"F1", "F2", "F3",  "F4",  "F5",   "F6",  "F7",     "F8",    "F9",
                                        "F10", "F11", "F12", "Home", "End", "Insert", "Delete", "None"};

bool Parse(uint32_t kind, const std::string& text, ConfigValue& out) {
	return text.find('\0') == std::string::npos && ParseSettingValue(kind, text.c_str(), out);
}

std::string Quote(std::string text) {
	ConfigValue v;
	v.type = ConfigType::String;
	v.s    = std::move(text);
	return FormatConfigValue(v);
}

// Equal as values, so "0xFF" and "255" do not count as a change.
bool SameText(uint32_t kind, const std::string& a, const std::string& b) noexcept {
	if (a == b) return true;
	try {
		ConfigValue va;
		ConfigValue vb;
		return Parse(kind, a, va) && Parse(kind, b, vb) && SameConfigValue(va, vb);
	} catch (...) {
		return false;
	}
}

std::string FallbackValue(const PluginSettingDescriptor& desc) {
	if (desc.hasDefault) return desc.defaultValue;
	switch (desc.kind) {
	case OL_SETTING_BOOL: return "false";
	case OL_SETTING_INT:
	case OL_SETTING_COLOR: return "0";
	case OL_SETTING_FLOAT: return "0.0";
	default: return "\"\"";
	}
}

std::string LoadValue(const PluginSettingsStore& store, uint64_t pageId, const PluginSettingDescriptor& desc) {
	std::string text;
	if (store.QuerySettingValue(pageId, desc.key, text) == OL_OK) return text;
	return FallbackValue(desc);
}

const PluginSettingsPage* FindPage(const std::vector<PluginSettingsPage>& pages, uint64_t pageId) noexcept {
	for (const auto& page : pages) {
		if (page.pageId == pageId) return &page;
	}
	return nullptr;
}

const PluginSettingDescriptor* FindSetting(const PluginSettingsPage& page, std::string_view key) noexcept {
	for (const auto& desc : page.settings) {
		if (desc.kind != OL_SETTING_HEADER && desc.key == key) return &desc;
	}
	return nullptr;
}

const std::string* Lookup(const std::unordered_map<std::string, std::string>& values, const std::string& key) noexcept {
	const auto it = values.find(key);
	return it != values.end() ? &it->second : nullptr;
}

// The staged value, else the committed one, else nullptr.
const std::string* Staged(const PluginSettingsDraftState& state, uint64_t pageId, const std::string& key) noexcept {
	const auto page = state.drafts.find(pageId);
	if (page == state.drafts.end()) return nullptr;
	if (const std::string* v = Lookup(page->second.draft, key)) return v;
	return Lookup(page->second.committed, key);
}

std::string StagedValue(const PluginSettingsDraftState& state, uint64_t pageId, const PluginSettingDescriptor& desc) {
	const std::string* v = Staged(state, pageId, desc.key);
	return v != nullptr ? *v : FallbackValue(desc);
}

// The staged text when it differs from the committed value, else nullptr.
const std::string* Changed(const PageDraft& page, const PluginSettingDescriptor& desc) noexcept {
	if (desc.kind == OL_SETTING_HEADER) return nullptr;
	const std::string* draft = Lookup(page.draft, desc.key);
	if (draft == nullptr) return nullptr;
	const std::string* committed = Lookup(page.committed, desc.key);
	return committed != nullptr && SameText(desc.kind, *committed, *draft) ? nullptr : draft;
}

bool IsShown(const PluginSettingDescriptor& desc, bool showAdvanced) noexcept {
	return showAdvanced || (desc.flags & OL_SETTING_FLAG_ADVANCED) == 0;
}

void ClampPagination(PluginSettingsDraftState& state) noexcept {
	const size_t count    = state.PaginationPageCount();
	state.paginationIndex = count == 0 ? 0 : (std::min)(state.paginationIndex, count - 1);
}

// Keeps the previously selected page selected when it is still there.
void Reselect(PluginSettingsDraftState& state, std::optional<uint64_t> previous) noexcept {
	for (size_t i = 0; previous && i < state.pages.size(); ++i) {
		if (state.pages[i].pageId == *previous) {
			state.selectedPageIndex = i;
			ClampPagination(state);
			return;
		}
	}
	state.selectedPageIndex = state.pages.empty() ? 0 : (std::min)(state.selectedPageIndex, state.pages.size() - 1);
	state.paginationIndex   = 0;
}

std::optional<uint64_t> ActivePageId(const PluginSettingsDraftState& state) noexcept {
	const PluginSettingsPage* page = state.ActivePage();
	return page != nullptr ? std::optional<uint64_t>(page->pageId) : std::nullopt;
}

void DropPage(PluginSettingsDraftState& state, uint64_t pageId) noexcept {
	const auto previous = ActivePageId(state);
	if (state.editing && state.editingPageId == pageId) state.CancelInlineEdit();
	state.drafts.erase(pageId);
	std::erase_if(state.pages, [&](const PluginSettingsPage& page) { return page.pageId == pageId; });
	Reselect(state, previous);
}

const PluginSettingDescriptor* EditableSlot(const PluginSettingsDraftState& state, size_t slot) noexcept {
	const PluginSettingDescriptor* desc = state.SlotSetting(slot);
	if (desc == nullptr || desc->kind == OL_SETTING_HEADER || (desc->flags & OL_SETTING_FLAG_READONLY) != 0) {
		return nullptr;
	}
	return desc;
}

size_t Wrap(size_t at, size_t count, int delta) noexcept {
	const auto n = static_cast<int64_t>(count);
	return static_cast<size_t>(((static_cast<int64_t>(at) + delta % n) % n + n) % n);
}

// The next entry of a cycle; an unlisted current value enters it at the near end.
size_t Cycle(std::optional<size_t> at, size_t count, int delta) noexcept {
	if (!at) return delta > 0 ? 0 : count - 1;
	return Wrap(*at, count, delta);
}

int64_t SaturateToInt(double v) noexcept {
	if (std::isnan(v)) return 0;
	if (v >= 9.2233720368547758e18) return (std::numeric_limits<int64_t>::max)();
	if (v <= -9.2233720368547758e18) return (std::numeric_limits<int64_t>::min)();
	return static_cast<int64_t>(std::round(v));
}

int64_t SaturatingAdd(int64_t a, int64_t b) noexcept {
	if (b > 0 && a > (std::numeric_limits<int64_t>::max)() - b) return (std::numeric_limits<int64_t>::max)();
	if (b < 0 && a < (std::numeric_limits<int64_t>::min)() - b) return (std::numeric_limits<int64_t>::min)();
	return a + b;
}

// 12 significant digits, so repeated steps of 0.1 do not show binary residue.
double Tidy(double v) noexcept {
	char       buf[64];
	const auto written = std::to_chars(buf, buf + sizeof(buf), v, std::chars_format::general, 12);
	if (written.ec != std::errc {}) return v;
	double     out  = v;
	const auto read = std::from_chars(buf, written.ptr, out);
	return read.ec == std::errc {} ? out : v;
}

std::string Trimmed(const std::string& text) {
	const size_t first = text.find_first_not_of(" \t\r\n");
	if (first == std::string::npos) return {};
	return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

std::string Number(double v) {
	char buf[32];
	std::snprintf(buf, sizeof(buf), "%.12g", v);
	return buf;
}

// Why the staged text cannot be applied, or empty.
std::string Problem(const PluginSettingDescriptor& desc, const std::string& text) {
	if ((desc.flags & OL_SETTING_FLAG_READONLY) != 0) return "is read-only";
	if ((desc.kind == OL_SETTING_STRING || desc.kind == OL_SETTING_HOTKEY) && text.size() > kMaxPluginSettingText) {
		return "is longer than " + std::to_string(kMaxPluginSettingText) + " bytes";
	}
	ConfigValue v;
	if (!Parse(desc.kind, text, v)) {
		switch (desc.kind) {
		case OL_SETTING_BOOL: return "must be true or false";
		case OL_SETTING_INT: return "must be a whole number";
		case OL_SETTING_FLOAT: return "must be a number";
		case OL_SETTING_CHOICE: return "must be one of the listed choices";
		case OL_SETTING_COLOR: return "must be a 32-bit color value";
		case OL_SETTING_HOTKEY: return "must name a hotkey";
		default: return "must be a quoted text value";
		}
	}
	if (desc.kind == OL_SETTING_HOTKEY && v.s.empty()) return "must name a hotkey";
	if (CheckSettingRange(desc.kind, desc.minValue, desc.maxValue, desc.choices, v) != OL_OK) {
		if (desc.kind == OL_SETTING_CHOICE) return "must be one of the listed choices";
		return "must be between " + Number(desc.minValue) + " and " + Number(desc.maxValue);
	}
	return {};
}

const std::string& DisplayName(const PluginSettingDescriptor& desc) noexcept {
	return desc.label.empty() ? desc.key : desc.label;
}

} // namespace

// ---- store --------------------------------------------------------------------

template <class F>
ol_result PluginSettingsStore::WithHooks(F&& call) const noexcept {
	try {
		ol_ui_ext_core_hooks                     hooks {};
		void*                                    context = nullptr;
		std::optional<api::PluginCallGate::Call> running;
		{
			// Admitted under the lock, so a withdrawal either sees this call or this call sees no hooks.
			std::lock_guard lock(hooksMutex_);
			if (coreHooks_.structSize == 0) return OL_ERR_UNAVAILABLE;
			hooks   = coreHooks_;
			context = coreContext_;
			running.emplace(hookCalls_, kHookGate);
		}
		return call(hooks, context);
	} catch (...) {
		return OL_ERR_INTERNAL;
	}
}

ol_result PluginSettingsStore::BindCore(const ol_ui_ext_core_hooks* hooks, void* coreContext) noexcept {
	ol_ui_ext_core_hooks copy {};
	if (hooks != nullptr) {
		if (hooks->structSize < OL_UI_EXT_CORE_HOOKS_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
		std::memcpy(&copy, hooks, (std::min<size_t>)(hooks->structSize, sizeof(copy)));
	}
	try {
		{
			std::lock_guard lock(hooksMutex_);
			coreHooks_   = copy;
			coreContext_ = hooks != nullptr ? coreContext : nullptr;
		}
		// A rebind does not wait: the core waits out the calls of its old context itself.
		if (hooks == nullptr) hookCalls_.Drain(kHookGate);
		return OL_OK;
	} catch (...) {
		return OL_ERR_INTERNAL;
	}
}

ol_result PluginSettingsStore::AddPage(uint64_t pageId, const ol_uix_settings_page_desc* desc) noexcept {
	if (desc == nullptr) return OL_ERR_INVALID_ARG;
	if (desc->structSize < OL_UIX_SETTINGS_PAGE_DESC_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
	if (desc->settingCount == 0 || desc->settings == nullptr) return OL_ERR_INVALID_ARG;
	if (desc->settingCount > kMaxPluginPageSettings) return OL_ERR_LIMIT;
	const uint32_t stride = desc->settings[0].structSize;
	if (stride < OL_UIX_SETTING_DESC_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
	try {
		PluginSettingsPage page;
		page.pageId = pageId;
		page.title  = desc->title != nullptr && desc->title[0] != '\0' ? desc->title : "Plugin Settings";
		page.settings.reserve(desc->settingCount);
		const auto* base = reinterpret_cast<const unsigned char*>(desc->settings);
		for (uint32_t i = 0; i < desc->settingCount; ++i) {
			ol_uix_setting_desc in {};
			std::memcpy(&in, base + static_cast<size_t>(i) * stride, (std::min<size_t>)(stride, sizeof(in)));
			if (in.structSize < OL_UIX_SETTING_DESC_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
			if (in.kind > OL_SETTING_HOTKEY || in.label == nullptr) return OL_ERR_INVALID_ARG;
			PluginSettingDescriptor out;
			out.kind  = in.kind;
			out.label = in.label;
			out.flags = in.flags;
			if (in.help != nullptr) out.help = in.help;
			if (in.kind != OL_SETTING_HEADER) {
				if (in.key == nullptr || in.key[0] == '\0') return OL_ERR_INVALID_ARG;
				out.key = in.key;
				if (in.defaultValue != nullptr) {
					out.defaultValue = in.defaultValue;
					out.hasDefault   = true;
				}
			}
			if (in.kind == OL_SETTING_INT || in.kind == OL_SETTING_FLOAT) {
				out.minValue = in.minValue;
				out.maxValue = in.maxValue;
				out.step     = in.step;
			}
			if (in.kind == OL_SETTING_CHOICE) {
				if (in.choiceCount == 0 || in.choices == nullptr) return OL_ERR_INVALID_ARG;
				for (uint32_t c = 0; c < in.choiceCount; ++c) {
					if (in.choices[c] == nullptr) return OL_ERR_INVALID_ARG;
					out.choices.emplace_back(in.choices[c]);
					if (in.choiceLabels != nullptr) {
						if (in.choiceLabels[c] == nullptr) return OL_ERR_INVALID_ARG;
						out.choiceLabels.emplace_back(in.choiceLabels[c]);
					}
				}
			}
			page.settings.push_back(std::move(out));
		}

		std::lock_guard lock(pagesMutex_);
		const auto      it = std::find_if(pages_.begin(), pages_.end(),
		                                  [&](const PluginSettingsPage& p) { return p.pageId == pageId; });
		if (it != pages_.end()) {
			*it = std::move(page);
		} else {
			pages_.push_back(std::move(page));
		}
		++generation_;
		return OL_OK;
	} catch (...) {
		return OL_ERR_INTERNAL;
	}
}

ol_result PluginSettingsStore::RemovePage(uint64_t pageId) noexcept {
	std::lock_guard lock(pagesMutex_);
	if (std::erase_if(pages_, [&](const PluginSettingsPage& p) { return p.pageId == pageId; }) == 0) {
		return OL_ERR_NOT_FOUND;
	}
	if (pendingOpenPageId_ == pageId) pendingOpenPageId_.reset();
	++generation_;
	return OL_OK;
}

ol_result PluginSettingsStore::RequestOpenPage(uint64_t pageId) noexcept {
	try {
		std::function<bool()> canOpen;
		{
			std::lock_guard lock(pagesMutex_);
			if (FindPage(pages_, pageId) == nullptr) return OL_ERR_NOT_FOUND;
			canOpen = canOpenPanel_;
		}
		if (canOpen && !canOpen()) return OL_ERR_UNAVAILABLE;
		std::lock_guard lock(pagesMutex_);
		if (FindPage(pages_, pageId) == nullptr) return OL_ERR_NOT_FOUND;
		pendingOpenPageId_ = pageId;
		++generation_;
		return OL_OK;
	} catch (...) {
		return OL_ERR_INTERNAL;
	}
}

std::optional<uint64_t> PluginSettingsStore::ConsumePendingOpenPage() noexcept {
	std::lock_guard lock(pagesMutex_);
	return std::exchange(pendingOpenPageId_, std::nullopt);
}

void PluginSettingsStore::SetCanOpenPanel(std::function<bool()> fn) noexcept {
	std::lock_guard lock(pagesMutex_);
	canOpenPanel_.swap(fn);
}

void PluginSettingsStore::ClearPages() noexcept {
	std::lock_guard lock(pagesMutex_);
	pages_.clear();
	pendingOpenPageId_.reset();
	++generation_;
}

std::vector<PluginSettingsPage> PluginSettingsStore::SnapshotPages() const {
	std::lock_guard lock(pagesMutex_);
	return pages_;
}

bool PluginSettingsStore::HasPages() const noexcept {
	std::lock_guard lock(pagesMutex_);
	return !pages_.empty();
}

ol_result PluginSettingsStore::QuerySettingValue(uint64_t pageId, std::string_view key,
                                                 std::string& outTomlText) const noexcept {
	outTomlText.clear();
	try {
		const std::string             name(key);
		openloader::chat::detail::TextSink sink(static_cast<uint32_t>(kMaxPluginSettingText));
		const ol_result               rc = WithHooks([&](const ol_ui_ext_core_hooks& hooks, void* context) -> ol_result {
            if (hooks.settingValue == nullptr) return OL_ERR_UNSUPPORTED;
            return hooks.settingValue(pageId, name.c_str(), sink.view(), context);
        });
		if (rc == OL_OK) outTomlText = sink.text();
		return rc;
	} catch (...) {
		return OL_ERR_INTERNAL;
	}
}

ol_result PluginSettingsStore::SendSettingsAction(uint64_t pageId, uint32_t action, const char* key,
                                                  const char* valueText) const noexcept {
	return WithHooks([&](const ol_ui_ext_core_hooks& hooks, void* context) -> ol_result {
		if (hooks.settingsAction == nullptr) return OL_ERR_UNSUPPORTED;
		return hooks.settingsAction(pageId, action, key, valueText, context);
	});
}

// ---- backend adapter ----------------------------------------------------------

struct PluginSettingsUiExtBackend::Slots {
	static PluginSettingsUiExtBackend& Self(void* userData) noexcept {
		return *static_cast<PluginSettingsUiExtBackend*>(userData);
	}

	// A slot passed on unchanged but for userData, its last argument.
	template <auto Member, class Fn>
	struct Forward;
	template <auto Member, class... A>
	struct Forward<Member, int32_t(OL_CALL*)(A...) OL_NOEXCEPT_TYPE> {
		static int32_t OL_CALL Call(A... args) noexcept {
			std::tuple<A...>            packed(args...);
			PluginSettingsUiExtBackend& self          = Self(std::get<sizeof...(A) - 1>(packed));
			std::get<sizeof...(A) - 1>(packed) = self.hostUserData_;
			return std::apply(self.host_.*Member, packed);
		}
	};

	template <auto Member>
	static void Wire(PluginSettingsUiExtBackend& self) noexcept {
		if (self.host_.*Member != nullptr) {
			using Fn           = std::remove_reference_t<decltype(self.host_.*Member)>;
			self.table_.*Member = &Forward<Member, Fn>::Call;
		}
	}

	static int32_t OL_CALL BindCore(const ol_ui_ext_core_hooks* hooks, void* coreContext, void* userData) noexcept {
		PluginSettingsUiExtBackend& self = Self(userData);
		if (hooks == nullptr) {
			const ol_result rc = self.store_.BindCore(nullptr, nullptr);
			if (self.host_.bindCore == nullptr) return rc;
			return self.host_.bindCore(nullptr, nullptr, self.hostUserData_);
		}
		if (hooks->structSize < OL_UI_EXT_CORE_HOOKS_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
		// The host first: its refusal leaves the store's earlier hooks, if any, in place.
		if (self.host_.bindCore != nullptr) {
			if (const int32_t rc = self.host_.bindCore(hooks, coreContext, self.hostUserData_); rc != OL_OK) return rc;
		}
		const ol_result rc = self.store_.BindCore(hooks, coreContext);
		if (rc != OL_OK && self.host_.bindCore != nullptr) {
			(void)self.host_.bindCore(nullptr, nullptr, self.hostUserData_);
		}
		return rc;
	}

	static int32_t OL_CALL GetLimits(ol_uix_limits* out, void* userData) noexcept {
		PluginSettingsUiExtBackend& self = Self(userData);
		if (self.host_.getLimits != nullptr) {
			const int32_t rc = self.host_.getLimits(out, self.hostUserData_);
			if (rc == OL_OK && out != nullptr) {
				// Pages and values pass through the store, which takes no more than this.
				out->maxSettingsPerPage = (std::min)(out->maxSettingsPerPage, static_cast<uint32_t>(kMaxPluginPageSettings));
				out->maxTextSinkBytes   = (std::min)(out->maxTextSinkBytes, static_cast<uint32_t>(kMaxPluginSettingText));
			}
			return rc;
		}
		if (out == nullptr) return OL_ERR_INVALID_ARG;
		if (out->structSize < sizeof(*out)) return OL_ERR_BAD_STRUCT_SIZE;
		out->maxPanelsPerPlugin   = 1024;
		out->maxOverlaysPerPlugin = 256;
		out->maxLayoutPatches     = 256;
		out->maxImageBytes        = 16u * 1024u * 1024u;
		out->maxImagesPerPlugin   = 256;
		out->maxSettingsPerPage   = static_cast<uint32_t>(kMaxPluginPageSettings);
		out->maxTextSinkBytes     = static_cast<uint32_t>(kMaxPluginSettingText);
		return OL_OK;
	}

	static int32_t OL_CALL AddSettingsPage(uint64_t pageId, const ol_uix_settings_page_desc* desc,
	                                       void* userData) noexcept {
		return Self(userData).store_.AddPage(pageId, desc);
	}

	static int32_t OL_CALL RemoveSettingsPage(uint64_t pageId, void* userData) noexcept {
		return Self(userData).store_.RemovePage(pageId);
	}

	static int32_t OL_CALL OpenSettingsPage(uint64_t pageId, void* userData) noexcept {
		return Self(userData).store_.RequestOpenPage(pageId);
	}

	static int32_t OL_CALL DiscardSessionUi(void* userData) noexcept {
		PluginSettingsUiExtBackend& self = Self(userData);
		self.store_.ClearPages();
		return self.host_.discardSessionUi != nullptr ? self.host_.discardSessionUi(self.hostUserData_) : OL_OK;
	}
};

PluginSettingsUiExtBackend::PluginSettingsUiExtBackend(PluginSettingsStore&     store,
                                                       const ol_ui_ext_backend* hostBackend,
                                                       void*                    hostUserData) noexcept
    : store_(store), hostUserData_(hostUserData) {
	if (hostBackend != nullptr) {
		// Only the slots the host's structSize covers whole.
		constexpr size_t kFirstSlot = offsetof(ol_ui_ext_backend, bindCore);
		size_t           covered    = (std::min<size_t>)(hostBackend->structSize, sizeof(host_));
		if (covered > kFirstSlot) {
			covered -= (covered - kFirstSlot) % sizeof(void (*)(void));
			std::memcpy(&host_, hostBackend, covered);
		}
	}

	table_.structSize         = sizeof(table_);
	table_.bindCore           = &Slots::BindCore;
	table_.getLimits          = &Slots::GetLimits;
	table_.addSettingsPage    = &Slots::AddSettingsPage;
	table_.removeSettingsPage = &Slots::RemoveSettingsPage;
	table_.openSettingsPage   = &Slots::OpenSettingsPage;
	// A host that patches or reports widgets without this slot needs the core's own removal on the UI thread.
	if (host_.discardSessionUi != nullptr || (host_.setLayoutOps == nullptr && host_.setWidgetEventMask == nullptr)) {
		table_.discardSessionUi = &Slots::DiscardSessionUi;
	}

	Slots::Wire<&ol_ui_ext_backend::attachChildLayout>(*this);
	Slots::Wire<&ol_ui_ext_backend::getStockPanel>(*this);
	Slots::Wire<&ol_ui_ext_backend::findWidget>(*this);
	Slots::Wire<&ol_ui_ext_backend::setLayoutOps>(*this);
	Slots::Wire<&ol_ui_ext_backend::setWidgetOpacity>(*this);
	Slots::Wire<&ol_ui_ext_backend::setWidgetScale>(*this);
	Slots::Wire<&ol_ui_ext_backend::setWidgetFrame>(*this);
	Slots::Wire<&ol_ui_ext_backend::selectTab>(*this);
	Slots::Wire<&ol_ui_ext_backend::setTabEnabled>(*this);
	Slots::Wire<&ol_ui_ext_backend::getSelectedTab>(*this);
	Slots::Wire<&ol_ui_ext_backend::hitTestAll>(*this);
	Slots::Wire<&ol_ui_ext_backend::getWidgetPath>(*this);
	Slots::Wire<&ol_ui_ext_backend::setPanelFlags>(*this);
	Slots::Wire<&ol_ui_ext_backend::setWidgetEventMask>(*this);
	Slots::Wire<&ol_ui_ext_backend::getDrawApi>(*this);
	Slots::Wire<&ol_ui_ext_backend::setOverlayPlacement>(*this);
	Slots::Wire<&ol_ui_ext_backend::updateImage>(*this);
}

// ---- draft state --------------------------------------------------------------

bool PluginSettingsDraftState::SyncFromStore(const PluginSettingsStore& store) {
	const uint64_t generation = store.Generation();
	if (generation == syncedGeneration) return false;
	std::vector<PluginSettingsPage> next = store.SnapshotPages();
	if (next == pages) {
		syncedGeneration = generation;
		return false;
	}

	std::unordered_map<uint64_t, PageDraft> nextDrafts;
	for (const auto& page : next) {
		PageDraft&                out = nextDrafts[page.pageId];
		const PluginSettingsPage* old = FindPage(pages, page.pageId);
		for (const auto& desc : page.settings) {
			if (desc.kind == OL_SETTING_HEADER) continue;
			const PluginSettingDescriptor* before    = old != nullptr ? FindSetting(*old, desc.key) : nullptr;
			const auto                     oldValues = drafts.find(page.pageId);
			if (before != nullptr && *before == desc && oldValues != drafts.end()) {
				const std::string* committed = Lookup(oldValues->second.committed, desc.key);
				const std::string* staged    = Staged(*this, page.pageId, desc.key);
				if (committed != nullptr && staged != nullptr) {
					out.committed[desc.key] = *committed;
					out.draft[desc.key]     = *staged;
					continue;
				}
			}
			std::string value       = LoadValue(store, page.pageId, desc);
			out.committed[desc.key] = value;
			out.draft[desc.key]     = std::move(value);
		}
	}

	if (editing) {
		const PluginSettingsPage*      oldPage = FindPage(pages, editingPageId);
		const PluginSettingsPage*      newPage = FindPage(next, editingPageId);
		const PluginSettingDescriptor* before  = oldPage != nullptr ? FindSetting(*oldPage, editingKey) : nullptr;
		const PluginSettingDescriptor* after   = newPage != nullptr ? FindSetting(*newPage, editingKey) : nullptr;
		if (before == nullptr || after == nullptr || !(*before == *after)) CancelInlineEdit();
	}

	const auto previous = ActivePageId(*this);
	drafts              = std::move(nextDrafts);
	pages               = std::move(next);
	syncedGeneration    = generation;
	Reselect(*this, previous);
	return true;
}

void PluginSettingsDraftState::ReloadAllValues(const PluginSettingsStore& store) {
	const uint64_t                  generation = store.Generation();
	std::vector<PluginSettingsPage> next       = store.SnapshotPages();

	std::unordered_map<uint64_t, PageDraft> nextDrafts;
	for (const auto& page : next) {
		PageDraft& out = nextDrafts[page.pageId];
		for (const auto& desc : page.settings) {
			if (desc.kind == OL_SETTING_HEADER) continue;
			std::string value       = LoadValue(store, page.pageId, desc);
			out.committed[desc.key] = value;
			out.draft[desc.key]     = std::move(value);
		}
	}

	CancelInlineEdit();
	const auto previous = ActivePageId(*this);
	drafts              = std::move(nextDrafts);
	pages               = std::move(next);
	syncedGeneration    = generation;
	Reselect(*this, previous);
}

bool PluginSettingsDraftState::SelectPageById(uint64_t pageId) noexcept {
	for (size_t i = 0; i < pages.size(); ++i) {
		if (pages[i].pageId != pageId) continue;
		if (i != selectedPageIndex) {
			CancelInlineEdit();
			selectedPageIndex = i;
			paginationIndex   = 0;
		}
		return true;
	}
	return false;
}

bool PluginSettingsDraftState::StepSelectedPage(int delta) noexcept {
	if (pages.size() < 2) return false;
	const size_t next = Wrap(selectedPageIndex, pages.size(), delta);
	if (next == selectedPageIndex) return false;
	CancelInlineEdit();
	selectedPageIndex = next;
	paginationIndex   = 0;
	return true;
}

bool PluginSettingsDraftState::StepPagination(int delta) noexcept {
	const size_t count = PaginationPageCount();
	if (count < 2) return false;
	const size_t next = Wrap(paginationIndex, count, delta);
	if (next == paginationIndex) return false;
	CancelInlineEdit();
	paginationIndex = next;
	return true;
}

bool PluginSettingsDraftState::ToggleShowAdvanced() noexcept {
	CancelInlineEdit();
	showAdvanced = !showAdvanced;
	ClampPagination(*this);
	return showAdvanced;
}

const PluginSettingsPage* PluginSettingsDraftState::ActivePage() const noexcept {
	return selectedPageIndex < pages.size() ? &pages[selectedPageIndex] : nullptr;
}

std::vector<size_t> PluginSettingsDraftState::VisibleSettingIndices() const {
	std::vector<size_t> out;
	if (const PluginSettingsPage* page = ActivePage()) {
		for (size_t i = 0; i < page->settings.size(); ++i) {
			if (IsShown(page->settings[i], showAdvanced)) out.push_back(i);
		}
	}
	return out;
}

const PluginSettingDescriptor* PluginSettingsDraftState::SlotSetting(size_t visibleSlotIndex) const noexcept {
	const PluginSettingsPage* page = ActivePage();
	if (page == nullptr || visibleSlotIndex >= kMaxPluginSettingSlots) return nullptr;
	size_t skip = paginationIndex * kMaxPluginSettingSlots + visibleSlotIndex;
	for (const auto& desc : page->settings) {
		if (!IsShown(desc, showAdvanced)) continue;
		if (skip == 0) return &desc;
		--skip;
	}
	return nullptr;
}

size_t PluginSettingsDraftState::PaginationPageCount() const noexcept {
	const PluginSettingsPage* page = ActivePage();
	if (page == nullptr) return 0;
	const auto shown = static_cast<size_t>(std::count_if(
	    page->settings.begin(), page->settings.end(), [&](const auto& d) { return IsShown(d, showAdvanced); }));
	return shown == 0 ? 1 : (shown + kMaxPluginSettingSlots - 1) / kMaxPluginSettingSlots;
}

bool PluginSettingsDraftState::ActivePageHasAdvancedSettings() const noexcept {
	const PluginSettingsPage* page = ActivePage();
	return page != nullptr && std::any_of(page->settings.begin(), page->settings.end(),
	                                      [](const auto& d) { return (d.flags & OL_SETTING_FLAG_ADVANCED) != 0; });
}

bool PluginSettingsDraftState::IsPageDirty(uint64_t pageId) const noexcept {
	const PluginSettingsPage* page   = FindPage(pages, pageId);
	const auto                values = drafts.find(pageId);
	if (page == nullptr || values == drafts.end()) return false;
	return std::any_of(page->settings.begin(), page->settings.end(),
	                   [&](const auto& d) { return Changed(values->second, d) != nullptr; });
}

bool PluginSettingsDraftState::IsAnyDirty() const noexcept {
	return std::any_of(pages.begin(), pages.end(), [&](const auto& page) { return IsPageDirty(page.pageId); });
}

void PluginSettingsDraftState::DiscardAll() noexcept {
	CancelInlineEdit();
	for (auto& [pageId, page] : drafts) {
		try {
			page.draft = page.committed;
		} catch (...) {
			page.draft.clear(); // a missing staged value reads as the committed one
		}
	}
}

void PluginSettingsDraftState::ResetActivePageToDefaults() {
	CancelInlineEdit();
	const PluginSettingsPage* page = ActivePage();
	if (page == nullptr) return;
	for (const auto& desc : page->settings) {
		if (desc.kind == OL_SETTING_HEADER || (desc.flags & OL_SETTING_FLAG_READONLY) != 0 || !desc.hasDefault) continue;
		drafts[page->pageId].draft[desc.key] = desc.defaultValue;
	}
}

bool PluginSettingsDraftState::ToggleBool(size_t visibleSlotIndex) {
	const PluginSettingDescriptor* desc = EditableSlot(*this, visibleSlotIndex);
	if (desc == nullptr || desc->kind != OL_SETTING_BOOL) return false;
	(void)CommitInlineEdit();
	const uint64_t pageId             = ActivePage()->pageId;
	const bool     on                 = StagedValue(*this, pageId, *desc) == "true";
	drafts[pageId].draft[desc->key] = on ? "false" : "true";
	return true;
}

bool PluginSettingsDraftState::StepSetting(size_t visibleSlotIndex, int delta) {
	const PluginSettingDescriptor* desc = EditableSlot(*this, visibleSlotIndex);
	if (desc == nullptr || delta == 0) return false;
	const uint32_t kind = desc->kind;
	if (kind != OL_SETTING_INT && kind != OL_SETTING_FLOAT && kind != OL_SETTING_CHOICE && kind != OL_SETTING_COLOR
	    && kind != OL_SETTING_HOTKEY) {
		return false;
	}
	(void)CommitInlineEdit();
	const uint64_t    pageId  = ActivePage()->pageId;
	const std::string current = StagedValue(*this, pageId, *desc);

	ConfigValue v;
	bool        parsed = Parse(kind, current, v);
	// An unparseable typed number steps from the committed value instead.
	if (!parsed && (kind == OL_SETTING_INT || kind == OL_SETTING_FLOAT)) {
		if (const auto it = drafts.find(pageId); it != drafts.end()) {
			const std::string* committed = Lookup(it->second.committed, desc->key);
			parsed                       = committed != nullptr && Parse(kind, *committed, v);
		}
		if (!parsed) parsed = Parse(kind, FallbackValue(*desc), v);
		if (!parsed) v = ConfigValue {};
	}

	const bool ranged = desc->maxValue > desc->minValue;
	switch (kind) {
	case OL_SETTING_INT: {
		const int64_t step = desc->step > 0 ? (std::max<int64_t>)(1, SaturateToInt(desc->step)) : 1;
		v.type             = ConfigType::Int;
		v.i = SaturatingAdd(v.i, SaturateToInt(static_cast<double>(step) * static_cast<double>(delta)));
		if (ranged) {
			const int64_t low  = SaturateToInt(std::ceil(desc->minValue));
			const int64_t high = SaturateToInt(std::floor(desc->maxValue));
			if (low <= high) v.i = std::clamp(v.i, low, high);
		}
		break;
	}
	case OL_SETTING_FLOAT: {
		const double step = desc->step > 0 ? desc->step : 0.1;
		v.type            = ConfigType::Float;
		v.f               = Tidy(v.f + step * static_cast<double>(delta));
		if (ranged) v.f = std::clamp(v.f, desc->minValue, desc->maxValue);
		if (!std::isfinite(v.f)) return false;
		break;
	}
	case OL_SETTING_CHOICE: {
		if (desc->choices.empty()) return false;
		std::optional<size_t> at;
		const auto            it = std::find(desc->choices.begin(), desc->choices.end(), v.s);
		if (parsed && it != desc->choices.end()) at = static_cast<size_t>(it - desc->choices.begin());
		v.type = ConfigType::String;
		v.s    = desc->choices[Cycle(at, desc->choices.size(), delta)];
		break;
	}
	case OL_SETTING_COLOR: {
		std::optional<size_t> at;
		for (size_t i = 0; parsed && i < std::size(kColorPresets); ++i) {
			if (v.i == static_cast<int64_t>(kColorPresets[i])) at = i;
		}
		v.type = ConfigType::Int;
		v.i    = static_cast<int64_t>(kColorPresets[Cycle(at, std::size(kColorPresets), delta)]);
		break;
	}
	default: {
		std::optional<size_t> at;
		for (size_t i = 0; parsed && i < std::size(kHotkeyNames); ++i) {
			if (v.s == kHotkeyNames[i]) at = i;
		}
		v.type = ConfigType::String;
		v.s    = kHotkeyNames[Cycle(at, std::size(kHotkeyNames), delta)];
		break;
	}
	}

	std::string next = FormatConfigValue(v);
	if (SameText(kind, current, next)) return false;
	drafts[pageId].draft[desc->key] = std::move(next);
	return true;
}

bool PluginSettingsDraftState::IsFreeEntrySetting(const PluginSettingDescriptor& desc) noexcept {
	return desc.kind == OL_SETTING_STRING
	       || ((desc.kind == OL_SETTING_INT || desc.kind == OL_SETTING_FLOAT) && desc.step == 0.0);
}

bool PluginSettingsDraftState::BeginInlineEdit(size_t visibleSlotIndex) {
	const PluginSettingDescriptor* desc = EditableSlot(*this, visibleSlotIndex);
	if (desc == nullptr || !IsFreeEntrySetting(*desc)) return false;
	(void)CommitInlineEdit();
	const uint64_t pageId = ActivePage()->pageId;
	std::string    text   = StagedValue(*this, pageId, *desc);
	if (ConfigValue v; desc->kind == OL_SETTING_STRING && Parse(desc->kind, text, v)) text = std::move(v.s);
	editingKey    = desc->key;
	editBuffer    = std::move(text);
	editingPageId = pageId;
	editing       = true;
	return true;
}

bool PluginSettingsDraftState::AppendInlineEditChar(char ch) {
	const auto c = static_cast<unsigned char>(ch);
	if (!editing || c < 0x20 || c > 0x7E || editBuffer.size() >= kMaxPluginInlineEditLen) return false;
	editBuffer.push_back(ch);
	return true;
}

void PluginSettingsDraftState::BackspaceInlineEdit() {
	if (!editing) return;
	// One whole UTF-8 sequence.
	while (!editBuffer.empty()) {
		const auto c = static_cast<unsigned char>(editBuffer.back());
		editBuffer.pop_back();
		if ((c & 0xC0) != 0x80) break;
	}
}

bool PluginSettingsDraftState::CommitInlineEdit() {
	if (!editing) return false;
	const PluginSettingsPage*      page = FindPage(pages, editingPageId);
	const PluginSettingDescriptor* desc = page != nullptr ? FindSetting(*page, editingKey) : nullptr;
	if (desc == nullptr) {
		CancelInlineEdit();
		return false;
	}
	drafts[editingPageId].draft[editingKey] =
	    desc->kind == OL_SETTING_STRING ? Quote(editBuffer) : Trimmed(editBuffer);
	CancelInlineEdit();
	return true;
}

void PluginSettingsDraftState::CancelInlineEdit() noexcept {
	editing       = false;
	editingPageId = 0;
	editingKey.clear();
	editBuffer.clear();
}

bool PluginSettingsDraftState::SetDraftValueDirect(uint64_t pageId, std::string_view key, std::string rawTomlOrText) {
	const PluginSettingsPage*      page = FindPage(pages, pageId);
	const PluginSettingDescriptor* desc = page != nullptr ? FindSetting(*page, key) : nullptr;
	if (desc == nullptr || (desc->flags & OL_SETTING_FLAG_READONLY) != 0) return false;
	if (editing && editingPageId == pageId && editingKey == key) CancelInlineEdit();
	drafts[pageId].draft[desc->key] = std::move(rawTomlOrText);
	return true;
}

std::string PluginSettingsDraftState::FormatSettingDisplayValue(const PluginSettingsPage&      page,
                                                                const PluginSettingDescriptor& desc) const {
	if (desc.kind == OL_SETTING_HEADER) return {};
	if (editing && editingPageId == page.pageId && editingKey == desc.key) return editBuffer + "_";
	std::string text = StagedValue(*this, page.pageId, desc);
	ConfigValue v;
	if (!Parse(desc.kind, text, v)) return text;
	switch (desc.kind) {
	case OL_SETTING_STRING:
	case OL_SETTING_HOTKEY: return v.s;
	case OL_SETTING_CHOICE: {
		const auto it = std::find(desc.choices.begin(), desc.choices.end(), v.s);
		const auto at = static_cast<size_t>(it - desc.choices.begin());
		return it != desc.choices.end() && at < desc.choiceLabels.size() ? desc.choiceLabels[at] : v.s;
	}
	case OL_SETTING_COLOR: {
		char hex[8];
		std::snprintf(hex, sizeof(hex), "#%06X", static_cast<unsigned>(v.i & 0xFFFFFF));
		return hex;
	}
	default: return text;
	}
}

bool PluginSettingsDraftState::Validate(std::string& outError) const {
	outError.clear();
	for (const auto& page : pages) {
		const auto values = drafts.find(page.pageId);
		if (values == drafts.end()) continue;
		for (const auto& desc : page.settings) {
			const std::string* staged = Changed(values->second, desc);
			if (staged == nullptr) continue;
			if (const std::string problem = Problem(desc, *staged); !problem.empty()) {
				outError = "'" + DisplayName(desc) + "' " + problem + ".";
				return false;
			}
		}
	}
	return true;
}

bool PluginSettingsDraftState::ApplyDirty(const PluginSettingsStore& store, bool& outAnyRestartRequired,
                                          std::string& outError) {
	outAnyRestartRequired = false;
	outError.clear();
	(void)CommitInlineEdit();
	if (!Validate(outError)) return false;

	struct Change {
		std::string key;
		std::string label;
		std::string value;
		bool        restart = false;
	};
	struct PageChanges {
		uint64_t            pageId = 0;
		std::string         title;
		std::vector<Change> changes;
	};
	// Copied first: an apply runs plugin code, and a stale page is dropped from the state.
	std::vector<PageChanges> batches;
	for (const auto& page : pages) {
		const auto values = drafts.find(page.pageId);
		if (values == drafts.end()) continue;
		PageChanges batch {page.pageId, page.title, {}};
		for (const auto& desc : page.settings) {
			if (const std::string* staged = Changed(values->second, desc)) {
				batch.changes.push_back(
				    {desc.key, DisplayName(desc), *staged, (desc.flags & OL_SETTING_FLAG_RESTART) != 0});
			}
		}
		if (!batch.changes.empty()) batches.push_back(std::move(batch));
	}

	for (const auto& batch : batches) {
		bool      stale   = false;
		ol_result failure = OL_OK;
		for (const auto& change : batch.changes) {
			const ol_result rc =
			    store.SendSettingsAction(batch.pageId, OL_SETTINGS_APPLY, change.key.c_str(), change.value.c_str());
			if (rc == OL_ERR_STALE_HANDLE) {
				stale = true;
				break;
			}
			if (rc != OL_OK) {
				failure  = rc;
				outError = "Could not apply '" + change.label + "' (error " + std::to_string(rc) + ").";
				break;
			}
		}
		// A refused value dropped the batch: nothing is written, so there is nothing to finish.
		if (!stale && failure == OL_OK) {
			const ol_result rc = store.SendSettingsAction(batch.pageId, OL_SETTINGS_APPLY, nullptr, nullptr);
			if (rc == OL_ERR_STALE_HANDLE) {
				stale = true;
			} else if (rc != OL_OK) {
				failure  = rc;
				outError = "Could not apply '" + batch.title + "' (error " + std::to_string(rc) + ").";
			}
		}
		if (stale) {
			DropPage(*this, batch.pageId);
			continue;
		}
		if (failure != OL_OK) return false;
		for (const auto& change : batch.changes) {
			drafts[batch.pageId].committed[change.key] = change.value;
			outAnyRestartRequired                     = outAnyRestartRequired || change.restart;
		}
	}
	return true;
}

} // namespace openloader::core::settings_ui
