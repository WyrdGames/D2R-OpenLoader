#pragma once

// A ServiceTableSource double: the seven MVP tables, built from the SDK's own
// service structs, answering only their exact version.

#include <D2RLPlugin/diagnostics.h>
#include <D2RLPlugin/lifecycle_events.h>
#include <D2RLPlugin/mutations.h>
#include <D2RLPlugin/plugin_communication.h>
#include <D2RLPlugin/resources.h>
#include <D2RLPlugin/shared_events.h>
#include <D2RLPlugin/threads.h>

#include <openloader_internal/compat_adapter.h>

#include <cstring>
#include <map>
#include <mutex>
#include <vector>

namespace ol_compat_test {

namespace ic = openloader::internal::compat;

template <class Service>
Service makeService() {
    Service s{};
    s.serviceSize = static_cast<uint32_t>(sizeof(Service));
    s.serviceVersion = Service::AbiVersion;
    return s;
}

struct SourceCall {
    const void* context;
    uint32_t serviceId;
    uint32_t version;
};

class TestTables final : public ic::ServiceTableSource {
public:
    TestTables() {
        add(makeService<D2RL::LifecycleService>(), lifecycle_);
        add(makeService<D2RL::ResourceService>(), resource_);
        add(makeService<D2RL::SharedEventService>(), sharedEvent_);
        add(makeService<D2RL::DiagnosticsService>(), diagnostics_);
        add(makeService<D2RL::ThreadService>(), thread_);
        add(makeService<D2RL::MutationService>(), mutation_);
        add(makeService<D2RL::PluginCommunicationService>(), pluginCommunication_);
    }

    ic::QueryResult query(const void* pluginContext, uint32_t serviceId, uint32_t version,
                          const void** service) noexcept override {
        *service = nullptr;
        {
            std::lock_guard lock(mutex_);
            calls_.push_back({pluginContext, serviceId, version});
        }
        if (pluginContext == inactiveContext_ && inactiveContext_ != nullptr) return ic::QueryResult::OwnerInactive;
        const auto it = tables_.find(serviceId);
        if (it == tables_.end()) return ic::QueryResult::Unavailable;
        if (version != 1) return ic::QueryResult::UnsupportedVersion;
        *service = it->second;
        return ic::QueryResult::Success;
    }

    [[nodiscard]] const void* table(uint32_t serviceId) const {
        const auto it = tables_.find(serviceId);
        return it == tables_.end() ? nullptr : it->second;
    }

    [[nodiscard]] std::vector<SourceCall> calls() const {
        std::lock_guard lock(mutex_);
        return calls_;
    }

    [[nodiscard]] size_t callsFor(const void* context, uint32_t serviceId) const {
        size_t n = 0;
        for (const SourceCall& c : calls()) n += (c.context == context && c.serviceId == serviceId) ? 1u : 0u;
        return n;
    }

    void clearCalls() {
        std::lock_guard lock(mutex_);
        calls_.clear();
    }

    void setInactiveContext(const void* context) noexcept { inactiveContext_ = context; }

private:
    template <class Service, class Storage>
    void add(const Service& s, Storage& storage) {
        static_assert(sizeof(Storage) >= sizeof(Service));
        std::memcpy(&storage, &s, sizeof(Service));
        tables_[static_cast<uint32_t>(Service::Id)] = &storage;
    }

    struct alignas(8) Blob {
        unsigned char bytes[256];
    };
    Blob lifecycle_, resource_, sharedEvent_, diagnostics_, thread_, mutation_, pluginCommunication_;
    std::map<uint32_t, const void*> tables_;
    mutable std::mutex mutex_;
    std::vector<SourceCall> calls_;
    const void* inactiveContext_ = nullptr;
};

} // namespace ol_compat_test
