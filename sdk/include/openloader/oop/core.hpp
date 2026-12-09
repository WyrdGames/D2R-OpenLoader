/* SPDX-License-Identifier: MIT */
#ifndef OPENLOADER_OOP_CORE_HPP
#define OPENLOADER_OOP_CORE_HPP

#include <openloader/api.h>
#include <openloader/oop/expected.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace openloader {

class ScopedSubscription {
public:
    ScopedSubscription() noexcept = default;
    ScopedSubscription(ol_plugin self, const ol_core_api* api, ol_subscription sub) noexcept
        : self_(self), api_(api), sub_(sub) {}

    ~ScopedSubscription() { reset(); }

    ScopedSubscription(ScopedSubscription&& o) noexcept
        : self_(o.self_), api_(o.api_), sub_(o.sub_) { o.sub_ = {}; }
    ScopedSubscription& operator=(ScopedSubscription&& o) noexcept {
        if (this != &o) { reset(); self_ = o.self_; api_ = o.api_; sub_ = o.sub_; o.sub_ = {}; }
        return *this;
    }

    ScopedSubscription(const ScopedSubscription&) = delete;
    ScopedSubscription& operator=(const ScopedSubscription&) = delete;

    void reset() noexcept {
        if (!OL_HANDLE_IS_NULL(sub_) && api_) api_->unsubscribe(self_, sub_);
        sub_ = {};
    }

    [[nodiscard]] ol_subscription handle() const noexcept { return sub_; }
    [[nodiscard]] bool valid() const noexcept { return !OL_HANDLE_IS_NULL(sub_); }

private:
    ol_plugin self_{};
    const ol_core_api* api_{};
    ol_subscription sub_{};
};

class ScopedWorker {
public:
    ScopedWorker() noexcept = default;
    ScopedWorker(ol_plugin self, const ol_core_api* api, ol_worker w) noexcept
        : self_(self), api_(api), worker_(w) {}

    ~ScopedWorker() { reset(); }

    ScopedWorker(ScopedWorker&& o) noexcept
        : self_(o.self_), api_(o.api_), worker_(o.worker_) { o.worker_ = {}; }
    ScopedWorker& operator=(ScopedWorker&& o) noexcept {
        if (this != &o) { reset(); self_ = o.self_; api_ = o.api_; worker_ = o.worker_; o.worker_ = {}; }
        return *this;
    }

    ScopedWorker(const ScopedWorker&) = delete;
    ScopedWorker& operator=(const ScopedWorker&) = delete;

    Result stop(uint32_t timeoutMs = 5000) noexcept {
        if (OL_HANDLE_IS_NULL(worker_) || !api_) return Result(OL_OK);
        ol_result r = api_->stopWorker(self_, worker_, timeoutMs);
        if (OL_SUCCEEDED(r)) worker_ = {};
        return Result(r);
    }

    void reset() noexcept { stop(); }

    [[nodiscard]] ol_worker handle() const noexcept { return worker_; }
    [[nodiscard]] bool valid() const noexcept { return !OL_HANDLE_IS_NULL(worker_); }

private:
    ol_plugin self_{};
    const ol_core_api* api_{};
    ol_worker worker_{};
};

class ScopedCommand {
public:
    ScopedCommand() noexcept = default;
    ScopedCommand(ol_plugin self, const ol_core_api* api, ol_command cmd) noexcept
        : self_(self), api_(api), cmd_(cmd) {}

    ~ScopedCommand() { reset(); }

    ScopedCommand(ScopedCommand&& o) noexcept
        : self_(o.self_), api_(o.api_), cmd_(o.cmd_) { o.cmd_ = {}; }
    ScopedCommand& operator=(ScopedCommand&& o) noexcept {
        if (this != &o) { reset(); self_ = o.self_; api_ = o.api_; cmd_ = o.cmd_; o.cmd_ = {}; }
        return *this;
    }

    ScopedCommand(const ScopedCommand&) = delete;
    ScopedCommand& operator=(const ScopedCommand&) = delete;

    void reset() noexcept {
        if (!OL_HANDLE_IS_NULL(cmd_) && api_) api_->unregisterCommand(self_, cmd_);
        cmd_ = {};
    }

    [[nodiscard]] ol_command handle() const noexcept { return cmd_; }
    [[nodiscard]] bool valid() const noexcept { return !OL_HANDLE_IS_NULL(cmd_); }

private:
    ol_plugin self_{};
    const ol_core_api* api_{};
    ol_command cmd_{};
};

class ScopedService {
public:
    ScopedService() noexcept = default;
    ScopedService(ol_plugin self, const ol_core_api* api, ol_service svc) noexcept
        : self_(self), api_(api), svc_(svc) {}

    ~ScopedService() { reset(); }

    ScopedService(ScopedService&& o) noexcept
        : self_(o.self_), api_(o.api_), svc_(o.svc_) { o.svc_ = {}; }
    ScopedService& operator=(ScopedService&& o) noexcept {
        if (this != &o) { reset(); self_ = o.self_; api_ = o.api_; svc_ = o.svc_; o.svc_ = {}; }
        return *this;
    }

