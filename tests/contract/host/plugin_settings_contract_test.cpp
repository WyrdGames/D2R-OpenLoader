// Plugin settings pages: the real UI-ext service and OpenServices over PluginSettingsStore and the options
// page's draft state. Host-neutral. One case per run.

#include "open_services.h"

#include <openloader/api/ol_dispatch.h>
#include <openloader/client/ui_ext.h>
#include <openloader/core/plugin_settings_store.h>
#include <openloader/ui_ext/ui_ext_service.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using openloader::core::OpenServices;
using openloader::core::settings_ui::kMaxPluginInlineEditLen;
using openloader::core::settings_ui::kMaxPluginPageSettings;
using openloader::core::settings_ui::kMaxPluginSettingSlots;
using openloader::core::settings_ui::kMaxPluginSettingText;
using openloader::core::settings_ui::PluginSettingDescriptor;
using openloader::core::settings_ui::PluginSettingsDraftState;
using openloader::core::settings_ui::PluginSettingsStore;
using openloader::core::settings_ui::PluginSettingsUiExtBackend;
using openloader::ui_ext::ConfigType;
using openloader::ui_ext::ConfigValue;

int g_fail = 0;

void Check(bool condition, const char* text, int line) {
	if (!condition) {
		std::fprintf(stderr, "FAIL line %d: %s\n", line, text);
		++g_fail;
	}
}

#define CHECK(cond) Check((cond), #cond, __LINE__)

constexpr ol_plugin kOwner {7};
constexpr ol_plugin kSibling {8};

// The plugins' config tables, per plugin.
struct Tables {
	std::map<std::pair<uint64_t, std::string>, ConfigValue> values;
	std::vector<std::pair<uint64_t, std::string>>           writes;
	std::vector<std::vector<std::string>>                   batches; // the keys of each setBatch
	ol_result                                               setResult = OL_OK;
	std::function<void()>                                   onSet; // runs before a write, once
};

class FakeConfig final : public openloader::ui_ext::UiExtConfig {
public:
	explicit FakeConfig(Tables& tables) : tables_(tables) {}

	ol_result get(uint64_t plugin, const std::string& key, ConfigValue& out) noexcept override {
		const auto it = tables_.values.find({plugin, key});
		if (it == tables_.values.end()) return OL_ERR_NOT_FOUND;
		out = it->second;
		return OL_OK;
	}

	ol_result set(uint64_t plugin, const std::string& key, const ConfigValue& value) noexcept override {
		if (tables_.onSet) std::exchange(tables_.onSet, {})();
		if (tables_.setResult != OL_OK) return tables_.setResult;
		tables_.values[{plugin, key}] = value;
		tables_.writes.emplace_back(plugin, key);
		return OL_OK;
	}

	ol_result setBatch(uint64_t owner, const std::vector<std::pair<std::string, ConfigValue>>& entries) noexcept override {
		std::vector<std::string> keys;
		for (const auto& entry : entries) keys.push_back(entry.first);
		tables_.batches.push_back(std::move(keys));
		return UiExtConfig::setBatch(owner, entries);
	}

private:
	Tables& tables_;
};

struct Applied {
	std::vector<ol_event_settings> events;
};

void OL_CALL OnApplied(const ol_event* event, void* userData) OL_NOEXCEPT {
	ol_event_settings copy {};
	std::memcpy(&copy, event, sizeof(copy));
	static_cast<Applied*>(userData)->events.push_back(copy);
}

// The host's UI thread queue.
struct UiQueue {
	std::mutex                         mutex;
	std::vector<std::function<void()>> tasks;

	openloader::core::UiThread Binding() {
		return {std::this_thread::get_id(), [this](std::function<void()> task) {
			        std::lock_guard lock(mutex);
			        tasks.push_back(std::move(task));
		        }};
	}
	void Run() {
		std::vector<std::function<void()>> queued;
		{
			std::lock_guard lock(mutex);
			queued.swap(tasks);
		}
		for (auto& task : queued) task();
	}
};

// The session, the services and the settings store, wired as HostSession wires them.
struct Stack {
	openloader::api::OlSession    session;
	UiQueue                       ui;
	Tables                        tables;
	PluginSettingsStore           store;
	PluginSettingsUiExtBackend    backend {store};
	Applied                       owner;
	Applied                       sibling;
	std::unique_ptr<OpenServices> services;
	const ol_ui_ext_api*          ext = nullptr;

	explicit Stack(std::function<std::string(uint64_t)> ownerName = {}) {
		services = std::make_unique<OpenServices>(session.Table(), session.Phase());
		services->Connect(session);
		services->SetUiExtConfig(std::make_unique<FakeConfig>(tables));
		if (ownerName) services->SetUiExtOwnerNameResolver(std::move(ownerName));
		CHECK(services->BindUiExt(backend.Table(), backend.UserData(), ui.Binding()) == OL_OK);
		const void* table = nullptr;
		CHECK(services->Query(OL_SERVICE_UI_EXT, OL_UI_EXT_VERSION, &table) == OL_OK);
		ext = static_cast<const ol_ui_ext_api*>(table);
		Subscribe(kOwner, owner);
		Subscribe(kSibling, sibling);
	}

	void Subscribe(ol_plugin plugin, Applied& into) {
		ol_subscription sub {};
		CHECK(session.Events().Subscribe(plugin, OL_EVENT_SETTINGS_APPLIED, OL_THREAD_ANY, 0, OnApplied, &into, &sub)
		      == OL_OK);
	}
};

ol_uix_setting_desc Setting(uint32_t kind, const char* key, const char* label, const char* def = nullptr,
                            uint32_t flags = 0) {
	ol_uix_setting_desc out {};
	out.structSize   = sizeof(out);
	out.kind         = kind;
	out.key          = key;
	out.label        = label;
	out.defaultValue = def;
	out.flags        = flags;
	return out;
}

ol_uix_setting_desc Ranged(uint32_t kind, const char* key, const char* label, const char* def, double min, double max,
                           double step, uint32_t flags = 0) {
	ol_uix_setting_desc out = Setting(kind, key, label, def, flags);
	out.minValue            = min;
	out.maxValue            = max;
	out.step                = step;
	return out;
}

const char* const kChoices[]      = {"small", "large"};
const char* const kChoiceLabels[] = {"Small", "Large"};

