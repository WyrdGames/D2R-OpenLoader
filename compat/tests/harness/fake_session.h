#pragma once

// A Registry and HostServices double for the compose/link tests.

#include <openloader_internal/registry.h>

#include <map>
#include <string>
#include <utility>
#include <vector>

namespace ol_compat_test {

namespace oi = openloader::internal;

class TestRegistry final : public oi::Registry {
public:
    bool publish(oi::ComponentId id, uint32_t version, void* iface) noexcept override {
        if (iface == nullptr || entries_.count(id) != 0) return false;
        entries_[id] = {version, iface};
        return true;
    }
    [[nodiscard]] void* find(oi::ComponentId id, uint32_t minVersion) const noexcept override {
        const auto it = entries_.find(id);
        return (it == entries_.end() || it->second.first < minVersion) ? nullptr : it->second.second;
    }
    void withdraw(oi::ComponentId id) noexcept override { entries_.erase(id); }
    void setCapability(oi::Capability, oi::Availability, const char*) noexcept override {}
    [[nodiscard]] oi::Availability capability(oi::Capability) const noexcept override { return oi::Availability::NotSupplied; }
    [[nodiscard]] const char* capabilityDetail(oi::Capability) const noexcept override { return ""; }

private:
    std::map<oi::ComponentId, std::pair<uint32_t, void*>> entries_;
};

struct LoggedLine {
    ol_log_level_t level;
    std::string subsystem;
    std::string message;
};

class TestHostServices final : public oi::HostServices {
public:
    [[nodiscard]] const oi::AttachSnapshot& attach() const noexcept override { return snapshot_; }
    [[nodiscard]] bool hasLogSink() const noexcept override { return true; }
    [[nodiscard]] bool hasPostToGameThread() const noexcept override { return false; }
    [[nodiscard]] bool hasVfsRead() const noexcept override { return false; }
    [[nodiscard]] bool hasGameSymbols() const noexcept override { return false; }
    int32_t resolveGameSymbol(const char*, ol_symbol_kind_t, uint64_t*) noexcept override { return OL_SYM_NOT_FOUND; }
    void log(ol_log_level_t level, const char* subsystem, const char* message) noexcept override {
        try {
            lines.push_back({level, subsystem, message});
        } catch (...) {
        }
    }
    int32_t postToGameThread(ol_task_fn, void*) noexcept override { return OL_ERR_UNAVAILABLE; }
    int32_t vfsRead(const char*, void*, size_t, size_t*) noexcept override { return OL_ERR_UNAVAILABLE; }

    std::vector<LoggedLine> lines;

private:
    oi::AttachSnapshot snapshot_{};
};

} // namespace ol_compat_test
