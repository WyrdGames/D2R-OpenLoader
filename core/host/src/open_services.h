#pragma once

#include <openloader/api.h>
#include <openloader/core/ui_thread.h>
#include <openloader/dev_session.h>
#include <openloader/host/backend/ui.h>
#include <openloader/host/backend/ui_ext.h>
#include <openloader/frontend/v1/overlay_service.h>
#include <openloader/frontend/v1/ui_service.h>
#include <openloader/net.h>
#include <openloader/render_audio/render_audio_service.h>
#include <openloader/session_policy.h>
#include <openloader/ui_ext/ui_ext_service.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace openloader::api {
class OlSession;
}

namespace openloader::core {

struct ServiceTable {
	const void* table   = nullptr;
	uint32_t    version = 0;
};

struct DevSessionCallbacks {
	void* userData = nullptr;
	bool (*isInGame)(void* userData) noexcept = nullptr;
	bool (*isDebugModeEnabled)(void* userData) noexcept = nullptr;
	ol_result (*executeConsoleCommand)(void* userData, const char* command) noexcept = nullptr;
	bool (*isUiThread)(void* userData) noexcept = nullptr;
};

// The service tables OpenLoaderCore serves to Open API plugins.
class OpenServices : private ui_ext::UiExtEvents {
public:
	// One log line (OL_LOG_*) from a service; may be empty.
	using LogFn = std::function<void(uint32_t level, const char* line)>;
	using DevSessionCallbacks = openloader::core::DevSessionCallbacks;

	OpenServices(const ol_core_api& core, uint32_t phase, LogFn log = {});
	~OpenServices();
	OpenServices(const OpenServices&)            = delete;
	OpenServices& operator=(const OpenServices&) = delete;

	// Lets the session stop the services' calls into a plugin it closes, and wait for the running ones before it
	// reclaims the plugin. The session outlives this object.
	void Connect(api::OlSession& session);
	// The session phase (OL_PHASE_*) the services' thread rules follow.
	void SetPhase(uint32_t phase) noexcept;
	// Serves the UI tables over the host's backend; their calls must come from ui.id. Until
	// then OL_SERVICE_UI answers UNSUPPORTED. A null backend withdraws the table again.
	void BindUi(const ol_ui_backend* backend, void* userData, const UiThread& ui);
	// Serves OL_SERVICE_UI_EXT over the host's backend, on the same thread rule; see UiExtService::Bind for the results.
	ol_result BindUiExt(const ol_ui_ext_backend* backend, void* userData, const UiThread& ui) noexcept;
	// The plugins' config tables and display names behind UI-ext settings pages; set both before a plugin loads.
	void SetUiExtConfig(std::unique_ptr<ui_ext::UiExtConfig> config) noexcept;
	void SetUiExtOwnerNameResolver(std::function<std::string(uint64_t owner)> resolver) noexcept;
	// Moves the bound UiThread to thread and keeps its post; without one only the render calls' thread changes.
	void UpdateUiThreadId(std::thread::id thread) noexcept;
	// Drops the UI-ext service's post and keeps its thread, so its teardown cannot wait on a closed queue.
	void ClearUiThreadPost() noexcept;

	// Serves OL_SERVICE_RENDER / OL_SERVICE_AUDIO over the host's backend, each only when the backend fills one of
	// its slots, and applies the overrides already recorded (the user aspect too). Every backend call gets userData
	// unchanged. A null backend unbinds.
	ol_result BindRenderAudio(const ol_render_audio_backend* backend, void* userData) noexcept;
	// Clears the user aspect (the host goes back to stock when no plugin override is left) and drops the backend.
	void UnbindRenderAudio() noexcept;
	// [RC-03] The user's base aspect from [render], below every plugin override; null clears it.
	ol_result SetUserAspect(const ol_aspect_override* aspect) noexcept;
	// The thread the render calls must come from; until one is set every thread counts.
	void SetRenderAudioUiThread(std::thread::id thread) noexcept;

