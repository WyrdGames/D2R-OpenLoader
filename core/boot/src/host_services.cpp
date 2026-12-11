#include <openloader_boot/host_services.hpp>
#include <openloader_boot/stats.hpp>

#include <chrono>
#include <cstdio>

namespace openloader::boot {

namespace {

const char* levelLabel(int32_t level) noexcept {
    switch (level) {
        case OL_LOG_TRACE: return "TRACE";
        case OL_LOG_DEBUG: return "DEBUG";
        case OL_LOG_INFO: return "INFO";
        case OL_LOG_WARN: return "WARN";
        default: return "ERROR";
    }
}

void writeStderr(int32_t level, const char* subsystem, const char* message) noexcept {
    std::fprintf(stderr, "[OpenLoaderCore][%s][%s] %s\n", levelLabel(level), subsystem, message);
    std::fflush(stderr);
}

} // namespace

void HostServicesImpl::close() noexcept {
    gate_.close();
    // Host services are never called again; wait out the calls already inside one.
    while (!gate_.waitIdle(std::chrono::steady_clock::now() + std::chrono::seconds(60))) {
    }
}

void HostServicesImpl::log(ol_log_level_t level, const char* subsystem, const char* message) noexcept {
    const int32_t value = static_cast<int32_t>(level);
    const bool known = value >= OL_LOG_TRACE && value <= OL_LOG_ERROR;
    if (known && value < minLevel_.load(std::memory_order_relaxed)) {
        return;
    }
    const char* sub = subsystem != nullptr ? subsystem : "core";
    const char* text = message != nullptr ? message : "";
    if (services_.logSink != nullptr && gate_.tryEnter()) {
        services_.logSink(known ? value : OL_LOG_ERROR, sub, text, services_.userData);
        gate_.leave();
        return;
    }
    writeStderr(known ? value : OL_LOG_ERROR, sub, text);
}

int32_t HostServicesImpl::postToGameThread(ol_task_fn task, void* taskContext) noexcept {
    if (task == nullptr || services_.postToGameThread == nullptr || !gate_.tryEnter()) {
        return OL_ERR_UNAVAILABLE;
    }
    const int32_t status = services_.postToGameThread(task, taskContext, services_.userData);
    gate_.leave();
    return status;
}

int32_t HostServicesImpl::vfsRead(const char* virtualPath, void* buffer, size_t capacity, size_t* outBytesRead) noexcept {
    if (virtualPath == nullptr || outBytesRead == nullptr) {
        return OL_ERR_INVALID_ARG;
    }
    if (services_.vfsRead == nullptr || !gate_.tryEnter()) {
        return OL_ERR_UNAVAILABLE;
    }
    const int32_t status = services_.vfsRead(virtualPath, buffer, capacity, outBytesRead, services_.userData);
    gate_.leave();
    if (status == OL_OK) {
        sessionStats().vfsReads.fetch_add(1, std::memory_order_relaxed);
    }
    return status;
}

int32_t HostServicesImpl::resolveGameSymbol(const char* name, ol_symbol_kind_t kind, uint64_t* outValue) noexcept {
    if (name == nullptr || outValue == nullptr || kind < OL_SYM_FN || kind > OL_SYM_VAR) {
        return OL_SYM_BAD_ARGS;
    }
    if (services_.resolveGameSymbol == nullptr || !gate_.tryEnter()) {
        return OL_SYM_NOT_FOUND;
    }
    uint64_t value = 0;
    const int32_t status = services_.resolveGameSymbol(name, static_cast<uint32_t>(kind), &value, services_.userData);
    gate_.leave();
    if (status == OL_SYM_OK) {
        *outValue = value;
    }
    return status;
}

} // namespace openloader::boot
