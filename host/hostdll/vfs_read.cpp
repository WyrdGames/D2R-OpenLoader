// PRIVATE. vfsRead: whole-file reads through the game's classic::archive file objects.

#include "vfs_read.hpp"

#include "game_symbols.hpp"

#include <atomic>
#include <cstring>
#include <string_view>

namespace olp::host {
namespace {

struct FileFns {
    void* (*open)(const char* path) = nullptr;
    uint64_t (*size)(void* file) = nullptr;
    bool (*read)(void* file, void* buffer, size_t size, size_t* read) = nullptr;
    void (*close)(void* file) = nullptr;
};

FileFns g_fns;
std::atomic<bool> g_bound{false};
std::atomic<bool> g_running{false};

// file_open normalizes into 0x30c bytes and opens an absolute result from the disk, so only plain relative paths pass.
constexpr size_t kMaxPathBytes = 0x30c - 1;

bool isVirtualPath(std::string_view path) noexcept {
    if (path.empty() || path.size() > kMaxPathBytes || path.find(':') != std::string_view::npos) return false;
    for (size_t start = 0;;) {
        const size_t end = path.find_first_of("/\\", start);
        const std::string_view segment = path.substr(start, end == std::string_view::npos ? end : end - start);
        if (segment.empty() || segment == "." || segment == "..") return false;
        if (end == std::string_view::npos) return true;
        start = end + 1;
    }
}

int32_t OL_CALL vfsRead(const char* path, void* buffer, size_t capacity, size_t* outBytesRead, void*) noexcept {
    if (!outBytesRead) return OL_ERR_INVALID_ARG;
    *outBytesRead = 0;
    if (!path || (!buffer && capacity) || !isVirtualPath(path)) return OL_ERR_INVALID_ARG;
    if (!g_bound.load(std::memory_order_acquire) || !g_running.load(std::memory_order_acquire)) return OL_ERR_UNAVAILABLE;

    void* file = g_fns.open(path);
    if (!file) return OL_ERR_NOT_FOUND;
    const uint64_t size = g_fns.size(file);
    int32_t status = OL_OK;
    if (size > capacity) {
        *outBytesRead = static_cast<size_t>(size);
        status = OL_ERR_BUFFER_TOO_SMALL;
    } else if (size) {
        size_t got = 0;
        if (g_fns.read(file, buffer, static_cast<size_t>(size), &got) && got == size) *outBytesRead = got;
        else status = OL_ERR_INTERNAL;
    }
    g_fns.close(file);
    return status;
}

template <typename F>
bool resolve(const char* name, F& out) noexcept {
    uint64_t v = 0;
    if (!lookupGameSymbol(name, OL_CR_BIND_FN, v)) return false;
    out = reinterpret_cast<F>(static_cast<uintptr_t>(v));
    return true;
}

}  // namespace

const char* bindVfs() noexcept {
    unbindVfs();
    FileFns fns;
    if (!resolve("game.fn.file_open", fns.open)) return "game.fn.file_open";
    if (!resolve("game.fn.file_size", fns.size)) return "game.fn.file_size";
    if (!resolve("game.fn.file_read", fns.read)) return "game.fn.file_read";
    if (!resolve("game.fn.file_close", fns.close)) return "game.fn.file_close";
    g_fns = fns;
    g_bound.store(true, std::memory_order_release);
    return nullptr;
}

void unbindVfs() noexcept {
    g_bound.store(false, std::memory_order_release);
    g_running.store(false, std::memory_order_release);
}

void vfsGameRunning() noexcept {
    g_running.store(true, std::memory_order_release);
}

ol_vfs_read_fn vfsReadService() noexcept {
    return g_bound.load(std::memory_order_acquire) ? &vfsRead : nullptr;
}

}  // namespace olp::host
