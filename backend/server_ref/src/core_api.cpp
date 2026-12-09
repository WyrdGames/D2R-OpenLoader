/* SPDX-License-Identifier: LGPL-3.0-or-later
 * server_ref: plugin loading and the core table (OL_SERVICE_CORE) a reference
 * server gives its plugins. Workers and the VFS are not provided
 * (OL_ERR_UNSUPPORTED); everything else is. */
#include "internal.h"
#include "outcopy.h"

#include <algorithm>
#include <chrono>

#if defined(__unix__) || defined(__APPLE__)
#include <dlfcn.h>
#define SERVER_REF_HAS_DLOPEN 1
#endif

namespace openloader::server_ref {

namespace {

Server::Impl* implOf(ol_plugin self) { return implFromPlugin(self.value); }

uint64_t capabilities(const Server::Impl* impl) {
    uint64_t caps = OL_CAP_GAME_THREAD | OL_CAP_POST_TASK | OL_CAP_CONSOLE;
    if (impl->options.gameplay) caps |= OL_CAP_GAMEPLAY;
    return caps;
}

bool ownsGame(Server::Impl* impl) {
    std::lock_guard lock(impl->mu);
    for (const auto& [h, g] : impl->games)
        if (g->owner == std::this_thread::get_id()) return true;
    return false;
}

std::string pluginIdOf(Server::Impl* impl, ol_plugin self) {
    std::lock_guard lock(impl->mu);
    const PluginRec* p = impl->plugin(self.value);
    return p ? p->id : std::string();
}

/* -- results, environment -- */

ol_result OL_CALL c_getLastDetail(ol_plugin self, ol_detail* out) noexcept {
    if (implOf(self) == nullptr) return OL_ERR_INVALID_ARG;
    return lastDetail(self, out);
}

ol_result OL_CALL c_getCapabilities(ol_plugin self, uint64_t* outCaps) noexcept {
    Server::Impl* impl = implOf(self);
    if (impl == nullptr || outCaps == nullptr) return OL_ERR_INVALID_ARG;
    *outCaps = capabilities(impl);
    return OL_OK;
}

ol_result OL_CALL c_getPhase(ol_plugin self, uint32_t* outPhase) noexcept {
    Server::Impl* impl = implOf(self);
    if (impl == nullptr || outPhase == nullptr) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(impl->mu);
    *outPhase = impl->phase;
    return OL_OK;
}

ol_result OL_CALL c_getImageIdentity(ol_plugin self, ol_image_identity*) noexcept {
    if (implOf(self) == nullptr) return OL_ERR_INVALID_ARG;
    return setDetail(self, OL_ERR_UNAVAILABLE, OL_SERVICE_CORE, "a reference server hosts no game image");
}

ol_result OL_CALL c_getPath(ol_plugin self, uint32_t kind, char* buffer, size_t capacity, size_t* outLength) noexcept {
    Server::Impl* impl = implOf(self);
    if (impl == nullptr) return badSelf(self.value);
    std::string path;
    {
        std::lock_guard lock(impl->mu);
        if (const PluginRec* p = impl->plugin(self.value)) path = p->path;
    }
    if (kind == OL_PATH_PLUGIN_FILE && !path.empty()) return writeText(path, buffer, capacity, outLength);
    if (kind == OL_PATH_CONFIG_FILE) return setDetail(self, OL_ERR_NOT_FOUND, OL_SERVICE_CORE, "no OpenLoader.toml");
    return setDetail(self, OL_ERR_UNAVAILABLE, OL_SERVICE_CORE, "the server does not provide this path");
}

void OL_CALL c_log(ol_plugin self, int32_t level, const char* text) noexcept {
    Server::Impl* impl = implOf(self);
    if (impl == nullptr || text == nullptr) return;
    impl->log(pluginIdOf(impl, self), level, 0, text);
}

/* -- services -- */

ol_result OL_CALL c_queryService(ol_plugin self, uint32_t serviceId, uint32_t minVersion,
                                 const void** outTable) noexcept {
    Server::Impl* impl = implOf(self);
    if (impl == nullptr || outTable == nullptr) return OL_ERR_INVALID_ARG;
    *outTable = nullptr;
    const void* table = nullptr;
    uint32_t version = 0;
    if (serviceId == OL_SERVICE_CORE) {
        table = &impl->core;
        version = OL_API_VERSION;
    } else if (serviceId == OL_SERVICE_GAMEPLAY) {
        if (!impl->options.gameplay)
            return setDetail(self, OL_ERR_UNSUPPORTED, serviceId, "OL_CAP_GAMEPLAY is clear in this host");
        table = gameplayTable();
        version = OL_GAMEPLAY_VERSION;
    } else if (serviceId > OL_SERVICE_GAMEPLAY && serviceId <= OL_SERVICE_GAMEPLAY + 12u) {
        uint32_t area = serviceId - OL_SERVICE_GAMEPLAY;
        if (!impl->options.gameplay || !impl->areaEnabled(area))
            return setDetail(self, OL_ERR_UNSUPPORTED, serviceId, "this host does not serve the area");
        table = areaTable(area);
        version = areaTableVersion(area);
    } else if (serviceId > OL_SERVICE_GAMEPLAY && serviceId < 600u) {
        return setDetail(self, OL_ERR_NOT_FOUND, serviceId, "unknown gameplay area");
    } else {
        static const uint32_t kKnown[] = {100, 200, 201, 202, 203, 300, 301, 302, 400, 900,
                                          1000, 1100, 1200, 1300, 1301, 1400, 1401, 1500, 1600, 1601};
        for (uint32_t k : kKnown)
            if (k == serviceId)
                return setDetail(self, OL_ERR_UNSUPPORTED, serviceId, "a reference server has no client services");
        return setDetail(self, OL_ERR_NOT_FOUND, serviceId, "unknown service id");
    }
    if (OL_VERSION_MAJOR_OF(minVersion) != OL_VERSION_MAJOR_OF(version) || minVersion > version)
        return setDetail(self, OL_ERR_UNSUPPORTED_VERSION, serviceId, "the table is older than minVersion");
    *outTable = table;
    return OL_OK;
}

ol_result OL_CALL c_publishService(ol_plugin self, const char* name, uint32_t version, const void* table,
                                   ol_service* outService) noexcept {
    Server::Impl* impl = implOf(self);
    if (impl == nullptr || table == nullptr || outService == nullptr || !validName(name, 63))
        return OL_ERR_INVALID_ARG;
    std::lock_guard lock(impl->mu);
    for (const auto& p : impl->published)
        if (p.name == name) return OL_ERR_CONFLICT;
    Server::Impl::Published p;
    p.handle = newHandle();
    p.plugin = self.value;
    p.name = name;
    p.version = version;
    p.table = table;
    impl->published.push_back(p);
    outService->value = p.handle;
    return OL_OK;
}

/* -- service leases [LH-08] --
 * Every lease records its holder. A holder's leases are released when it
 * unloads. Withdrawing a service (unpublishService or the publisher's
 * unload) stops new acquisitions and raises OL_EVENT_SERVICE_WITHDRAWN to
 * every holder, once. */

ol_event_service serviceEvent(const Server::Impl::Published& p) {
    ol_event_service e {};
    e.header.structSize = sizeof(e);
    e.service.value = p.handle;
    e.version = p.version;
    std::strncpy(e.name, p.name.c_str(), sizeof(e.name) - 1);
    return e;
}

/* Marks the service withdrawn and, the first time, tells its holders.
 * Called without impl->mu held. */
void withdrawService(Server::Impl* impl, uint64_t service) {
    ol_event_service e {};
    std::vector<uint64_t> holders;
    {
        std::lock_guard lock(impl->mu);
        auto it = std::find_if(impl->published.begin(), impl->published.end(),
                               [&](const auto& p) { return p.handle == service; });
        if (it == impl->published.end()) return;
        it->withdrawn = true;
        if (it->announced) return;
        it->announced = true;
        e = serviceEvent(*it);
        for (const auto& [h, l] : impl->leases)
            if (l.service == service && std::find(holders.begin(), holders.end(), l.holder) == holders.end())
                holders.push_back(l.holder);
    }
    if (!holders.empty()) impl->raiseCore(OL_EVENT_SERVICE_WITHDRAWN, &e.header, &holders);
}

uint32_t leaseCount(const Server::Impl* impl, uint64_t service) {
    for (const auto& p : impl->published)
        if (p.handle == service) return p.leases;
    return 0;
}

/* Drops one lease record (impl->mu held). */
void dropLease(Server::Impl* impl, std::map<uint64_t, Server::Impl::Lease>::iterator it) {
    for (auto& p : impl->published)
        if (p.handle == it->second.service && p.leases > 0) --p.leases;
    impl->leases.erase(it);
    impl->cv.notify_all();
}

ol_result OL_CALL c_unpublishService(ol_plugin self, ol_service service, uint32_t timeoutMs) noexcept {
    Server::Impl* impl = implOf(self);
    if (impl == nullptr) return badSelf(self.value);
    {
        std::lock_guard lock(impl->mu);
        bool mine = false;
        for (const auto& p : impl->published)
            if (p.handle == service.value && p.plugin == self.value) mine = true;
        if (!mine) return setDetail(self, OL_ERR_STALE_HANDLE, OL_SERVICE_CORE, "not a service this plugin published");
    }
    withdrawService(impl, service.value);
    std::unique_lock lock(impl->mu);
    impl->cv.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                      [&] { return leaseCount(impl, service.value) == 0; });
    for (auto it = impl->published.begin(); it != impl->published.end(); ++it) {
        if (it->handle != service.value) continue;
        if (it->leases != 0)
            return setDetail(self, OL_ERR_BUSY, OL_SERVICE_CORE, "leases remain; the service stays withdrawn");
        impl->published.erase(it);
        return OL_OK;
    }
    return OL_OK;
}

ol_result OL_CALL c_acquireService(ol_plugin self, const char* name, uint32_t minVersion, ol_lease* outLease,
                                   const void** outTable) noexcept {
    Server::Impl* impl = implOf(self);
    if (impl == nullptr || name == nullptr || outLease == nullptr || outTable == nullptr) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(impl->mu);
    for (auto& p : impl->published) {
        if (p.name != name || p.withdrawn) continue;
        if (p.version < minVersion || OL_VERSION_MAJOR_OF(p.version) != OL_VERSION_MAJOR_OF(minVersion))
            return OL_ERR_UNSUPPORTED_VERSION;
        ++p.leases;
        uint64_t lease = newHandle();
        impl->leases[lease] = Server::Impl::Lease {p.handle, self.value};
        outLease->value = lease;
        *outTable = p.table;
        return OL_OK;
    }
    return OL_ERR_NOT_FOUND;
}

ol_result OL_CALL c_releaseService(ol_plugin self, ol_lease lease) noexcept {
    Server::Impl* impl = implOf(self);
    if (impl == nullptr) return badSelf(self.value);
    std::lock_guard lock(impl->mu);
    auto it = impl->leases.find(lease.value);
    if (it == impl->leases.end() || it->second.holder != self.value)
        return setDetail(self, OL_ERR_STALE_HANDLE, OL_SERVICE_CORE, "not a lease this plugin holds");
    dropLease(impl, it);
    return OL_OK;
}

/* -- plugin registry -- */

ol_plugin_record record(const PluginRec& p) {
    ol_plugin_record r {};
    r.structSize = sizeof(r);
    r.state = p.state;
    r.handle = p.state == OL_PLUGIN_STATE_LOADED || p.state == OL_PLUGIN_STATE_FAULTED ? p.handle : ol_plugin {0};
    r.kind = OL_PLUGIN_KIND_OPEN;
    r.loadIndex = p.loadIndex;
    r.faultCount = p.faultCount;
    r.reason = p.reason;
    std::strncpy(r.id, p.id.c_str(), sizeof(r.id) - 1);
    std::strncpy(r.name, p.name.c_str(), sizeof(r.name) - 1);
    std::strncpy(r.version, p.version.c_str(), sizeof(r.version) - 1);
    return r;
}

ol_result OL_CALL c_enumPlugins(ol_plugin self, ol_plugin_record* out, uint32_t capacity, uint32_t* outCount) noexcept {
    Server::Impl* impl = implOf(self);
    if (impl == nullptr) return badSelf(self.value);
    std::vector<ol_plugin_record> list;
    {
        std::lock_guard lock(impl->mu);
        for (const auto& p : impl->plugins) list.push_back(record(*p));
    }
    return writeStructArray(out, capacity, list, outCount);
}

ol_result OL_CALL c_findPlugin(ol_plugin self, const char* id, ol_plugin_record* out) noexcept {
    Server::Impl* impl = implOf(self);
    if (impl == nullptr || id == nullptr) return OL_ERR_INVALID_ARG;
    ol_plugin_record r {};
    {
        std::lock_guard lock(impl->mu);
        bool found = false;
        for (const auto& p : impl->plugins)
            if (p->id == id) {
                r = record(*p);
                found = true;
            }
        if (!found) return OL_ERR_NOT_FOUND;
    }
    return writeOut(out, r);
}

/* -- events -- */

ol_result OL_CALL c_subscribe(ol_plugin self, uint32_t eventId, uint32_t, int32_t priority, ol_event_fn callback,
                              void* userData, ol_subscription* outSubscription) noexcept {
    Server::Impl* impl = implOf(self);
    if (impl == nullptr || callback == nullptr || outSubscription == nullptr) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(impl->mu);
    CoreSub s;
    s.id = newHandle();
    s.plugin = self.value;
    s.eventId = eventId;
    s.priority = priority;
    s.sequence = ++impl->sequence;
    s.callback = callback;
    s.userData = userData;
    impl->coreSubs.push_back(s);
    outSubscription->value = s.id;
    return OL_OK;
}

ol_result OL_CALL c_unsubscribe(ol_plugin self, ol_subscription subscription) noexcept {
    Server::Impl* impl = implOf(self);
    if (impl == nullptr) return badSelf(self.value);
    std::lock_guard lock(impl->mu);
    for (auto it = impl->coreSubs.begin(); it != impl->coreSubs.end(); ++it) {
        if (it->id == subscription.value && it->plugin == self.value) {
            impl->coreSubs.erase(it);
            return OL_OK;
        }
    }
    return OL_ERR_STALE_HANDLE;
}

ol_result OL_CALL c_registerEvent(ol_plugin self, const char* name, uint32_t* outEventId) noexcept {
    Server::Impl* impl = implOf(self);
    if (impl == nullptr || outEventId == nullptr || !validName(name, 63)) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(impl->mu);
    auto it = impl->customEvents.find(name);
    if (it == impl->customEvents.end())
        it = impl->customEvents.emplace(name, OL_EVENT_CUSTOM_FIRST + (uint32_t)impl->customEvents.size()).first;
    *outEventId = it->second;
    return OL_OK;
}

ol_result OL_CALL c_emitEvent(ol_plugin self, uint32_t eventId, const void* data, uint32_t size) noexcept {
    Server::Impl* impl = implOf(self);
    if (impl == nullptr || eventId < OL_EVENT_CUSTOM_FIRST || size > OL_EVENT_DATA_MAX || (data == nullptr && size))
        return OL_ERR_INVALID_ARG;
    ol_event_custom ev {};
    ev.header.structSize = sizeof(ev);
    ev.data = data;
    ev.size = size;
    impl->raiseCore(eventId, &ev.header);
    return OL_OK;
}

/* -- threads -- */

uint32_t OL_CALL c_currentThread(ol_plugin self) noexcept {
    Server::Impl* impl = implOf(self);
    if (impl == nullptr) return 0;
    return ownsGame(impl) ? (uint32_t)OL_THREAD_GAME : 0u;
}

ol_result OL_CALL c_postTask(ol_plugin self, uint32_t thread, ol_task_fn task, void* taskContext) noexcept {
    Server::Impl* impl = implOf(self);
    if (impl == nullptr || task == nullptr) return OL_ERR_INVALID_ARG;
    if (thread != OL_THREAD_GAME) return setDetail(self, OL_ERR_UNSUPPORTED, OL_SERVICE_CORE, "a server has no UI thread");
    std::lock_guard lock(impl->mu);
    impl->tasks.push_back({self.value, {task, taskContext}});
    return OL_OK;
}

ol_result OL_CALL c_startWorker(ol_plugin self, const ol_worker_desc*, ol_worker*) noexcept {
    return setDetail(self, OL_ERR_UNSUPPORTED, OL_SERVICE_CORE, "server_ref runs no plugin workers");
}
ol_result OL_CALL c_stopWorker(ol_plugin self, ol_worker, uint32_t) noexcept {
    return setDetail(self, OL_ERR_UNSUPPORTED, OL_SERVICE_CORE, "server_ref runs no plugin workers");
}
ol_result OL_CALL c_waitForStop(ol_plugin self, ol_worker, uint32_t) noexcept {
    return setDetail(self, OL_ERR_UNSUPPORTED, OL_SERVICE_CORE, "server_ref runs no plugin workers");
}

/* -- configuration -- */

ol_result configKey(Server::Impl* impl, ol_plugin self, uint32_t scope, const char* key,
                    std::pair<std::string, std::string>* out) {
    if (key == nullptr || (scope != OL_CONFIG_PLUGIN && scope != OL_CONFIG_LOADER)) return OL_ERR_INVALID_ARG;
    *out = {scope == OL_CONFIG_PLUGIN ? pluginIdOf(impl, self) : std::string(), key};
    return OL_OK;
}

ol_result OL_CALL c_configGetInt(ol_plugin self, uint32_t scope, const char* key, int64_t* outValue) noexcept {
    Server::Impl* impl = implOf(self);
    std::pair<std::string, std::string> k;
    if (impl == nullptr || outValue == nullptr || configKey(impl, self, scope, key, &k) != OL_OK)
        return OL_ERR_INVALID_ARG;
    std::lock_guard lock(impl->mu);
    auto it = impl->configInts.find(k);
    if (it != impl->configInts.end()) {
        *outValue = it->second;
        return OL_OK;
    }
    return impl->configStrings.count(k) ? (ol_result)OL_ERR_TYPE_MISMATCH : OL_ERR_NOT_FOUND;
}

ol_result OL_CALL c_configGetBool(ol_plugin self, uint32_t scope, const char* key, int32_t* outValue) noexcept {
    int64_t v = 0;
    if (outValue == nullptr) return OL_ERR_INVALID_ARG;
    ol_result r = c_configGetInt(self, scope, key, &v);
    if (r == OL_OK) *outValue = v != 0;
    return r;
}

ol_result OL_CALL c_configGetFloat(ol_plugin self, uint32_t scope, const char* key, double* outValue) noexcept {
    int64_t v = 0;
    if (outValue == nullptr) return OL_ERR_INVALID_ARG;
    ol_result r = c_configGetInt(self, scope, key, &v);
    if (r == OL_OK) *outValue = (double)v;
    return r;
}

ol_result OL_CALL c_configGetString(ol_plugin self, uint32_t scope, const char* key, char* buffer, size_t capacity,
                                    size_t* outLength) noexcept {
    Server::Impl* impl = implOf(self);
    std::pair<std::string, std::string> k;
    if (impl == nullptr || configKey(impl, self, scope, key, &k) != OL_OK) return OL_ERR_INVALID_ARG;
    std::string value;
    {
        std::lock_guard lock(impl->mu);
        auto it = impl->configStrings.find(k);
        if (it == impl->configStrings.end())
            return impl->configInts.count(k) ? (ol_result)OL_ERR_TYPE_MISMATCH : OL_ERR_NOT_FOUND;
        value = it->second;
    }
    return writeText(value, buffer, capacity, outLength);
}

ol_result OL_CALL c_configSetInt(ol_plugin self, const char* key, int64_t value) noexcept {
    Server::Impl* impl = implOf(self);
    std::pair<std::string, std::string> k;
    if (impl == nullptr || configKey(impl, self, OL_CONFIG_PLUGIN, key, &k) != OL_OK) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(impl->mu);
    if (impl->configStrings.count(k)) return OL_ERR_TYPE_MISMATCH;
    impl->configInts[k] = value;
    return OL_OK;
}

ol_result OL_CALL c_configSetBool(ol_plugin self, const char* key, int32_t value) noexcept {
    return c_configSetInt(self, key, value != 0);
}

ol_result OL_CALL c_configSetFloat(ol_plugin self, const char* key, double value) noexcept {
    return c_configSetInt(self, key, (int64_t)value);
}

ol_result OL_CALL c_configSetString(ol_plugin self, const char* key, const char* value) noexcept {
    Server::Impl* impl = implOf(self);
    std::pair<std::string, std::string> k;
    if (impl == nullptr || value == nullptr || configKey(impl, self, OL_CONFIG_PLUGIN, key, &k) != OL_OK)
        return OL_ERR_INVALID_ARG;
    std::lock_guard lock(impl->mu);
    if (impl->configInts.count(k)) return OL_ERR_TYPE_MISMATCH;
    impl->configStrings[k] = value;
    return OL_OK;
}

ol_result OL_CALL c_vfsRead(ol_plugin self, const char*, void*, size_t, size_t*) noexcept {
    return setDetail(self, OL_ERR_UNSUPPORTED, OL_SERVICE_CORE, "server_ref has no virtual file system");
}

/* -- console -- */

bool validCommandName(const char* name) {
    if (name == nullptr) return false;
    size_t n = std::strlen(name);
    if (n == 0 || n > 32) return false;
    for (size_t i = 0; i < n; ++i) {
        char c = name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-')) return false;
    }
    return true;
}

ol_result OL_CALL c_registerCommand(ol_plugin self, const ol_command_desc* desc, ol_command* outCommand) noexcept {
    Server::Impl* impl = implOf(self);
    if (impl == nullptr || desc == nullptr || outCommand == nullptr) return OL_ERR_INVALID_ARG;
    if (desc->structSize < OL_COMMAND_DESC_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    if (!validCommandName(desc->name) || desc->handler == nullptr) return OL_ERR_INVALID_ARG;
    std::lock_guard lock(impl->mu);
    for (const auto& c : impl->commands)
        if (c.name == desc->name) return OL_ERR_CONFLICT;
    Server::Impl::Command c;
    c.handle = newHandle();
    c.plugin = self.value;
    c.desc = *desc;
    c.name = desc->name;
    c.help = desc->help ? desc->help : "";
    c.desc.name = nullptr;
    c.desc.help = nullptr;
    impl->commands.push_back(c);
    outCommand->value = c.handle;
    return OL_OK;
}

ol_result OL_CALL c_unregisterCommand(ol_plugin self, ol_command command) noexcept {
    Server::Impl* impl = implOf(self);
    if (impl == nullptr) return badSelf(self.value);
    std::lock_guard lock(impl->mu);
    for (auto it = impl->commands.begin(); it != impl->commands.end(); ++it) {
        if (it->handle == command.value && it->plugin == self.value) {
            impl->commands.erase(it);
            return OL_OK;
        }
    }
    return OL_ERR_STALE_HANDLE;
}

void OL_CALL captureWrite(void* sink, const char* text) noexcept {
    if (sink != nullptr && text != nullptr) static_cast<std::string*>(sink)->append(text);
}

ol_result OL_CALL c_runCommand(ol_plugin self, const char* line, char* outputBuffer, size_t capacity,
                               size_t* outLength) noexcept {
    Server::Impl* impl = implOf(self);
    if (impl == nullptr || line == nullptr || outLength == nullptr) return OL_ERR_INVALID_ARG;
    std::string text = line;
    size_t space = text.find(' ');
    std::string name = text.substr(0, space);
    std::string args = space == std::string::npos ? std::string() : text.substr(space + 1);
    ol_command_fn handler = nullptr;
    void* userData = nullptr;
    {
        std::lock_guard lock(impl->mu);
        for (const auto& c : impl->commands)
            if (c.name == name) {
                handler = c.desc.handler;
                userData = c.desc.userData;
            }
    }
    if (handler == nullptr) return OL_ERR_NOT_FOUND;
    std::string captured;
    ol_console_output out {};
    out.structSize = sizeof(out);
    out.sink = &captured;
    out.write = captureWrite;
    ol_result r = handler(args.c_str(), &out, userData);
    ol_result w = writeText(captured, outputBuffer, capacity, outLength);
    return w != OL_OK ? w : r;
}

} // namespace

void fillCoreTable(ol_core_api* c) {
    std::memset(c, 0, sizeof(*c));
    c->structSize = sizeof(ol_core_api);
    c->version = OL_API_VERSION;
    c->getLastDetail = c_getLastDetail;
    c->getCapabilities = c_getCapabilities;
    c->getPhase = c_getPhase;
    c->getImageIdentity = c_getImageIdentity;
    c->getPath = c_getPath;
    c->log = c_log;
    c->queryService = c_queryService;
    c->publishService = c_publishService;
    c->unpublishService = c_unpublishService;
    c->acquireService = c_acquireService;
    c->releaseService = c_releaseService;
    c->enumPlugins = c_enumPlugins;
    c->findPlugin = c_findPlugin;
    c->subscribe = c_subscribe;
    c->unsubscribe = c_unsubscribe;
    c->registerEvent = c_registerEvent;
    c->emitEvent = c_emitEvent;
    c->currentThread = c_currentThread;
    c->postTask = c_postTask;
    c->startWorker = c_startWorker;
    c->stopWorker = c_stopWorker;
    c->waitForStop = c_waitForStop;
    c->configGetBool = c_configGetBool;
    c->configGetInt = c_configGetInt;
    c->configGetFloat = c_configGetFloat;
    c->configGetString = c_configGetString;
    c->configSetBool = c_configSetBool;
    c->configSetInt = c_configSetInt;
    c->configSetFloat = c_configSetFloat;
    c->configSetString = c_configSetString;
    c->vfsRead = c_vfsRead;
    c->registerCommand = c_registerCommand;
    c->unregisterCommand = c_unregisterCommand;
    c->runCommand = c_runCommand;
}

/* ---- Server: plugins ----------------------------------------------------- */

Server::Server(const Options& options) : impl_(std::make_unique<Impl>(this, options)) {}

Server::~Server() {
    unloadAll();
    std::vector<ol_game> left;
    {
        std::lock_guard lock(impl_->mu);
        for (const auto& [h, g] : impl_->games) left.push_back(g->handle);
    }
    (void)left; /* games die with the server; no plugin is left to notify */
}

const ol_core_api* Server::coreApi() const noexcept { return &impl_->core; }
const ol_gameplay_backend* Server::backend() const noexcept { return &impl_->backendTable; }

ol_result Server::loadPlugin(ol_plugin_query_fn query, ol_plugin_load_fn load, ol_plugin_unload_fn unload,
                             ol_plugin* outPlugin) {
    if (outPlugin != nullptr) outPlugin->value = 0;
    if (query == nullptr || load == nullptr) return OL_ERR_INVALID_ARG;
    const ol_plugin_manifest* m = query();
    if (m == nullptr || m->structSize < OL_PLUGIN_MANIFEST_V1_SIZE || !validName(m->id, OL_PLUGIN_ID_MAX))
        return OL_ERR_INVALID_ARG;
    if (OL_VERSION_MAJOR_OF(m->apiVersion) != OL_API_VERSION_MAJOR || m->apiVersion > OL_API_VERSION)
        return OL_ERR_UNSUPPORTED_VERSION;

    auto rec = std::make_unique<PluginRec>();
    rec->handle.value = newHandle();
    rec->id = m->id;
    rec->name = m->name ? m->name : m->id;
    rec->version = m->version ? m->version : "";
    rec->flags = m->flags;
    rec->unload = unload;
    rec->seed = fnv1a(m->id);
    PluginRec* p = rec.get();
    {
        std::lock_guard lock(impl_->mu);
        for (const auto& other : impl_->plugins)
            if (other->id == m->id && other->state == OL_PLUGIN_STATE_LOADED) return OL_ERR_CONFLICT;
        p->loadIndex = (uint32_t)impl_->plugins.size();
        if ((m->requiredCaps & ~capabilities(impl_.get())) != 0) {
            p->state = OL_PLUGIN_STATE_SKIPPED;
            p->reason = OL_ERR_UNSUPPORTED;
            impl_->plugins.push_back(std::move(rec));
            return OL_ERR_UNSUPPORTED;
        }
        impl_->plugins.push_back(std::move(rec));
    }
    registerPluginHandle(p->handle.value, impl_.get());

    ol_load_params params {};
    params.structSize = OL_LOAD_PARAMS_V1_SIZE;
    params.apiVersion = OL_API_VERSION;
    params.self = p->handle;
    params.api = &impl_->core;
    params.pluginPath = p->path.c_str();
    params.dataDir = "";
    {
        std::lock_guard lock(impl_->mu);
        params.phase = impl_->phase;
    }
    uint64_t savedLoading = loadingPlugin();
    setLoadingPlugin(p->handle.value);
    ol_result r = load(&params);
    setLoadingPlugin(savedLoading);
    if (OL_FAILED(r)) {
        {
            std::lock_guard lock(impl_->mu);
            p->state = OL_PLUGIN_STATE_FAILED;
            p->reason = r;
            p->unload = nullptr;
        }
        unloadPlugin(p->handle);
        std::lock_guard lock(impl_->mu);
        p->state = OL_PLUGIN_STATE_FAILED;
        return r;
    }
    if (outPlugin != nullptr) *outPlugin = p->handle;
    return OL_OK;
}

ol_result Server::loadLibrary(const char* path, ol_plugin* outPlugin) {
#ifdef SERVER_REF_HAS_DLOPEN
    if (path == nullptr) return OL_ERR_INVALID_ARG;
    void* lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (lib == nullptr) return OL_ERR_NOT_FOUND;
    auto query = reinterpret_cast<ol_plugin_query_fn>(dlsym(lib, OL_PLUGIN_QUERY_SYMBOL));
    auto load = reinterpret_cast<ol_plugin_load_fn>(dlsym(lib, OL_PLUGIN_LOAD_SYMBOL));
    auto unload = reinterpret_cast<ol_plugin_unload_fn>(dlsym(lib, OL_PLUGIN_UNLOAD_SYMBOL));
    if (query == nullptr || load == nullptr) {
        dlclose(lib);
        return OL_ERR_NOT_FOUND;
    }
    ol_plugin handle {};
    ol_result r = loadPlugin(query, load, unload, &handle);
    std::lock_guard lock(impl_->mu);
    PluginRec* p = nullptr;
    for (auto& rec : impl_->plugins)
        if (rec->handle.value == handle.value && handle.value != 0) p = rec.get();
    if (p == nullptr) {
        /* failed or skipped: nothing of the library may run any more */
        if (!impl_->plugins.empty() && impl_->plugins.back()->library == nullptr)
            impl_->plugins.back()->path = path;
        dlclose(lib);
        return r;
    }
    p->library = lib;
    p->path = path;
    if (outPlugin != nullptr) *outPlugin = handle;
    return r;
#else
    (void)path;
    (void)outPlugin;
    return OL_ERR_UNSUPPORTED;
#endif
}

ol_result Server::unloadPlugin(ol_plugin plugin) {
    ol_plugin_unload_fn unload = nullptr;
    void* library = nullptr;
    std::vector<uint64_t> services;
    {
        std::lock_guard lock(impl_->mu);
        PluginRec* p = impl_->plugin(plugin.value);
        if (p == nullptr || p->state == OL_PLUGIN_STATE_UNLOADED) return OL_ERR_STALE_HANDLE;
        if (p->unloading) return OL_ERR_BUSY; /* already on its way out (an unload higher up the stack) */
        p->unloading = true;
        for (const auto& s : impl_->published)
            if (s.plugin == plugin.value) services.push_back(s.handle);
    }

    /* [LH-08] The publisher goes last: withdraw its services, then unload
     * the plugins holding leases on them (newest first), so the tables stay
     * valid while anyone can still call them. */
    for (uint64_t s : services) withdrawService(impl_.get(), s);
    for (;;) {
        ol_plugin holder {0};
        {
            std::lock_guard lock(impl_->mu);
            uint32_t newest = 0;
            for (const auto& [h, l] : impl_->leases) {
                if (std::find(services.begin(), services.end(), l.service) == services.end()) continue;
                const PluginRec* hp = impl_->plugin(l.holder);
                if (l.holder == plugin.value || hp == nullptr || hp->unloading) continue;
                if (holder.value == 0 || hp->loadIndex >= newest) {
                    holder.value = l.holder;
                    newest = hp->loadIndex;
                }
            }
        }
        if (holder.value == 0) break;
        unloadPlugin(holder);
    }
    {
        /* What is left: the publisher's own leases, and holders that are
         * themselves unloading further up the stack (a cycle). Both end
         * with this unload. */
        std::lock_guard lock(impl_->mu);
        for (auto it = impl_->leases.begin(); it != impl_->leases.end();) {
            auto next = std::next(it);
            if (std::find(services.begin(), services.end(), it->second.service) != services.end()) {
                if (it->second.holder != plugin.value) {
                    const PluginRec* hp = impl_->plugin(it->second.holder);
                    impl_->logs.push_back(LogLine {hp != nullptr ? hp->id : std::string(), OL_LOG_WARN, 0,
                                                   "lease released: its service's publisher unloaded"});
                }
                dropLease(impl_.get(), it);
            }
            it = next;
        }
        PluginRec* p = impl_->plugin(plugin.value);
        if (p != nullptr) {
            unload = p->unload;
            p->unload = nullptr;
        }
    }
    if (unload != nullptr) unload(plugin);

    std::unique_lock lock(impl_->mu);
    PluginRec* p = impl_->plugin(plugin.value);
    for (auto& s : impl_->subs) {
        if (s->plugin != plugin.value) continue;
        s->removed = true;
        impl_->cv.wait(lock, [&] { return s->running == 0 || s->runningThread == std::this_thread::get_id(); });
    }
    impl_->subs.erase(std::remove_if(impl_->subs.begin(), impl_->subs.end(),
                                     [&](const auto& s) { return s->plugin == plugin.value; }),
                      impl_->subs.end());
    impl_->coreSubs.erase(std::remove_if(impl_->coreSubs.begin(), impl_->coreSubs.end(),
                                         [&](const CoreSub& s) { return s.plugin == plugin.value; }),
                          impl_->coreSubs.end());
    impl_->registrations.erase(std::remove_if(impl_->registrations.begin(), impl_->registrations.end(),
                                              [&](const Registration& r) { return r.plugin == plugin.value; }),
                               impl_->registrations.end());
    impl_->commands.erase(std::remove_if(impl_->commands.begin(), impl_->commands.end(),
                                         [&](const auto& c) { return c.plugin == plugin.value; }),
                          impl_->commands.end());
    /* queued actions: dropped now in games this thread owns; other games
     * drop them at their next safe point (applyPending skips the plugin) */
    for (auto& [h, g] : impl_->games) {
        if (g->owner != std::this_thread::get_id()) continue;
        g->pending.erase(std::remove_if(g->pending.begin(), g->pending.end(),
                                        [&](const PendingAction& a) { return a.plugin == plugin.value; }),
                         g->pending.end());
    }
    impl_->tasks.erase(std::remove_if(impl_->tasks.begin(), impl_->tasks.end(),
                                      [&](const auto& t) { return t.first == plugin.value; }),
                       impl_->tasks.end());
    /* the leases this plugin holds on other plugins' services */
    for (auto it = impl_->leases.begin(); it != impl_->leases.end();) {
        auto next = std::next(it);
        if (it->second.holder == plugin.value) dropLease(impl_.get(), it);
        it = next;
    }
    bool leased = false; /* a lease on its tables still live: keep the code mapped */
    for (const auto& [h, l] : impl_->leases)
        for (const auto& s : impl_->published)
            if (s.handle == l.service && s.plugin == plugin.value) leased = true;
    impl_->published.erase(std::remove_if(impl_->published.begin(), impl_->published.end(),
                                          [&](const auto& s) { return s.plugin == plugin.value; }),
                           impl_->published.end());
    if (p != nullptr) {
        p->state = OL_PLUGIN_STATE_UNLOADED;
        p->unloading = false;
        p->subscriptions = 0;
        library = leased ? nullptr : p->library;
        p->library = nullptr;
    }
    lock.unlock();
    unregisterPluginHandle(plugin.value);
#ifdef SERVER_REF_HAS_DLOPEN
    if (library != nullptr) dlclose(library);
#else
    (void)library;
#endif
    return OL_OK;
}

void Server::unloadAll() {
    std::vector<ol_plugin> order;
    {
        std::lock_guard lock(impl_->mu);
        impl_->phase = OL_PHASE_SHUTDOWN;
        for (auto it = impl_->plugins.rbegin(); it != impl_->plugins.rend(); ++it)
            if ((*it)->state == OL_PLUGIN_STATE_LOADED || (*it)->state == OL_PLUGIN_STATE_FAULTED)
                order.push_back((*it)->handle);
    }
    for (ol_plugin p : order) unloadPlugin(p);
}

uint32_t Server::faultCount(ol_plugin plugin) const {
    std::lock_guard lock(impl_->mu);
    const PluginRec* p = impl_->plugin(plugin.value);
    return p ? p->faultCount : 0;
}

bool Server::faulted(ol_plugin plugin) const {
    std::lock_guard lock(impl_->mu);
    const PluginRec* p = impl_->plugin(plugin.value);
    return p != nullptr && p->faulted;
}

void Server::setConfigInt(const char* pluginId, const char* key, int64_t value) {
    std::lock_guard lock(impl_->mu);
    impl_->configInts[{pluginId ? pluginId : "", key}] = value;
}

void Server::setConfigString(const char* pluginId, const char* key, const char* value) {
    std::lock_guard lock(impl_->mu);
    impl_->configStrings[{pluginId ? pluginId : "", key}] = value ? value : "";
}

void Server::addObserver(Observer* observer) {
    std::lock_guard lock(impl_->mu);
    impl_->observers.push_back(observer);
}

void Server::removeObserver(Observer* observer) {
    std::lock_guard lock(impl_->mu);
    impl_->observers.erase(std::remove(impl_->observers.begin(), impl_->observers.end(), observer),
                           impl_->observers.end());
}

std::vector<LogLine> Server::logLines() const {
    std::lock_guard lock(impl_->mu);
    return impl_->logs;
}

}
