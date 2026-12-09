#include "manifest_store.h"
#include "thread_queues.h"

#include <compose.h>
#include <openloader/patching/hook_service.h>

#include <memory>

namespace openloader::compose {
namespace {

struct RuntimeSession {
	runtime::AttachPhase                       phase;
	runtime::ManifestStoreImpl                 manifest;
	runtime::ThreadQueuesImpl                  queues;
	std::unique_ptr<internal::HookService>     hooks;
	std::unique_ptr<internal::PatchApi>        patchApi;
	patching::PatchingServices                 services;

	RuntimeSession(internal::Registry& registry, internal::HostServices& host, const internal::AttachSnapshot& attach)
	    : manifest(registry, host, phase), queues(registry, host, phase), hooks(patching::CreateHookService(manifest, host, phase.open)),
	      patchApi(patching::CreatePatchApi()), services(host, attach) {}
};

std::unique_ptr<RuntimeSession> g_session;

}

int32_t composeRuntime(ComposeContext& context) noexcept {
	try {
		auto* host = context.registry.findAs<internal::HostServices>();
		if (host == nullptr || g_session != nullptr) return OL_ERR_INTERNAL;
		g_session = std::make_unique<RuntimeSession>(context.registry, *host, context.attach);
		if (!context.registry.publishAs(g_session->queues) || !context.registry.publishAs(g_session->manifest) ||
		    !context.registry.publishAs(*g_session->hooks) || !context.registry.publishAs(*g_session->patchApi)) {
			decomposeRuntime(context);
			return OL_ERR_INTERNAL;
		}
		return OL_OK;
	}
	catch (...) {
		g_session.reset();
		return OL_ERR_INTERNAL;
	}
}

void decomposeRuntime(ComposeContext& context) noexcept {
	context.registry.withdraw(internal::ComponentId::PatchApi);
	context.registry.withdraw(internal::ComponentId::HookService);
	context.registry.withdraw(internal::ComponentId::ManifestStore);
	context.registry.withdraw(internal::ComponentId::ThreadQueues);
	if (g_session == nullptr) return;
	g_session->hooks.reset();
	g_session->services.Shutdown();
	g_session.reset();
}

int32_t linkRuntime(ComposeContext& context) noexcept {
	if (g_session == nullptr) return OL_ERR_INTERNAL;
	auto* owners    = context.registry.findAs<internal::OwnerResolver>();
	auto* registrar = context.registry.findAs<internal::compat::ServiceTableRegistrar>();
	if (owners == nullptr || registrar == nullptr) return OL_ERR_INTERNAL;
	return g_session->services.Link(*owners, *registrar) ? OL_OK : OL_ERR_INTERNAL;
}

void unlinkRuntime(ComposeContext&) noexcept {
	if (g_session != nullptr) g_session->services.Unlink();
}

}