ol_uix_setting_desc Choice(const char* key, const char* label, const char* def, uint32_t flags = 0) {
	ol_uix_setting_desc out = Setting(OL_SETTING_CHOICE, key, label, def, flags);
	out.choices             = kChoices;
	out.choiceLabels        = kChoiceLabels;
	out.choiceCount         = 2;
	return out;
}

// Slot numbers of AllKinds() while advanced settings are hidden.
enum Slot : size_t {
	kHeader = 0,
	kBool,
	kStepInt,
	kFreeInt,
	kStepFloat,
	kFreeFloat,
	kChoice,
	kString,
	kColor,
	kHotkey,
	kReadonly,
	kRestart,
};

// One of every kind and flag; 13 shown without the advanced one, so two paginations.
std::vector<ol_uix_setting_desc> AllKinds() {
	return {
	    Setting(OL_SETTING_HEADER, nullptr, "General"),
	    Setting(OL_SETTING_BOOL, "on", "Enabled", "false"),
	    Ranged(OL_SETTING_INT, "count", "Count", "3", 1, 10, 2),
	    Ranged(OL_SETTING_INT, "free", "Free Count", "5", 1, 100, 0),
	    Ranged(OL_SETTING_FLOAT, "alpha", "Alpha", "0.1", 0, 1, 0.1),
	    Ranged(OL_SETTING_FLOAT, "scale", "Scale", "1.5", 1, 100, 0),
	    Choice("mode", "Mode", "\"small\""),
	    Setting(OL_SETTING_STRING, "name", "Name", "\"abc\""),
	    Setting(OL_SETTING_COLOR, "color", "Color", "0xFF00FF00"),
	    Setting(OL_SETTING_HOTKEY, "hotkey", "Hotkey", "\"F12\""),
	    Setting(OL_SETTING_BOOL, "locked", "Locked", "true", OL_SETTING_FLAG_READONLY),
	    Setting(OL_SETTING_BOOL, "restart", "Needs Restart", "false", OL_SETTING_FLAG_RESTART),
	    Setting(OL_SETTING_BOOL, "extra", "Extra", "false"),
	    Setting(OL_SETTING_BOOL, "advanced", "Advanced", "true", OL_SETTING_FLAG_ADVANCED),
	};
}

ol_uix_settings_page_desc PageDesc(const std::vector<ol_uix_setting_desc>& settings, const char* title) {
	ol_uix_settings_page_desc out {};
	out.structSize   = sizeof(out);
	out.title        = title;
	out.settingCount = static_cast<uint32_t>(settings.size());
	out.settings     = settings.data();
	return out;
}

ol_settings_page Register(Stack& s, ol_plugin plugin, const std::vector<ol_uix_setting_desc>& settings,
                          const char* title = "Page") {
	const ol_uix_settings_page_desc desc = PageDesc(settings, title);
	ol_settings_page                page {};
	CHECK(s.ext->registerSettingsPage(plugin, &desc, &page) == OL_OK);
	CHECK(page.value != 0);
	return page;
}

std::string Draft(const PluginSettingsDraftState& state, ol_settings_page page, const char* key) {
	const auto values = state.drafts.find(page.value);
	if (values == state.drafts.end()) return "<no page>";
	const auto it = values->second.draft.find(key);
	return it != values->second.draft.end() ? it->second : "<no key>";
}

std::string Committed(const PluginSettingsDraftState& state, ol_settings_page page, const char* key) {
	const auto values = state.drafts.find(page.value);
	if (values == state.drafts.end()) return "<no page>";
	const auto it = values->second.committed.find(key);
	return it != values->second.committed.end() ? it->second : "<no key>";
}

void TypeText(PluginSettingsDraftState& state, const std::string& text) {
	for (size_t i = 0; i < kMaxPluginInlineEditLen && !state.editBuffer.empty(); ++i) state.BackspaceInlineEdit();
	for (const char c : text) CHECK(state.AppendInlineEditChar(c));
}

