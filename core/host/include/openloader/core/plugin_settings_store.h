#pragma once

#include <openloader/api/plugin_call_gate.h>
#include <openloader/host/backend/ui_ext.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace openloader::core::settings_ui {

struct PluginSettingDescriptor {
	uint32_t                 kind = OL_SETTING_HEADER;
	std::string              key;
	std::string              label;
	std::string              help;
	double                   minValue = 0.0;
	double                   maxValue = 0.0;
	double                   step     = 0.0;
	std::vector<std::string> choices;
	std::vector<std::string> choiceLabels;
	uint32_t                 flags = 0;
	std::string              defaultValue;
	bool                     hasDefault = false;

	bool operator==(const PluginSettingDescriptor&) const = default;
};

struct PluginSettingsPage {
	uint64_t                             pageId = 0;
	std::string                          title;
	std::vector<PluginSettingDescriptor> settings;

	bool operator==(const PluginSettingsPage&) const = default;
};

inline constexpr size_t kMaxPluginSettingSlots  = 12;
inline constexpr size_t kMaxPluginPageSettings  = 256;
inline constexpr size_t kMaxPluginSettingText   = 4096; // TOML value text, both ways
inline constexpr size_t kMaxPluginInlineEditLen = 256;

// The host's copy of the registered pages and the core hooks; any thread.
class PluginSettingsStore {
public:
	PluginSettingsStore()                                      = default;
	PluginSettingsStore(const PluginSettingsStore&)            = delete;
	PluginSettingsStore& operator=(const PluginSettingsStore&) = delete;

	// Returns after running hook calls of the previous binding finished; the caller's own are not waited for.
	ol_result BindCore(const ol_ui_ext_core_hooks* hooks, void* coreContext) noexcept;

	ol_result AddPage(uint64_t pageId, const ol_uix_settings_page_desc* desc) noexcept;
	ol_result RemovePage(uint64_t pageId) noexcept;
	ol_result RequestOpenPage(uint64_t pageId) noexcept;
	[[nodiscard]] std::optional<uint64_t> ConsumePendingOpenPage() noexcept;
	void SetCanOpenPanel(std::function<bool()> fn) noexcept;
	void ClearPages() noexcept;

	[[nodiscard]] uint64_t Generation() const noexcept { return generation_.load(); }
	[[nodiscard]] std::vector<PluginSettingsPage> SnapshotPages() const;
	[[nodiscard]] bool HasPages() const noexcept;

	// outTomlText is empty unless OL_OK.
	ol_result QuerySettingValue(uint64_t pageId, std::string_view key, std::string& outTomlText) const noexcept;
	ol_result SendSettingsAction(uint64_t pageId, uint32_t action, const char* key,
	                             const char* valueText) const noexcept;

private:
	template <class F>
	ol_result WithHooks(F&& call) const noexcept;

	mutable std::mutex              pagesMutex_;
	std::vector<PluginSettingsPage> pages_;
	std::optional<uint64_t>         pendingOpenPageId_;
	std::function<bool()>           canOpenPanel_;
	std::atomic<uint64_t>           generation_ {0};

	mutable std::mutex          hooksMutex_;
	ol_ui_ext_core_hooks        coreHooks_ {};
	void*                       coreContext_ = nullptr;
	uint64_t                    hookBinding_ = 0;
	mutable api::PluginCallGate hookCalls_; // by binding
};

// ol_ui_ext_backend over a store for the settings slots and an optional host backend for the rest.
class PluginSettingsUiExtBackend {
public:
	// The store and hostUserData must outlive this object; the host table is copied.
	explicit PluginSettingsUiExtBackend(PluginSettingsStore&       store,
	                                    const ol_ui_ext_backend*   hostBackend  = nullptr,
	                                    void*                      hostUserData = nullptr) noexcept;
	PluginSettingsUiExtBackend(const PluginSettingsUiExtBackend&)            = delete;
	PluginSettingsUiExtBackend& operator=(const PluginSettingsUiExtBackend&) = delete;

	[[nodiscard]] const ol_ui_ext_backend* Table() const noexcept { return &table_; }
	[[nodiscard]] void* UserData() noexcept { return this; }

private:
	struct Slots;

	PluginSettingsStore& store_;
	ol_ui_ext_backend    host_ {};
	void*                hostUserData_ = nullptr;
	ol_ui_ext_backend    table_ {};
};

// The options page's staged edits, as TOML value text; UI thread only.
struct PluginSettingsDraftState {
	struct PageDraft {
		std::unordered_map<std::string, std::string> committed;
		std::unordered_map<std::string, std::string> draft;
	};

	std::vector<PluginSettingsPage>         pages;
	uint64_t                                syncedGeneration  = 0;
	size_t                                  selectedPageIndex = 0;
	size_t                                  paginationIndex   = 0;
	bool                                    showAdvanced      = false;
	std::unordered_map<uint64_t, PageDraft> drafts;

	bool        editing       = false;
	uint64_t    editingPageId = 0;
	std::string editingKey;
	std::string editBuffer;

	// True when the page list changed; unsaved edits of unchanged settings are kept.
	bool SyncFromStore(const PluginSettingsStore& store);
	void ReloadAllValues(const PluginSettingsStore& store);

	bool SelectPageById(uint64_t pageId) noexcept;
	bool StepSelectedPage(int delta) noexcept;
	bool StepPagination(int delta) noexcept;
	bool ToggleShowAdvanced() noexcept; // returns the new showAdvanced

	[[nodiscard]] const PluginSettingsPage* ActivePage() const noexcept;
	// All shown settings of the active page, across paginations.
	[[nodiscard]] std::vector<size_t> VisibleSettingIndices() const;
	// visibleSlotIndex is the on-screen slot, 0..kMaxPluginSettingSlots-1, of the current pagination.
	[[nodiscard]] const PluginSettingDescriptor* SlotSetting(size_t visibleSlotIndex) const noexcept;
	[[nodiscard]] size_t PaginationPageCount() const noexcept;
	[[nodiscard]] bool ActivePageHasAdvancedSettings() const noexcept;

	[[nodiscard]] bool IsPageDirty(uint64_t pageId) const noexcept;
	[[nodiscard]] bool IsAnyDirty() const noexcept;
	void DiscardAll() noexcept;
	void ResetActivePageToDefaults();

	bool ToggleBool(size_t visibleSlotIndex);
	bool StepSetting(size_t visibleSlotIndex, int delta);

	[[nodiscard]] static bool IsFreeEntrySetting(const PluginSettingDescriptor& desc) noexcept;
	bool BeginInlineEdit(size_t visibleSlotIndex);
	bool AppendInlineEditChar(char ch);
	void BackspaceInlineEdit();
	bool CommitInlineEdit();
	void CancelInlineEdit() noexcept;
	bool SetDraftValueDirect(uint64_t pageId, std::string_view key, std::string rawTomlOrText);

	[[nodiscard]] std::string FormatSettingDisplayValue(const PluginSettingsPage&      page,
	                                                    const PluginSettingDescriptor& desc) const;

	// Checks every changed setting of all pages against the staged values; an open inline edit is not included.
	[[nodiscard]] bool Validate(std::string& outError) const;
	// Commits an open inline edit, validates, then sends nothing unless everything is valid.
	bool ApplyDirty(const PluginSettingsStore& store, bool& outAnyRestartRequired, std::string& outError);
};

} // namespace openloader::core::settings_ui