	void                               SetSessionPolicy(const ol_session_policy& policy) noexcept;
	[[nodiscard]] ol_session_policy    SessionPolicy() const noexcept;
	void                               SetDevSessionCallbacks(const DevSessionCallbacks& callbacks) noexcept;

	// The table of a served service id, or a null table.
	[[nodiscard]] ServiceTable Find(uint32_t serviceId) const noexcept;
	[[nodiscard]] uint64_t     Capabilities() const noexcept;
	void                       RunOverlayFrame(uint64_t frameIndex, int32_t viewportWidth = 0, int32_t viewportHeight = 0);
	void                       SetOverlayCallbackGuard(frontend::v1::OverlayService::CallbackGuard guard,
	                                                   frontend::v1::OverlayService::FaultFn onFault);
	// queryService: NOT_FOUND for an id the API never assigned, UNSUPPORTED for an assigned id
	// this core does not serve (or serves only over a backend it lacks), UNSUPPORTED_VERSION
	// when minVersion is not met.
	[[nodiscard]] ol_result Query(uint32_t serviceId, uint32_t minVersion, const void** outTable) const noexcept;
	// Call before the plugin's unload export: no listener of it runs afterwards and it registers none.
	void QuiescePlugin(ol_plugin plugin) noexcept;
	// Drops what the plugin left registered in the UI services and refuses its later registrations.
	void RemovePlugin(ol_plugin plugin) noexcept;

private:
	void raise(uint64_t target, const ol_event* event) noexcept override;
	// Fires a host event stamped with the session's sequence; a null target reaches every subscriber.
	void FireHostEvent(ol_plugin target, const ol_event* event) noexcept;
	void ApplyUiThread(const UiThread& ui);
	[[nodiscard]] bool IsUiThread() const noexcept;
	[[nodiscard]] bool OwnsPlugin(ol_plugin self) const noexcept;
	static ol_result   SnapshotDevSession(ol_plugin self, ol_session_policy* outPolicy,
	                                      DevSessionCallbacks* outCallbacks, bool* outIsUiThread) noexcept;
	static ol_result OL_CALL DevSessionIsInGame(ol_plugin self, uint8_t* outInGame) OL_NOEXCEPT;
	static ol_result OL_CALL DevSessionIsDebugModeEnabled(ol_plugin self, uint8_t* outEnabled) OL_NOEXCEPT;
	static ol_result OL_CALL DevSessionExecuteConsoleCommand(ol_plugin self, const char* command) OL_NOEXCEPT;
	static ol_result OL_CALL DevSessionGetSessionPolicy(ol_plugin self, ol_session_policy* outPolicy) OL_NOEXCEPT;

	const ol_core_api*           core_;
	std::atomic<api::OlSession*> session_ {nullptr};
	LogFn                   log_;
	std::atomic<std::thread::id> renderAudioThread_ {};
	frontend::v1::UiService      ui_;
	frontend::v1::OverlayService overlay_;
	mutable std::mutex           uiThreadMutex_;
	UiThread                     uiThread_; // the last one bound
	std::unique_ptr<ui_ext::UiExtConfig> uiExtConfig_; // uiExt_ borrows it, so it outlives uiExt_
	ui_ext::UiExtService         uiExt_;
	mutable std::mutex           devSessionMutex_;
	ol_session_policy            sessionPolicy_ {
		OL_SESSION_POLICY_V1_SIZE, OL_SESSION_MODE_SINGLE_PLAYER, 1u, 0u, {0u, 0u}, OL_POLICY_ALLOW_ALL_DEV
	};
	DevSessionCallbacks          devSessionCallbacks_ {};
	ol_dev_session_api           devSessionTable_ {};
	// Declared last: its bindings read the members above, so it goes first.
	render_audio::RenderAudioService renderAudio_;
};

// OL_SERVICE_NET v1.1 for a core without a net backend: never joined, opens no socket.
[[nodiscard]] const ol_net_api& OfflineNetTable() noexcept;

} // namespace openloader::core