void test_registration_multi_kind() {
	Stack                    s;
	const auto               settings = AllKinds();
	const ol_settings_page   page     = Register(s, kOwner, settings, "All Kinds");
	const auto               pages    = s.store.SnapshotPages();
	CHECK(s.store.HasPages() && pages.size() == 1);
	if (pages.size() != 1) return;
	CHECK(pages[0].pageId == page.value && pages[0].title == "All Kinds");
	CHECK(pages[0].settings.size() == settings.size());
	if (pages[0].settings.size() != settings.size()) return;
	for (size_t i = 0; i < settings.size(); ++i) {
		const PluginSettingDescriptor& got = pages[0].settings[i];
		CHECK(got.kind == settings[i].kind);
		CHECK(got.label == settings[i].label);
		CHECK(got.key == (settings[i].key != nullptr ? settings[i].key : ""));
		CHECK(got.flags == settings[i].flags);
		CHECK(got.hasDefault == (settings[i].defaultValue != nullptr));
	}
	CHECK(pages[0].settings[kChoice].choices == (std::vector<std::string> {"small", "large"}));
	CHECK(pages[0].settings[kChoice].choiceLabels == (std::vector<std::string> {"Small", "Large"}));
	CHECK(pages[0].settings[kStepInt].step == 2 && pages[0].settings[kFreeInt].step == 0);

	CHECK(!PluginSettingsDraftState::IsFreeEntrySetting(pages[0].settings[kStepInt]));
	CHECK(PluginSettingsDraftState::IsFreeEntrySetting(pages[0].settings[kFreeInt]));
	CHECK(!PluginSettingsDraftState::IsFreeEntrySetting(pages[0].settings[kStepFloat]));
	CHECK(PluginSettingsDraftState::IsFreeEntrySetting(pages[0].settings[kFreeFloat]));
	CHECK(PluginSettingsDraftState::IsFreeEntrySetting(pages[0].settings[kString]));
	for (const size_t i : {size_t {kBool}, size_t {kChoice}, size_t {kColor}, size_t {kHotkey}}) {
		CHECK(!PluginSettingsDraftState::IsFreeEntrySetting(pages[0].settings[i]));
	}

	PluginSettingsDraftState state;
	CHECK(state.SyncFromStore(s.store) && !state.SyncFromStore(s.store));
	CHECK(!state.IsAnyDirty());
	const auto* active = state.ActivePage();
	CHECK(active != nullptr);
	if (active == nullptr) return;
	CHECK(state.FormatSettingDisplayValue(*active, active->settings[kChoice]) == "Small");
	CHECK(state.FormatSettingDisplayValue(*active, active->settings[kString]) == "abc");
	CHECK(state.FormatSettingDisplayValue(*active, active->settings[kColor]) == "#00FF00");
	CHECK(state.FormatSettingDisplayValue(*active, active->settings[kHotkey]) == "F12");
	CHECK(state.FormatSettingDisplayValue(*active, active->settings[kHeader]).empty());

	// Each control changes only its own kinds.
	CHECK(!state.ToggleBool(kHeader) && !state.StepSetting(kHeader, 1) && !state.BeginInlineEdit(kHeader));
	CHECK(!state.ToggleBool(kReadonly) && !state.StepSetting(kReadonly, 1) && !state.BeginInlineEdit(kReadonly));
	CHECK(!state.StepSetting(kBool, 1) && !state.BeginInlineEdit(kBool) && !state.ToggleBool(kStepInt));
	CHECK(!state.BeginInlineEdit(kStepInt) && !state.BeginInlineEdit(kChoice) && !state.StepSetting(kString, 1));
	CHECK(!state.IsAnyDirty());

	CHECK(state.ToggleBool(kBool) && Draft(state, page, "on") == "true");
	CHECK(state.StepSetting(kStepInt, 1) && Draft(state, page, "count") == "5");
	CHECK(state.StepSetting(kStepInt, 10) && Draft(state, page, "count") == "10");
	CHECK(!state.StepSetting(kStepInt, 1));
	CHECK(state.StepSetting(kStepFloat, 1) && state.StepSetting(kStepFloat, 1) && Draft(state, page, "alpha") == "0.3");
	CHECK(state.StepSetting(kChoice, 1) && Draft(state, page, "mode") == "\"large\"");
	CHECK(state.StepSetting(kChoice, 1) && Draft(state, page, "mode") == "\"small\"");
	CHECK(state.StepSetting(kColor, 1) && state.StepSetting(kHotkey, 1));
	CHECK(Draft(state, page, "hotkey") == "\"Home\"");
	CHECK(state.IsPageDirty(page.value));

	CHECK(state.BeginInlineEdit(kString) && state.editing && state.editBuffer == "abc");
	CHECK(!state.AppendInlineEditChar('\n') && !state.AppendInlineEditChar('\t'));
	TypeText(state, "say \"hi\" \\o/");
	CHECK(state.CommitInlineEdit() && !state.editing && !state.CommitInlineEdit());
	CHECK(state.FormatSettingDisplayValue(*state.ActivePage(), state.ActivePage()->settings[kString]) == "say \"hi\" \\o/");
	CHECK(s.tables.writes.empty() && s.owner.events.empty());
}

void test_registration_rejects() {
	Stack s;
	const auto rejected = [&](std::vector<ol_uix_setting_desc> settings, ol_result expected, int line) {
		const ol_uix_settings_page_desc desc = PageDesc(settings, "Bad");
		ol_settings_page                page {99};
		const ol_result                 rc = s.ext->registerSettingsPage(kOwner, &desc, &page);
		if (rc != expected) std::fprintf(stderr, "got %d\n", static_cast<int>(rc));
		Check(rc == expected, "registration result", line);
		Check(!s.store.HasPages(), "no page after a rejection", line);
	};
#define REJECTED(expected, ...) rejected({__VA_ARGS__}, expected, __LINE__)
	const auto ok  = Setting(OL_SETTING_BOOL, "k", "K", "false");
	const double nan = std::numeric_limits<double>::quiet_NaN();
	const double inf = std::numeric_limits<double>::infinity();
	REJECTED(OL_ERR_INVALID_ARG, ok, Setting(OL_SETTING_INT, "k", "Duplicate"));
	REJECTED(OL_ERR_INVALID_ARG, Ranged(OL_SETTING_INT, "k", "K", nullptr, 10, 1, 1));
	REJECTED(OL_ERR_INVALID_ARG, Ranged(OL_SETTING_FLOAT, "k", "K", nullptr, 1, 0, 0));
	REJECTED(OL_ERR_INVALID_ARG, Ranged(OL_SETTING_FLOAT, "k", "K", nullptr, nan, 1, 0));
	REJECTED(OL_ERR_INVALID_ARG, Ranged(OL_SETTING_FLOAT, "k", "K", nullptr, 0, inf, 0));
	REJECTED(OL_ERR_INVALID_ARG, Ranged(OL_SETTING_INT, "k", "K", nullptr, 0, 10, -1));
	REJECTED(OL_ERR_INVALID_ARG, Ranged(OL_SETTING_INT, "k", "K", "999", 1, 100, 0));
	REJECTED(OL_ERR_INVALID_ARG, Ranged(OL_SETTING_FLOAT, "k", "K", "abc", 1, 100, 0));
	REJECTED(OL_ERR_INVALID_ARG, Choice("k", "K", "\"medium\""));
	REJECTED(OL_ERR_INVALID_ARG, Setting(OL_SETTING_CHOICE, "k", "No choices"));
	REJECTED(OL_ERR_INVALID_ARG, Setting(OL_SETTING_BOOL, "k", "K", "yes"));
	REJECTED(OL_ERR_INVALID_ARG, Setting(OL_SETTING_BOOL, "k", nullptr));
	REJECTED(OL_ERR_INVALID_ARG, Setting(OL_SETTING_BOOL, nullptr, "K"));
	REJECTED(OL_ERR_INVALID_ARG, Setting(OL_SETTING_BOOL, "", "K"));
	REJECTED(OL_ERR_INVALID_ARG, Setting(OL_SETTING_HOTKEY + 1, "k", "K"));
	REJECTED(OL_ERR_INVALID_ARG, Setting(OL_SETTING_BOOL, "k", "K", nullptr, 0x80u));
#undef REJECTED

	const std::vector<ol_uix_setting_desc> one {ok};
	ol_uix_settings_page_desc              desc = PageDesc(one, "Bad");
	ol_settings_page                       page {};
	desc.settingCount = 0;
	CHECK(s.ext->registerSettingsPage(kOwner, &desc, &page) == OL_ERR_INVALID_ARG);
	desc       = PageDesc(one, "Bad");
	desc.flags = 1;
	CHECK(s.ext->registerSettingsPage(kOwner, &desc, &page) == OL_ERR_INVALID_ARG);
	desc            = PageDesc(one, "Bad");
	desc.structSize = 4;
	CHECK(s.ext->registerSettingsPage(kOwner, &desc, &page) == OL_ERR_BAD_STRUCT_SIZE);
	CHECK(!s.store.HasPages());
}

