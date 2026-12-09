// The Compat lane's compose/link steps (core/compose/compose.h).
#include <openloader_compat/abi4/query_target.h>
#include <openloader_compat/abi5/abi5_adapter.h>

#include "compose.h"

#include <memory>

namespace openloader::compose {

namespace {

namespace ic = openloader::internal::compat;

struct CompatSession {
    ic::abi5::Abi5Adapter adapter;
};

// One attach session at a time.
std::unique_ptr<CompatSession> g_session;

void logUnsupported(void* user, const char* line) noexcept {
    static_cast<internal::HostServices*>(user)->log(OL_LOG_WARN, "compat", line);
}

} // namespace

int32_t composeCompat(ComposeContext& context) noexcept {
    try {
        if (g_session != nullptr) return OL_ERR_INTERNAL;
        auto session = std::make_unique<CompatSession>();
        if (!context.registry.publishAs<ic::CompatAdapter>(session->adapter)) return OL_ERR_INTERNAL;
        g_session = std::move(session);
        return OL_OK;
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
}

void decomposeCompat(ComposeContext& context) noexcept {
    context.registry.withdraw(internal::ComponentId::CompatAdapter);
    g_session.reset();
}

int32_t linkCompat(ComposeContext& context) noexcept {
    if (g_session == nullptr) return OL_ERR_INTERNAL;
    auto* tables = context.registry.findAs<ic::ServiceTableSource>();
    auto* host = context.registry.findAs<internal::HostServices>();
    if (tables == nullptr || host == nullptr) return OL_ERR_INTERNAL;
    g_session->adapter.setServiceTableSource(tables);
    g_session->adapter.setUnsupportedLog(&logUnsupported, host);
    ic::setQueryEntryTarget(&g_session->adapter);
    return OL_OK;
}

void unlinkCompat(ComposeContext&) noexcept {
    ic::setQueryEntryTarget(nullptr);
    if (g_session == nullptr) return;
    g_session->adapter.setServiceTableSource(nullptr);
    g_session->adapter.setUnsupportedLog(nullptr, nullptr);
    g_session->adapter.resetSession();
}

} // namespace openloader::compose