    ScopedService(const ScopedService&) = delete;
    ScopedService& operator=(const ScopedService&) = delete;

    Result unpublish(uint32_t timeoutMs = 5000) noexcept {
        if (OL_HANDLE_IS_NULL(svc_) || !api_) return Result(OL_OK);
        ol_result r = api_->unpublishService(self_, svc_, timeoutMs);
        if (OL_SUCCEEDED(r)) svc_ = {};
        return Result(r);
    }

    void reset() noexcept { unpublish(); }

    [[nodiscard]] ol_service handle() const noexcept { return svc_; }
    [[nodiscard]] bool valid() const noexcept { return !OL_HANDLE_IS_NULL(svc_); }

private:
    ol_plugin self_{};
    const ol_core_api* api_{};
    ol_service svc_{};
};

class ScopedLease {
public:
    ScopedLease() noexcept = default;
    ScopedLease(ol_plugin self, const ol_core_api* api, ol_lease lease) noexcept
        : self_(self), api_(api), lease_(lease) {}

    ~ScopedLease() { reset(); }

    ScopedLease(ScopedLease&& o) noexcept
        : self_(o.self_), api_(o.api_), lease_(o.lease_) { o.lease_ = {}; }
    ScopedLease& operator=(ScopedLease&& o) noexcept {
        if (this != &o) { reset(); self_ = o.self_; api_ = o.api_; lease_ = o.lease_; o.lease_ = {}; }
        return *this;
    }

    ScopedLease(const ScopedLease&) = delete;
    ScopedLease& operator=(const ScopedLease&) = delete;

    void reset() noexcept {
        if (!OL_HANDLE_IS_NULL(lease_) && api_) api_->releaseService(self_, lease_);
        lease_ = {};
    }

    [[nodiscard]] ol_lease handle() const noexcept { return lease_; }
    [[nodiscard]] bool valid() const noexcept { return !OL_HANDLE_IS_NULL(lease_); }

private:
    ol_plugin self_{};
    const ol_core_api* api_{};
    ol_lease lease_{};
};

class Core {
public:
    Core(ol_plugin self, const ol_core_api* api) noexcept : self_(self), api_(api) {}

    [[nodiscard]] ol_plugin self() const noexcept { return self_; }
    [[nodiscard]] const ol_core_api* raw() const noexcept { return api_; }

    [[nodiscard]] Expected<uint64_t> capabilities() const noexcept {
        uint64_t caps = 0;
        ol_result r = api_->getCapabilities(self_, &caps);
        return Expected<uint64_t>::fromResult(r, caps);
    }

    [[nodiscard]] Expected<ol_phase_t> phase() const noexcept {
        uint32_t p = 0;
        ol_result r = api_->getPhase(self_, &p);
        return Expected<ol_phase_t>::fromResult(r, static_cast<ol_phase_t>(p));
    }

    [[nodiscard]] Expected<ol_image_identity> imageIdentity() const noexcept {
        ol_image_identity id{};
        id.structSize = sizeof(id);
        ol_result r = api_->getImageIdentity(self_, &id);
        return Expected<ol_image_identity>::fromResult(r, id);
    }

    [[nodiscard]] Expected<std::string> path(ol_path_kind_t kind) const {
        size_t needed = 0;
        api_->getPath(self_, static_cast<uint32_t>(kind), nullptr, 0, &needed);
        std::string buf(needed, '\0');
        ol_result r = api_->getPath(self_, static_cast<uint32_t>(kind), buf.data(), buf.size() + 1, &needed);
        if (OL_SUCCEEDED(r)) { buf.resize(needed); return buf; }
        return errorCodeFromResult(r);
    }

    void log(ol_log_level_t level, const char* text) const noexcept {
        api_->log(self_, static_cast<int32_t>(level), text);
    }

    template <typename T>
    [[nodiscard]] Expected<const T*> queryService(uint32_t serviceId, uint32_t minVersion = 0) const noexcept {
        const void* table = nullptr;
        ol_result r = api_->queryService(self_, serviceId, minVersion, &table);
        return Expected<const T*>::fromResult(r, static_cast<const T*>(table));
    }

    [[nodiscard]] Expected<ScopedService> publishService(
            const char* name, uint32_t version, const void* table) noexcept {
        ol_service svc{};
        ol_result r = api_->publishService(self_, name, version, table, &svc);
        if (OL_SUCCEEDED(r)) return ScopedService(self_, api_, svc);
        return errorCodeFromResult(r);
    }

    [[nodiscard]] Expected<ScopedLease> acquireService(
            const char* name, uint32_t minVersion, const void** outTable) noexcept {
        ol_lease lease{};
        ol_result r = api_->acquireService(self_, name, minVersion, &lease, outTable);
        if (OL_SUCCEEDED(r)) return ScopedLease(self_, api_, lease);
        return errorCodeFromResult(r);
    }

