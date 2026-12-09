#include "session.hpp"

// The Boot lane's compose / link steps (core/compose/compose.h): publishes HostServices and the
// LifecycleHub, then resolves the Runtime lane's interfaces.

namespace openloader::compose {

int32_t composeBoot(ComposeContext& context) noexcept {
    attach::Session* session = attach::activeSession();
    if (session == nullptr) {
        return OL_ERR_INTERNAL;
    }
    try {
        session->boot = std::make_unique<boot::BootLane>(session->snapshot, session->hostServices);
        session->dispatcher = std::make_unique<attach::CallbackDispatcher>(session->boot->services(), session->registry);
    } catch (...) {
        session->dispatcher.reset();
        session->boot.reset();
        return OL_ERR_INTERNAL;
    }
    if (session->boot->stage1() != OL_OK || !context.registry.publishAs<internal::HostServices>(session->boot->services()) ||
        !context.registry.publishAs<internal::LifecycleHub>(*session->dispatcher)) {
        context.registry.withdraw(internal::ComponentId::HostServices);
        context.registry.withdraw(internal::ComponentId::LifecycleHub);
        session->boot->services().close();
        session->dispatcher.reset();
        session->boot.reset();
        return OL_ERR_INTERNAL;
    }
    return OL_OK;
}

void decomposeBoot(ComposeContext& context) noexcept {
    attach::Session* session = attach::activeSession();
    context.registry.withdraw(internal::ComponentId::LifecycleHub);
    context.registry.withdraw(internal::ComponentId::HostServices);
    if (session == nullptr) {
        return;
    }
    if (session->boot != nullptr) {
        session->boot->services().close();
    }
    session->dispatcher.reset();
    session->boot.reset();
}

int32_t linkBoot(ComposeContext& context) noexcept {
    attach::Session* session = attach::activeSession();
    if (session == nullptr || session->boot == nullptr || session->dispatcher == nullptr) {
        return OL_ERR_INTERNAL;
    }
    auto* queues = context.registry.findAs<internal::ThreadQueues>();
    if (queues == nullptr || !session->boot->link(context.registry)) {
        return OL_ERR_INTERNAL;
    }
    session->dispatcher->bindQueues(queues);
    return OL_OK;
}

void unlinkBoot(ComposeContext&) noexcept {
    attach::Session* session = attach::activeSession();
    if (session == nullptr) {
        return;
    }
    if (session->dispatcher != nullptr) {
        session->dispatcher->bindQueues(nullptr);
    }
    if (session->boot != nullptr) {
        session->boot->unlink();
    }
}

} // namespace openloader::compose
