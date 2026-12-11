#include <compose.h>

#include <openloader/core/core_event_hub.h>
#include <openloader/core/host_session.h>

#include <memory>
#include <mutex>

namespace openloader::compose {

namespace {

std::mutex                              g_mutex;
std::unique_ptr<core::HostSession>      g_session;
std::unique_ptr<core::CoreEventHub>     g_events;

}

int32_t composeHost(ComposeContext& context) noexcept {
	try {
		auto* host = context.registry.findAs<internal::HostServices>();
		if (host == nullptr) {
			return OL_ERR_INTERNAL;
		}
		std::lock_guard lock(g_mutex);
		if (g_session != nullptr) {
			return OL_ERR_INTERNAL;
		}
		auto session = std::make_unique<core::HostSession>(context.registry, context.attach, *host);
		auto events  = std::make_unique<core::CoreEventHub>();
		if (!context.registry.publishAs<internal::PluginHost>(*session)
		    || !context.registry.publishAs<internal::GameEventSink>(*events)
		    || !context.registry.publishAs<internal::OwnerResolver>(*session)
		    || !context.registry.publishAs<internal::compat::ServiceTableSource>(session->Tables())
		    || !context.registry.publishAs<internal::compat::ServiceTableRegistrar>(session->Tables())) {
			context.registry.withdraw(internal::ComponentId::PluginHost);
			context.registry.withdraw(internal::ComponentId::GameEvents);
			context.registry.withdraw(internal::ComponentId::OwnerResolver);
			context.registry.withdraw(internal::ComponentId::ServiceTables);
			context.registry.withdraw(internal::ComponentId::ServiceTableRegistrar);
			return OL_ERR_INTERNAL;
		}
		g_session = std::move(session);
		g_events  = std::move(events);
		return OL_OK;
	} catch (...) {
		return OL_ERR_INTERNAL;
	}
}

void decomposeHost(ComposeContext& context) noexcept {
	context.registry.withdraw(internal::ComponentId::ServiceTableRegistrar);
	context.registry.withdraw(internal::ComponentId::ServiceTables);
	context.registry.withdraw(internal::ComponentId::OwnerResolver);
	context.registry.withdraw(internal::ComponentId::PluginHost);
	context.registry.withdraw(internal::ComponentId::GameEvents);
	try {
		std::lock_guard lock(g_mutex);
		g_session.reset();
		g_events.reset();
	} catch (...) {
	}
}

int32_t linkHost(ComposeContext& context) noexcept {
	(void)context;
	try {
		std::lock_guard lock(g_mutex);
		return g_session != nullptr && g_session->Link() ? OL_OK : OL_ERR_INTERNAL;
	} catch (...) {
		return OL_ERR_INTERNAL;
	}
}

void unlinkHost(ComposeContext& context) noexcept {
	(void)context;
	try {
		std::lock_guard lock(g_mutex);
		if (g_session != nullptr) {
			g_session->Unlink();
		}
	} catch (...) {
	}
}

}