    [[nodiscard]] Expected<std::vector<ol_plugin_record>> enumPlugins() const {
        uint32_t count = 0;
        api_->enumPlugins(self_, nullptr, 0, &count);
        std::vector<ol_plugin_record> recs(count);
        if (count > 0) recs[0].structSize = sizeof(ol_plugin_record);
        ol_result r = api_->enumPlugins(self_, recs.data(), count, &count);
        if (OL_SUCCEEDED(r)) { recs.resize(count); return recs; }
        return errorCodeFromResult(r);
    }

    [[nodiscard]] Expected<ol_plugin_record> findPlugin(const char* id) const noexcept {
        ol_plugin_record rec{};
        rec.structSize = sizeof(rec);
        ol_result r = api_->findPlugin(self_, id, &rec);
        return Expected<ol_plugin_record>::fromResult(r, rec);
    }

    [[nodiscard]] Expected<ScopedSubscription> subscribe(
            uint32_t eventId, uint32_t deliverOn, int32_t priority,
            ol_event_fn callback, void* userData) noexcept {
        ol_subscription sub{};
        ol_result r = api_->subscribe(self_, eventId, deliverOn, priority, callback, userData, &sub);
        if (OL_SUCCEEDED(r)) return ScopedSubscription(self_, api_, sub);
        return errorCodeFromResult(r);
    }

    [[nodiscard]] Expected<uint32_t> registerEvent(const char* name) noexcept {
        uint32_t id = 0;
        ol_result r = api_->registerEvent(self_, name, &id);
        return Expected<uint32_t>::fromResult(r, id);
    }

    Result emitEvent(uint32_t eventId, const void* data, uint32_t size) noexcept {
        return Result(api_->emitEvent(self_, eventId, data, size));
    }

    [[nodiscard]] uint32_t currentThread() const noexcept {
        return api_->currentThread(self_);
    }

    Result postTask(uint32_t thread, ol_task_fn task, void* ctx) noexcept {
        return Result(api_->postTask(self_, thread, task, ctx));
    }

    [[nodiscard]] Expected<ScopedWorker> startWorker(const ol_worker_desc* desc) noexcept {
        ol_worker w{};
        ol_result r = api_->startWorker(self_, desc, &w);
        if (OL_SUCCEEDED(r)) return ScopedWorker(self_, api_, w);
        return errorCodeFromResult(r);
    }

    [[nodiscard]] Expected<ScopedCommand> registerCommand(const ol_command_desc* desc) noexcept {
        ol_command cmd{};
        ol_result r = api_->registerCommand(self_, desc, &cmd);
        if (OL_SUCCEEDED(r)) return ScopedCommand(self_, api_, cmd);
        return errorCodeFromResult(r);
    }

    [[nodiscard]] Expected<std::string> runCommand(const char* line) const {
        size_t needed = 0;
        api_->runCommand(self_, line, nullptr, 0, &needed);
        std::string buf(needed, '\0');
        ol_result r = api_->runCommand(self_, line, buf.data(), buf.size() + 1, &needed);
        if (OL_SUCCEEDED(r)) { buf.resize(needed); return buf; }
        return errorCodeFromResult(r);
    }

    [[nodiscard]] Expected<bool> configGetBool(uint32_t scope, const char* key) const noexcept {
        int32_t v = 0;
        ol_result r = api_->configGetBool(self_, scope, key, &v);
        return Expected<bool>::fromResult(r, v != 0);
    }

    [[nodiscard]] Expected<int64_t> configGetInt(uint32_t scope, const char* key) const noexcept {
        int64_t v = 0;
        ol_result r = api_->configGetInt(self_, scope, key, &v);
        return Expected<int64_t>::fromResult(r, v);
    }

    [[nodiscard]] Expected<double> configGetFloat(uint32_t scope, const char* key) const noexcept {
        double v = 0;
        ol_result r = api_->configGetFloat(self_, scope, key, &v);
        return Expected<double>::fromResult(r, v);
    }

    [[nodiscard]] Expected<std::string> configGetString(uint32_t scope, const char* key) const {
        size_t needed = 0;
        api_->configGetString(self_, scope, key, nullptr, 0, &needed);
        std::string buf(needed, '\0');
        ol_result r = api_->configGetString(self_, scope, key, buf.data(), buf.size() + 1, &needed);
        if (OL_SUCCEEDED(r)) { buf.resize(needed); return buf; }
        return errorCodeFromResult(r);
    }

    Result configSetBool(const char* key, bool v) noexcept {
        return Result(api_->configSetBool(self_, key, v ? 1 : 0));
    }
    Result configSetInt(const char* key, int64_t v) noexcept {
        return Result(api_->configSetInt(self_, key, v));
    }
    Result configSetFloat(const char* key, double v) noexcept {
        return Result(api_->configSetFloat(self_, key, v));
    }
    Result configSetString(const char* key, const char* v) noexcept {
        return Result(api_->configSetString(self_, key, v));
    }

    Result vfsRead(const char* virtualPath, void* buf, size_t cap, size_t* outBytes) noexcept {
        return Result(api_->vfsRead(self_, virtualPath, buf, cap, outBytes));
    }

private:
    ol_plugin self_;
    const ol_core_api* api_;
};

} // namespace openloader

#endif
