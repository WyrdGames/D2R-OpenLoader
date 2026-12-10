#pragma once

/*
 * Open API v1 UI service (OL_SERVICE_UI, id 200).
 *
 * Panels, widgets, UI modes and viewport, driven through ol_ui_backend.
 * All functions are UI-thread only unless marked ANY.
 *
 * Table calls answer OL_ERR_WRONG_THREAD off the UI thread once SetUiThread
 * named one (default: unset, no check). Once OnPluginUnload swept a plugin,
 * createPanel from that plugin answers OL_ERR_STALE_HANDLE. No backend
 * function is called with the lock held: a backend may call back in.
 */

#include <openloader/presentation.h>
#include <openloader/host/backend/ui.h>

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_set>
#include <string>
#include <unordered_map>
#include <vector>

namespace openloader::frontend::v1 {

class UiService {
public:
    UiService();
    ~UiService();
    UiService(const UiService&) = delete;
    UiService& operator=(const UiService&) = delete;

    void SetBackend(const ol_ui_backend* backend, void* userData);
    bool HasBackend() const;
    /* post queues a task for that thread; panels of an off-thread unload are destroyed through it. */
    void SetUiThread(std::thread::id id, std::function<void(std::function<void()>)> post);
    bool OnUiThread() const;

    const ol_ui_api* Table() const noexcept { return &table_; }

    void OnPluginUnload(ol_plugin plugin);

    void SetViewport(int32_t w, int32_t h);
    void SetUiModes(uint64_t modes);

    /* Host side: declare a widget at '/'-separated path inside panel (from
     * the panel's layout). findWidget resolves only declared widgets.
     * OL_ERR_STALE_HANDLE for an unknown panel, OL_ERR_CONFLICT when the path
     * is already declared in that panel. */
    ol_result RegisterWidget(ol_panel panel, const char* path, uint32_t kind,
                             ol_rect rect, ol_widget* outWidget);

    ol_result FindPanel(ol_plugin self, const char* name, ol_panel* outPanel);
    ol_result CreatePanel(ol_plugin self, const ol_panel_desc* desc, ol_panel* outPanel);
    ol_result DestroyPanel(ol_plugin self, ol_panel panel);
    ol_result SetPanelVisible(ol_plugin self, ol_panel panel, int32_t visible);
    ol_result GetPanelVisible(ol_plugin self, ol_panel panel, int32_t* outVisible);

    ol_result FindWidget(ol_plugin self, ol_panel panel, const char* path, ol_widget* outWidget);
    ol_result GetWidgetState(ol_plugin self, ol_widget widget, ol_widget_state* out);
    ol_result SetWidgetVisible(ol_plugin self, ol_widget widget, int32_t visible);
    ol_result SetWidgetEnabled(ol_plugin self, ol_widget widget, int32_t enabled);
    ol_result SetWidgetRect(ol_plugin self, ol_widget widget, ol_rect rect);
    ol_result SetWidgetTextColor(ol_plugin self, ol_widget widget, ol_color color);
    ol_result GetWidgetText(ol_plugin self, ol_widget widget, char* buffer,
                            size_t capacity, size_t* outLength);
    ol_result SetWidgetText(ol_plugin self, ol_widget widget, const char* text);
    ol_result SetWidgetImage(ol_plugin self, ol_widget widget,
                             const char* imagePath, uint32_t frame);
    ol_result HitTest(ol_plugin self, int32_t x, int32_t y, ol_widget* outWidget);
    ol_result GetUiModes(ol_plugin self, uint64_t* outModes);
    ol_result GetViewport(ol_plugin self, int32_t* outWidth, int32_t* outHeight);

private:
    struct PanelRecord {
        uint64_t          handle = 0;
        uint64_t          plugin = 0;
        std::optional<ol_ui_panel_id> backendId; // empty while createPanel runs
        std::string       name;
        int32_t           visible = 0;
    };

    struct WidgetRecord {
        uint64_t  handle = 0;
        uint64_t  panel = 0;
        std::string path;
        ol_widget_state state {};
        std::string text;
    };

    struct Backend {
        const ol_ui_backend* table = nullptr;
        void*                userData = nullptr;
    };

    Backend CurrentBackend() const;
    PanelRecord* FindPanelRecord(uint64_t handle);
    WidgetRecord* FindWidgetRecord(uint64_t handle);

    mutable std::mutex              mutex_;
    Backend                         backend_;
    std::vector<PanelRecord>        panels_;
    std::vector<WidgetRecord>       widgets_;
    std::unordered_set<uint64_t>    closedPlugins_;
    std::thread::id                 uiThread_ {};
    std::function<void(std::function<void()>)> postToUi_;
    uint64_t                        nextPanel_ = 1;
    uint64_t                        nextWidget_ = 1;
    int32_t                         viewportW_ = 0;
    int32_t                         viewportH_ = 0;
    uint64_t                        uiModes_ = 0;
    ol_ui_api                       table_;
};

} // namespace openloader::frontend::v1
