#pragma once

#include <openloader/api.h>
#include <openloader/frontend/v1/ui_service.h>
#include <openloader/net.h>
#include <openloader/ui_ext/ui_ext_service.h>

#include <cstdint>

namespace openloader::core {

struct ServiceTable {
	const void* table   = nullptr;
	uint32_t    version = 0;
};

// The service tables OpenLoaderCore serves to Open API plugins besides OL_SERVICE_CORE.
class OpenServices {
public:
	explicit OpenServices(uint32_t phase);
	~OpenServices();
	OpenServices(const OpenServices&)            = delete;
	OpenServices& operator=(const OpenServices&) = delete;

	// The table of a served service id, or a null table.
	[[nodiscard]] ServiceTable Find(uint32_t serviceId) const noexcept;
	// Drops what the plugin left registered in the UI services.
	void RemovePlugin(ol_plugin plugin) noexcept;

private:
	frontend::v1::UiService ui_;
	ui_ext::UiExtService    uiExt_;
};

// OL_SERVICE_NET v1.1 for a core without a net backend: never joined, opens no socket.
[[nodiscard]] const ol_net_api& OfflineNetTable() noexcept;

} // namespace openloader::core