void test_registration_limits() {
	Stack s;
	ol_uix_limits limits {};
	limits.structSize = sizeof(limits);
	CHECK(s.backend.Table()->getLimits(&limits, s.backend.UserData()) == OL_OK);
	CHECK(limits.maxSettingsPerPage == kMaxPluginPageSettings);
	CHECK(limits.maxTextSinkBytes == kMaxPluginSettingText);

	// A host cannot promise more than the store takes.
	ol_ui_ext_backend generous {};
	generous.structSize = sizeof(generous);
	generous.getLimits  = [](ol_uix_limits* out, void*) OL_NOEXCEPT -> int32_t {
		out->maxSettingsPerPage = 1024;
		out->maxTextSinkBytes   = 65536;
		return OL_OK;
	};
	PluginSettingsStore        store;
	PluginSettingsUiExtBackend adapter {store, &generous, nullptr};
	ol_uix_limits              clamped {};
	clamped.structSize = sizeof(clamped);
	CHECK(adapter.Table()->getLimits(&clamped, adapter.UserData()) == OL_OK);
	CHECK(clamped.maxSettingsPerPage == 256 && clamped.maxTextSinkBytes == 4096);

	std::vector<std::string> keys;
	for (size_t i = 0; i <= limits.maxSettingsPerPage; ++i) keys.push_back("k" + std::to_string(i));
	std::vector<ol_uix_setting_desc> settings;
	for (const auto& key : keys) settings.push_back(Setting(OL_SETTING_BOOL, key.c_str(), key.c_str(), "false"));

	const ol_uix_settings_page_desc tooMany = PageDesc(settings, "Too many");
	ol_settings_page                page {};
	CHECK(s.ext->registerSettingsPage(kOwner, &tooMany, &page) == OL_ERR_LIMIT);
	CHECK(!s.store.HasPages());

	settings.pop_back();
	(void)Register(s, kOwner, settings, "Full");
	const auto pages = s.store.SnapshotPages();
	CHECK(pages.size() == 1 && pages[0].settings.size() == limits.maxSettingsPerPage);
}

void test_registration_table_type_mismatch() {
	Stack s;
	ConfigValue text;
	text.type = ConfigType::String;
	text.s    = "seven";
	s.tables.values[{kOwner.value, "free"}] = text;
	const auto                      settings = AllKinds();
	const ol_uix_settings_page_desc desc     = PageDesc(settings, "Mismatch");
	ol_settings_page                page {};
	CHECK(s.ext->registerSettingsPage(kOwner, &desc, &page) == OL_ERR_TYPE_MISMATCH);
	CHECK(!s.store.HasPages());
	// Another plugin's table does not matter, and a FLOAT setting accepts an integer.
	ConfigValue integer;
	integer.type = ConfigType::Int;
	integer.i    = 4;
	s.tables.values = {{{kSibling.value, "free"}, text}, {{kOwner.value, "scale"}, integer}};
	(void)Register(s, kOwner, settings);
}

void test_title_fallback() {
	const auto settings = AllKinds();
	{
		Stack s([](uint64_t owner) { return "Display " + std::to_string(owner); });
		const auto untitled = Register(s, kOwner, settings, nullptr);
		const auto titled   = Register(s, kSibling, settings, "My Title");
		const auto pages    = s.store.SnapshotPages();
		CHECK(pages.size() == 2);
		if (pages.size() != 2) return;
		CHECK(pages[0].pageId == untitled.value && pages[0].title == "Display 7");
		CHECK(pages[1].pageId == titled.value && pages[1].title == "My Title");
	}
	{
		Stack s([](uint64_t) { return std::string(); });
		(void)Register(s, kOwner, settings, nullptr);
		const auto pages = s.store.SnapshotPages();
		CHECK(pages.size() == 1 && pages[0].title == "Plugin Settings");
	}
	{
		Stack s;
		(void)Register(s, kOwner, settings, nullptr);
		const auto pages = s.store.SnapshotPages();
		CHECK(pages.size() == 1 && pages[0].title == "Plugin Settings");
	}
}

void test_pagination() {
	Stack                    s;
	const auto               settings = AllKinds();
	const ol_settings_page   page     = Register(s, kOwner, settings);
	PluginSettingsDraftState state;
	CHECK(state.SyncFromStore(s.store));
	CHECK(state.ActivePageHasAdvancedSettings() && !state.showAdvanced);
	CHECK(state.VisibleSettingIndices().size() == 13);
	CHECK(state.PaginationPageCount() == 2);
	for (size_t i = 0; i < kMaxPluginSettingSlots; ++i) CHECK(state.SlotSetting(i) != nullptr);
	CHECK(state.SlotSetting(kMaxPluginSettingSlots) == nullptr);
	CHECK(state.SlotSetting(0)->label == "General" && state.SlotSetting(kRestart)->key == "restart");

	CHECK(state.StepPagination(1) && state.paginationIndex == 1);
	CHECK(state.SlotSetting(0) != nullptr && state.SlotSetting(0)->key == "extra");
	CHECK(state.SlotSetting(1) == nullptr);
	CHECK(state.ToggleShowAdvanced() && state.VisibleSettingIndices().size() == 14);
	CHECK(state.SlotSetting(1) != nullptr && state.SlotSetting(1)->key == "advanced");
	CHECK(state.ToggleBool(1) && Draft(state, page, "advanced") == "false");
	CHECK(state.StepPagination(1) && state.paginationIndex == 0);
	CHECK(state.StepPagination(-1) && state.paginationIndex == 1);
	CHECK(!state.ToggleShowAdvanced() && state.paginationIndex == 1 && state.SlotSetting(1) == nullptr);
	// The hidden setting keeps its edit and still applies.
	CHECK(state.IsPageDirty(page.value));
	bool        restart = false;
	std::string error;
	CHECK(state.ApplyDirty(s.store, restart, error) && s.tables.writes.size() == 1);

	CHECK(state.StepPagination(1) && state.paginationIndex == 0);
	const std::vector<ol_uix_setting_desc> one {settings[kBool]};
	const ol_settings_page                 small = Register(s, kSibling, one);
	CHECK(state.SyncFromStore(s.store) && state.SelectPageById(small.value) && state.PaginationPageCount() == 1);
	CHECK(!state.StepPagination(1));
}

