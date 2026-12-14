#pragma once

#include <openloader/api.h>
#include <openloader/core/ui_thread.h>
#include <openloader/host/backend/ui.h>
#include <openloader/host/backend/ui_ext.h>
#include <openloader/frontend/v1/overlay_service.h>
#include <openloader/frontend/v1/ui_service.h>
#include <openloader/net.h>
#include <openloader/ui_ext/ui_ext_service.h>

#include <cstdint>

namespace openloader::api {
class OlSession;
}

namespace openloader::core {

struct ServiceTable {
	const void* table   = nullptr;
	uint32_t    version = 0;
};

// The service tables OpenLoaderCore serves to Open API plugins.
class OpenServices {
public:
	OpenServices(const ol_core_api& core, uint32_t phase);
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
	const ol_core_api*      core_;
	api::OlSession*         session_ = nullptr;
	frontend::v1::UiService      ui_;
	frontend::v1::OverlayService overlay_;
	ui_ext::UiExtService         uiExt_;
};

// OL_SERVICE_NET v1.1 for a core without a net backend: never joined, opens no socket.
[[nodiscard]] const ol_net_api& OfflineNetTable() noexcept;

} // namespace openloader::core
