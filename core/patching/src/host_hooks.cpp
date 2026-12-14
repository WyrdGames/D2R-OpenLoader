#include "openloader/patching/patching.h"

#include "hook_engine.h"

#include <mutex>
#include <unordered_map>

namespace openloader::patching {
namespace {
std::mutex g_hostHooksMutex;
std::unordered_map<void*, hooks::LinkId> g_hostHooks;
}  // namespace

int CreateHostInlineHook(void* target, void* detour, void** original) noexcept {
	std::lock_guard lock(g_hostHooksMutex);
	hooks::LinkId link = 0;
	const auto status = hooks::Create(target, detour, original, &link);
	if (status != hooks::Status::Ok) return static_cast<int>(status);
	try {
		g_hostHooks.emplace(target, link);
	} catch (...) {
		hooks::Remove(target, link);
		if (original != nullptr) *original = nullptr;
		return static_cast<int>(hooks::Status::MemoryAlloc);
	}
	return static_cast<int>(hooks::Status::Ok);
}

int EnableHostInlineHook(void* target) noexcept {
	std::lock_guard lock(g_hostHooksMutex);
	if (g_hostHooks.find(target) == g_hostHooks.end()) return static_cast<int>(hooks::Status::NotCreated);
	return static_cast<int>(hooks::Enable(target));
}

int DisableHostInlineHook(void* target) noexcept {
	std::lock_guard lock(g_hostHooksMutex);
	if (g_hostHooks.find(target) == g_hostHooks.end()) return static_cast<int>(hooks::Status::NotCreated);
	return static_cast<int>(hooks::Disable(target));
}

int InstallHostInlineHook(void* target, void* detour, void** original) noexcept {
	const int createStatus = CreateHostInlineHook(target, detour, original);
	if (createStatus != static_cast<int>(hooks::Status::Ok)) return createStatus;
	const int enableStatus = EnableHostInlineHook(target);
	if (enableStatus != static_cast<int>(hooks::Status::Ok)) {
		RemoveHostInlineHook(target);
		if (original != nullptr) *original = nullptr;
		return enableStatus;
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
