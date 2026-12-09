#include "openloader/patching/patching.h"

#include "hook_engine.h"

#include <mutex>
#include <unordered_map>

namespace openloader::patching {
namespace {
std::mutex g_hostHooksMutex;
std::unordered_map<void*, hooks::LinkId> g_hostHooks;
}  // namespace

int InstallHostInlineHook(void* target, void* detour, void** original) noexcept {
	std::lock_guard lock(g_hostHooksMutex);
	hooks::LinkId link = 0;
	auto status = hooks::Create(target, detour, original, &link);
	if (status != hooks::Status::Ok) return static_cast<int>(status);
	status = hooks::Enable(target);
	if (status != hooks::Status::Ok) {
		hooks::Remove(target, link);
		return static_cast<int>(status);
	}
	try {
		g_hostHooks.emplace(target, link);
	} catch (...) {
		hooks::Remove(target, link);
		return static_cast<int>(hooks::Status::MemoryAlloc);
	}
	return static_cast<int>(hooks::Status::Ok);
}

int RemoveHostInlineHook(void* target) noexcept {
	std::lock_guard lock(g_hostHooksMutex);
	const auto it = g_hostHooks.find(target);
	if (it == g_hostHooks.end()) return static_cast<int>(hooks::Status::NotCreated);
	const auto status = hooks::Remove(target, it->second);
	g_hostHooks.erase(it);
	return static_cast<int>(status);
}

}  // namespace openloader::patching
