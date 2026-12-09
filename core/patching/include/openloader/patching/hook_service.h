#pragma once

#include <openloader_internal/compat_adapter.h>
#include <openloader_internal/hook_service.h>
#include <openloader_internal/patch_api.h>
#include <openloader_internal/plugin_host.h>
#include <openloader_internal/registry.h>

#include <atomic>
#include <memory>

namespace openloader::patching {

// The HookService of hook_service.h over the chained inline engine; `attachPhase` reads true from manifest load until the first host callback.
std::unique_ptr<internal::HookService> CreateHookService(internal::ManifestStore& manifest, internal::HostServices& host,
                                                         const std::atomic<bool>& attachPhase);

// The PluginApi patch and inline-hook slots (patch_api.h) over this engine; false until PatchingServices::Link.
std::unique_ptr<internal::PatchApi> CreatePatchApi();

// Diagnostics (10) and Mutation (19) over the patching engine, owners resolved through the plugin host.
class PatchingServices {
public:
	PatchingServices(internal::HostServices& host, const internal::AttachSnapshot& attach);
	~PatchingServices();
	PatchingServices(const PatchingServices&)            = delete;
	PatchingServices& operator=(const PatchingServices&) = delete;

	// Installs the engine bridge and registers both tables; false when a table is refused.
	bool Link(internal::OwnerResolver& owners, internal::compat::ServiceTableRegistrar& registrar) noexcept;
	void Unlink() noexcept;
	// Restores committed mutations and drops the engine bridge; call after every hook is removed.
	void Shutdown() noexcept;

private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};

}