void test_validate_blocks_apply() {
	Stack                    s;
	const auto               settings = AllKinds();
	const ol_settings_page   page     = Register(s, kOwner, settings);
	const ol_settings_page   other    = Register(s, kSibling, settings);
	PluginSettingsDraftState state;
	CHECK(state.SyncFromStore(s.store));

	// Valid edits on both pages: an invalid value anywhere must still write none of them.
	CHECK(state.ToggleBool(kBool));
	CHECK(state.SetDraftValueDirect(other.value, "on", "true"));

	const auto blocked = [&](const char* key, const char* value, const char* message, int line) {
		const std::string before = Draft(state, page, key);
		Check(state.SetDraftValueDirect(page.value, key, value), "draft set", line);
		std::string error;
		Check(!state.Validate(error), "validate fails", line);
		if (error != message) std::fprintf(stderr, "error: %s\n", error.c_str());
		Check(error == message, "validate message", line);
		bool        restart = true;
		std::string applyError;
		Check(!state.ApplyDirty(s.store, restart, applyError), "apply fails", line);
		Check(applyError == message && !restart, "apply message", line);
		Check(s.tables.writes.empty(), "no write", line);
		Check(s.owner.events.empty() && s.sibling.events.empty(), "no event", line);
		Check(state.IsPageDirty(page.value) && state.IsPageDirty(other.value), "edits kept", line);
		Check(state.SetDraftValueDirect(page.value, key, before), "restore", line);
	};
	blocked("free", "999", "'Free Count' must be between 1 and 100.", __LINE__);
	blocked("free", "0", "'Free Count' must be between 1 and 100.", __LINE__);
	blocked("free", "abc", "'Free Count' must be a whole number.", __LINE__);
	blocked("free", "1.5", "'Free Count' must be a whole number.", __LINE__);
	blocked("free", "", "'Free Count' must be a whole number.", __LINE__);
	blocked("scale", "999", "'Scale' must be between 1 and 100.", __LINE__);
	blocked("scale", "abc", "'Scale' must be a number.", __LINE__);
	blocked("scale", "nan", "'Scale' must be a number.", __LINE__);
	blocked("mode", "\"medium\"", "'Mode' must be one of the listed choices.", __LINE__);
	blocked("mode", "medium", "'Mode' must be one of the listed choices.", __LINE__);
	blocked("on", "maybe", "'Enabled' must be true or false.", __LINE__);
	blocked("hotkey", "\"\"", "'Hotkey' must name a hotkey.", __LINE__);
	const std::string tooLong = "\"" + std::string(kMaxPluginSettingText, 'x') + "\"";
	const std::string longMessage =
	    "'Name' is longer than " + std::to_string(kMaxPluginSettingText) + " bytes.";
	blocked("name", tooLong.c_str(), longMessage.c_str(), __LINE__);

	// Typed text goes through the inline edit, which ApplyDirty commits before it validates.
	CHECK(state.BeginInlineEdit(kFreeInt));
	TypeText(state, "999");
	std::string error;
	CHECK(state.Validate(error)); // an open edit is not part of Validate
	bool restart = false;
	CHECK(!state.ApplyDirty(s.store, restart, error) && error == "'Free Count' must be between 1 and 100.");
	CHECK(!state.editing && Draft(state, page, "free") == "999" && s.tables.writes.empty());
	CHECK(s.owner.events.empty() && s.sibling.events.empty());
	CHECK(state.BeginInlineEdit(kFreeFloat));
	TypeText(state, "abc");
	CHECK(state.CommitInlineEdit());
	CHECK(state.SetDraftValueDirect(page.value, "free", "7"));
	CHECK(!state.ApplyDirty(s.store, restart, error) && error == "'Scale' must be a number.");
	CHECK(s.tables.writes.empty());

	// A read-only value cannot be staged, and the core refuses it too.
	CHECK(!state.SetDraftValueDirect(page.value, "locked", "false"));
	CHECK(!state.ToggleBool(kReadonly) && Draft(state, page, "locked") == "true");
	CHECK(!state.SetDraftValueDirect(page.value, "nope", "1"));
	CHECK(!state.SetDraftValueDirect(12345, "on", "true"));
	CHECK(s.store.SendSettingsAction(page.value, OL_SETTINGS_APPLY, "locked", "false") == OL_ERR_DENIED);
	CHECK(s.store.SendSettingsAction(page.value, OL_SETTINGS_APPLY, "free", "999") == OL_ERR_INVALID_ARG);
	CHECK(s.store.SendSettingsAction(page.value, OL_SETTINGS_APPLY, "mode", "\"medium\"") == OL_ERR_INVALID_ARG);
	CHECK(s.store.SendSettingsAction(page.value, OL_SETTINGS_APPLY, "nope", "1") == OL_ERR_NOT_FOUND);
	CHECK(s.tables.writes.empty() && s.owner.events.empty());

	// Once everything is valid the same state applies.
	CHECK(state.SetDraftValueDirect(page.value, "scale", "2.5"));
	CHECK(state.ApplyDirty(s.store, restart, error) && error.empty() && !state.IsAnyDirty());
	CHECK(s.tables.writes.size() == 4 && s.owner.events.size() == 1 && s.sibling.events.size() == 1);
}

void test_discard_reverts() {
	Stack                    s;
	const auto               settings = AllKinds();
	const ol_settings_page   page     = Register(s, kOwner, settings);
	const ol_settings_page   other    = Register(s, kSibling, settings);
	PluginSettingsDraftState state;
	CHECK(state.SyncFromStore(s.store));
	const auto committed = state.drafts[page.value].committed;
	const auto othersOld = state.drafts[other.value].committed;

	CHECK(state.ToggleBool(kBool) && state.StepSetting(kStepInt, 1) && state.StepSetting(kChoice, 1));
	CHECK(state.SetDraftValueDirect(page.value, "free", "999"));
	CHECK(state.SetDraftValueDirect(page.value, "scale", "abc"));
	CHECK(state.SetDraftValueDirect(other.value, "mode", "\"medium\""));
	CHECK(state.BeginInlineEdit(kString));
	TypeText(state, "half typed");
	CHECK(state.IsAnyDirty() && state.editing);

	state.DiscardAll();
	CHECK(!state.IsAnyDirty() && !state.editing && state.editBuffer.empty());
	CHECK(state.drafts[page.value].draft == committed);
	CHECK(state.drafts[other.value].draft == othersOld);
	std::string error = "stale";
	CHECK(state.Validate(error) && error.empty());
	bool restart = true;
	CHECK(state.ApplyDirty(s.store, restart, error) && !restart);
	CHECK(s.tables.writes.empty() && s.owner.events.empty() && s.sibling.events.empty());
}

void test_apply_persists_and_targets_owner() {
	Stack                    s;
	const auto               settings = AllKinds();
	const ol_settings_page   page     = Register(s, kOwner, settings);
	const ol_settings_page   other    = Register(s, kSibling, settings);
	PluginSettingsDraftState state;
	CHECK(state.SyncFromStore(s.store) && state.SelectPageById(page.value));

	CHECK(state.ToggleBool(kBool));
	CHECK(state.BeginInlineEdit(kFreeInt));
	TypeText(state, " 42 ");
	CHECK(state.BeginInlineEdit(kFreeFloat)); // commits the open edit
	CHECK(Draft(state, page, "free") == "42");
	TypeText(state, "3");
	CHECK(state.CommitInlineEdit());
	CHECK(state.StepSetting(kChoice, 1));
	CHECK(state.BeginInlineEdit(kString));
	TypeText(state, "hello");

	bool        restart = true;
	std::string error;
	CHECK(state.ApplyDirty(s.store, restart, error)); // commits the string edit
	CHECK(error.empty() && !restart && !state.editing && !state.IsAnyDirty());

	const auto at = [&](const char* key) -> ConfigValue { return s.tables.values[{kOwner.value, key}]; };
	CHECK(s.tables.writes.size() == 5);
	CHECK(at("on").type == ConfigType::Bool && at("on").b);
	CHECK(at("free").type == ConfigType::Int && at("free").i == 42);
	CHECK(at("scale").type == ConfigType::Float && at("scale").f == 3.0);
	CHECK(at("mode").type == ConfigType::String && at("mode").s == "large");
	CHECK(at("name").type == ConfigType::String && at("name").s == "hello");
	for (const auto& [plugin, key] : s.tables.writes) CHECK(plugin == kOwner.value);

	CHECK(s.sibling.events.empty());
	CHECK(s.owner.events.size() == 1);
	if (s.owner.events.size() == 1) {
		const ol_event_settings& ev = s.owner.events[0];
		CHECK(ev.header.eventId == OL_EVENT_SETTINGS_APPLIED);
		CHECK(ev.header.source.value == 0 && ev.header.sequence != 0);
		CHECK(ev.page.value == page.value && ev.action == OL_SETTINGS_APPLY && ev.changed == 5);
	}

	// Nothing changed: nothing is sent.
	CHECK(state.ApplyDirty(s.store, restart, error) && s.owner.events.size() == 1 && s.tables.writes.size() == 5);

	// A RESTART setting asks for a restart, and the other page's event goes to its owner only.
	CHECK(state.ToggleBool(kRestart));
	CHECK(state.SetDraftValueDirect(other.value, "count", "7"));
	CHECK(state.ApplyDirty(s.store, restart, error) && restart);
	CHECK(s.owner.events.size() == 2 && s.sibling.events.size() == 1);
	if (s.sibling.events.size() == 1) {
		CHECK(s.sibling.events[0].page.value == other.value && s.sibling.events[0].changed == 1);
	}

	// A fresh state reads the persisted values back.
	PluginSettingsDraftState fresh;
	CHECK(fresh.SyncFromStore(s.store) && !fresh.IsAnyDirty());
	CHECK(Committed(fresh, page, "on") == "true");
	CHECK(Committed(fresh, page, "free") == "42");
	CHECK(Committed(fresh, page, "scale") == "3.0");
	CHECK(Committed(fresh, page, "mode") == "\"large\"");
	CHECK(Committed(fresh, page, "name") == "\"hello\"");
	CHECK(Committed(fresh, page, "restart") == "true");
	CHECK(Committed(fresh, page, "count") == "3");
	CHECK(Committed(fresh, other, "count") == "7");
	CHECK(Committed(fresh, other, "free") == "5");
}

void test_apply_reports_write_failure() {
	Stack                    s;
	const ol_settings_page   page = Register(s, kOwner, AllKinds());
	PluginSettingsDraftState state;
	CHECK(state.SyncFromStore(s.store));
	CHECK(state.ToggleBool(kBool));
	s.tables.setResult  = OL_ERR_INTERNAL;
	bool        restart = false;
	std::string error;
	CHECK(!state.ApplyDirty(s.store, restart, error));
	CHECK(error == "Could not apply 'Page' (error " + std::to_string(OL_ERR_INTERNAL) + ").");
	CHECK(state.IsPageDirty(page.value) && s.owner.events.empty());
	s.tables.setResult = OL_OK;
	CHECK(state.ApplyDirty(s.store, restart, error) && s.owner.events.size() == 1 && !state.IsAnyDirty());

	// The second value is refused: the first is not written either, and no event fires.
	CHECK(state.ToggleBool(kBool) && state.SetDraftValueDirect(page.value, "free", "8"));
	ConfigValue text;
	text.type                                = ConfigType::String;
	text.s                                   = "seven";
	s.tables.values[{kOwner.value, "free"}]  = text;
	const size_t writes                      = s.tables.writes.size();
	const size_t batches                     = s.tables.batches.size();
	CHECK(!state.ApplyDirty(s.store, restart, error));
	CHECK(error == "Could not apply 'Free Count' (error " + std::to_string(OL_ERR_TYPE_MISMATCH) + ").");
	CHECK(s.tables.writes.size() == writes && s.tables.batches.size() == batches && s.owner.events.size() == 1);
	CHECK((s.tables.values[{kOwner.value, "on"}].b));
	CHECK(Draft(state, page, "on") == "false" && Committed(state, page, "on") == "true");

	s.tables.values.erase({kOwner.value, "free"});
	CHECK(state.ApplyDirty(s.store, restart, error) && !state.IsAnyDirty());
	CHECK(s.tables.batches.size() == batches + 1);
	CHECK((s.tables.batches.back() == std::vector<std::string> {"on", "free"}));
	CHECK(s.owner.events.size() == 2 && s.owner.events.back().changed == 2);
}

void test_reset_to_defaults() {
	Stack s;
	ConfigValue five;
	five.type = ConfigType::Int;
	five.i    = 9;
	s.tables.values[{kOwner.value, "count"}] = five;
	const ol_settings_page   page = Register(s, kOwner, AllKinds());
	PluginSettingsDraftState state;
	CHECK(state.SyncFromStore(s.store) && Committed(state, page, "count") == "9");
	state.ResetActivePageToDefaults();
	CHECK(Draft(state, page, "count") == "3" && state.IsPageDirty(page.value));
	CHECK(s.tables.writes.empty());
	bool        restart = false;
	std::string error;
	CHECK(state.ApplyDirty(s.store, restart, error));
	CHECK((s.tables.values[{kOwner.value, "count"}].i == 3));
}

void test_remove_page_drops_drafts() {
	Stack                            s;
	const auto                       settings = AllKinds();
	const ol_settings_page           first    = Register(s, kOwner, settings, "First");
	const ol_settings_page           second   = Register(s, kSibling, settings, "Second");
	const ol_settings_page           third    = Register(s, kOwner, settings, "Third");
	PluginSettingsDraftState         state;
	CHECK(state.SyncFromStore(s.store) && state.pages.size() == 3);

	// An edit on an untouched page survives, as does the selection, while another page goes.
	CHECK(state.SetDraftValueDirect(first.value, "on", "true"));
	CHECK(state.SelectPageById(third.value) && state.StepPagination(1));
	CHECK(s.ext->removeSettingsPage(kSibling, second) == OL_OK);
	CHECK(state.SyncFromStore(s.store) && state.pages.size() == 2);
	CHECK(state.ActivePage()->pageId == third.value && state.paginationIndex == 1);
	CHECK(Draft(state, first, "on") == "true" && Draft(state, second, "on") == "<no page>");

	// The last, selected page goes mid-edit: index clamped, edit cancelled, pagination reset.
	CHECK(state.StepPagination(1) && state.BeginInlineEdit(kString));
	TypeText(state, "lost");
	CHECK(state.StepPagination(1) && !state.editing); // paging cancels too
	CHECK(state.StepPagination(1) && state.BeginInlineEdit(kString) && state.editing);
	CHECK(s.ext->removeSettingsPage(kOwner, third) == OL_OK);
	CHECK(state.SyncFromStore(s.store));
	CHECK(!state.editing && state.editBuffer.empty() && state.editingPageId == 0);
	CHECK(state.pages.size() == 1 && state.selectedPageIndex == 0 && state.paginationIndex == 0);
	CHECK(state.ActivePage()->pageId == first.value && !state.StepSelectedPage(1));
	CHECK(!state.SelectPageById(third.value));

	std::string out = "stale";
	CHECK(s.store.QuerySettingValue(third.value, "on", out) == OL_ERR_STALE_HANDLE && out.empty());
	CHECK(s.store.SendSettingsAction(third.value, OL_SETTINGS_APPLY, "on", "true") == OL_ERR_STALE_HANDLE);
	CHECK(s.ext->removeSettingsPage(kOwner, third) == OL_ERR_STALE_HANDLE);
	CHECK(s.ext->removeSettingsPage(kSibling, first) == OL_ERR_DENIED);

	CHECK(s.ext->removeSettingsPage(kOwner, first) == OL_OK);
	CHECK(state.SyncFromStore(s.store));
	CHECK(state.pages.empty() && state.drafts.empty() && state.ActivePage() == nullptr);
	CHECK(state.PaginationPageCount() == 0 && state.SlotSetting(0) == nullptr);
	CHECK(!state.ToggleBool(0) && !state.StepSetting(0, 1) && !state.BeginInlineEdit(0) && !state.CommitInlineEdit());
	CHECK(!state.IsAnyDirty() && !s.store.HasPages() && s.tables.writes.empty());
}

void test_stale_page_during_apply() {
	for (const bool offThread : {false, true}) {
		Stack                    s;
		const auto               settings = AllKinds();
		const ol_settings_page   page     = Register(s, kOwner, settings);
		const ol_settings_page   other    = Register(s, kSibling, settings);
		PluginSettingsDraftState state;
		CHECK(state.SyncFromStore(s.store));
		CHECK(state.SetDraftValueDirect(page.value, "on", "true"));
		CHECK(state.SetDraftValueDirect(page.value, "free", "8"));
		CHECK(state.SetDraftValueDirect(other.value, "on", "true"));

		// The plugin goes away while the first of its values is being written.
		s.tables.onSet = [&] {
			if (offThread) {
				std::thread([&] { s.session.DetachPlugin(kOwner); }).join();
			} else {
				CHECK(s.ext->removeSettingsPage(kOwner, page) == OL_OK);
			}
		};
		bool        restart = false;
		std::string error;
		CHECK(state.ApplyDirty(s.store, restart, error) && error.empty());
		CHECK(state.pages.size() == 1 && state.pages[0].pageId == other.value);
		CHECK(state.drafts.count(page.value) == 0 && !state.IsAnyDirty());
		CHECK(s.owner.events.empty() && s.sibling.events.size() == 1);
		CHECK((s.tables.values[{kSibling.value, "on"}].b));
		CHECK(s.tables.writes.size() == 3); // the running batch of two and the sibling's
		s.ui.Run();
		CHECK(s.store.SnapshotPages().size() == 1);
		(void)state.SyncFromStore(s.store);
		CHECK(state.pages.size() == 1);
	}
}

void test_closed_plugin_is_refused() {
	Stack                  s;
	const auto             settings = AllKinds();
	const ol_settings_page page     = Register(s, kOwner, settings);
	const ol_settings_page other    = Register(s, kSibling, settings);
	std::string            out;
	CHECK(s.store.QuerySettingValue(page.value, "on", out) == OL_OK && out == "false");

	s.session.DetachPlugin(kOwner); // as a faulted plugin is closed
	const auto pages = s.store.SnapshotPages();
	CHECK(pages.size() == 1 && pages[0].pageId == other.value);
	CHECK(s.store.SendSettingsAction(page.value, OL_SETTINGS_APPLY, "on", "true") == OL_ERR_STALE_HANDLE);
	CHECK(s.store.SendSettingsAction(page.value, OL_SETTINGS_APPLY, nullptr, nullptr) == OL_ERR_STALE_HANDLE);
	CHECK(s.store.SendSettingsAction(page.value, OL_SETTINGS_RESET, nullptr, nullptr) == OL_ERR_STALE_HANDLE);
	CHECK(s.store.QuerySettingValue(page.value, "on", out) == OL_ERR_STALE_HANDLE && out.empty());
	CHECK(s.tables.writes.empty() && s.owner.events.empty());

	const ol_uix_settings_page_desc desc = PageDesc(settings, "Again");
	ol_settings_page                again {};
	CHECK(s.ext->registerSettingsPage(kOwner, &desc, &again) == OL_ERR_STALE_HANDLE);
	CHECK(s.store.SnapshotPages().size() == 1);
	CHECK(s.store.SendSettingsAction(other.value, OL_SETTINGS_APPLY, "on", "true") == OL_OK);
}

void test_off_thread_close_removes_on_ui_thread() {
	Stack                    s;
	const ol_settings_page   page = Register(s, kOwner, AllKinds());
	PluginSettingsDraftState state;
	CHECK(state.SyncFromStore(s.store) && state.BeginInlineEdit(kString));
	std::thread([&] { s.session.DetachPlugin(kOwner); }).join();
	// The host is told on its own thread, but the page answers nothing meanwhile.
	CHECK(s.store.HasPages());
	CHECK(s.store.SendSettingsAction(page.value, OL_SETTINGS_APPLY, "on", "true") == OL_ERR_STALE_HANDLE);
	s.ui.Run();
	CHECK(!s.store.HasPages());
	CHECK(state.SyncFromStore(s.store) && !state.editing && state.pages.empty() && state.drafts.empty());
}

void test_open_page_requests() {
	Stack                  s;
	const ol_settings_page page = Register(s, kOwner, AllKinds());
	CHECK(!s.store.ConsumePendingOpenPage());
	CHECK(s.ext->openSettingsPage(kOwner, page) == OL_OK);
	CHECK(s.store.ConsumePendingOpenPage() == page.value);
	CHECK(!s.store.ConsumePendingOpenPage());
	CHECK(s.ext->openSettingsPage(kSibling, page) == OL_ERR_DENIED);
	CHECK(s.ext->openSettingsPage(kOwner, ol_settings_page {999}) == OL_ERR_STALE_HANDLE);

	s.store.SetCanOpenPanel([] { return false; });
	CHECK(s.ext->openSettingsPage(kOwner, page) == OL_ERR_UNAVAILABLE);
	CHECK(!s.store.ConsumePendingOpenPage());
	s.store.SetCanOpenPanel({});

	CHECK(s.ext->openSettingsPage(kOwner, page) == OL_OK);
	CHECK(s.ext->removeSettingsPage(kOwner, page) == OL_OK);
	CHECK(!s.store.ConsumePendingOpenPage());
}

void test_unbind_withdraws_hooks_and_pages() {
	Stack                    s;
	const ol_settings_page   page = Register(s, kOwner, AllKinds());
	PluginSettingsDraftState state;
	CHECK(state.SyncFromStore(s.store) && state.ToggleBool(kBool));
	CHECK(s.services->BindUiExt(nullptr, nullptr, s.ui.Binding()) == OL_OK);
	CHECK(!s.store.HasPages());
	std::string out;
	CHECK(s.store.QuerySettingValue(page.value, "on", out) == OL_ERR_UNAVAILABLE);
	CHECK(s.store.SendSettingsAction(page.value, OL_SETTINGS_APPLY, "on", "true") == OL_ERR_UNAVAILABLE);
	// Applying drafts of the old binding writes nothing and reports the failure.
	bool        restart = false;
	std::string error;
	CHECK(!state.ApplyDirty(s.store, restart, error) && !error.empty());
	CHECK(s.tables.writes.empty() && s.owner.events.empty());

	// A host without discardSessionUi: once the queue's post is cleared, teardown neither posts nor waits.
	ol_ui_ext_backend host {};
	host.structSize   = sizeof(host);
	host.setLayoutOps = [](const char*, const ol_uix_patch_op*, uint32_t, uint32_t* failed, void*) OL_NOEXCEPT -> int32_t {
		*failed = 0;
		return OL_OK;
	};
	PluginSettingsStore        store;
	PluginSettingsUiExtBackend adapter {store, &host, nullptr};
	CHECK(adapter.Table()->discardSessionUi == nullptr);
	CHECK(s.services->BindUiExt(adapter.Table(), adapter.UserData(), s.ui.Binding()) == OL_OK);
	(void)Register(s, kOwner, AllKinds());
	CHECK(store.HasPages());
	s.services->ClearUiThreadPost();
	std::thread([&] { CHECK(s.services->BindUiExt(nullptr, nullptr, {}) == OL_OK); }).join();
	CHECK(s.ui.tasks.empty());
}

} // namespace

int main(int argc, char** argv) {
	const std::vector<std::pair<const char*, void (*)()>> cases {
	    {"registration_multi_kind", test_registration_multi_kind},
	    {"registration_rejects", test_registration_rejects},
	    {"registration_limits", test_registration_limits},
	    {"registration_table_type_mismatch", test_registration_table_type_mismatch},
	    {"title_fallback", test_title_fallback},
	    {"pagination", test_pagination},
	    {"validate_blocks_apply", test_validate_blocks_apply},
	    {"discard_reverts", test_discard_reverts},
	    {"apply_persists_and_targets_owner", test_apply_persists_and_targets_owner},
	    {"apply_reports_write_failure", test_apply_reports_write_failure},
	    {"reset_to_defaults", test_reset_to_defaults},
	    {"remove_page_drops_drafts", test_remove_page_drops_drafts},
	    {"stale_page_during_apply", test_stale_page_during_apply},
	    {"closed_plugin_is_refused", test_closed_plugin_is_refused},
	    {"off_thread_close_removes_on_ui_thread", test_off_thread_close_removes_on_ui_thread},
	    {"open_page_requests", test_open_page_requests},
	    {"unbind_withdraws_hooks_and_pages", test_unbind_withdraws_hooks_and_pages},
	};
	const char* filter = argc > 1 ? argv[1] : nullptr;
	bool        ran    = false;
	for (const auto& [name, fn] : cases) {
		if (filter == nullptr || std::strcmp(filter, name) == 0) {
			std::fprintf(stderr, "--- %s ---\n", name);
			fn();
			ran = true;
		}
	}
	if (!ran) {
		std::fprintf(stderr, "unknown case '%s'\n", filter);
		return 2;
	}
	std::fprintf(stderr, "%s\n", g_fail == 0 ? "passed" : "FAILED");
	return g_fail == 0 ? 0 : 1;
}
