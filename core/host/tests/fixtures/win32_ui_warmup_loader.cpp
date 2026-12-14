#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <D2RLPlugin/context.h>
#include <D2RLPlugin/lifecycle.h>

#include <cstdarg>
#include <cstdio>
#include <filesystem>

namespace {

using RecordFn       = void(__cdecl*)(const char*);
using HelperStatusFn = int(__cdecl*)();

void Record(const char* format, ...) {
	static const auto record = reinterpret_cast<RecordFn>(
	    reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(nullptr), "D2RLTestRecord")));
	if (record == nullptr) {
		return;
	}
	char    line[512] {};
	va_list args;
	va_start(args, format);
	std::vsnprintf(line, sizeof(line), format, args);
	va_end(args);
	record(line);
}

const D2RL::PluginInfo kInfo {
	.infoSize    = sizeof(D2RL::PluginInfo),
	.abiVersion  = D2RL_PLUGIN_ABI_VERSION,
	.id          = "test.win32.warmup.loader",
	.name        = "Win32 UI Warmup Loader",
	.version     = "1.0.0",
	.author      = "Tests",
	.description = "Regression fixture for concurrent LoadLibraryW during plugin activation",
	.flags       = D2RL::PluginFlags::Shared,
	.reserved    = {},
};

constexpr int kIterations = 8;

}

D2RL_PLUGIN_EXPORT const D2RL::PluginInfo* __cdecl D2RLoaderGetPluginInfo() noexcept {
	return &kInfo;
}

D2RL_PLUGIN_EXPORT bool __cdecl D2RLoaderLoadPlugin(const D2RL::PluginContext* context) noexcept {
	if (context == nullptr || context->pluginDirectory == nullptr) {
		return false;
	}
	const std::filesystem::path helperPath = std::filesystem::path(context->pluginDirectory) / L"helper" / L"win32_ui_warmup_helper.dll";
	int loadedCount     = 0;
	int classFoundCount = 0;
	for (int i = 0; i < kIterations; ++i) {
		const HMODULE helper = LoadLibraryW(helperPath.c_str());
		if (helper == nullptr) {
			break;
		}
		++loadedCount;
		const auto status = reinterpret_cast<HelperStatusFn>(
		    reinterpret_cast<void*>(GetProcAddress(helper, "Win32UiWarmupHelperStatus")));
		if (status != nullptr && status() == 1) {
			++classFoundCount;
		}
		FreeLibrary(helper);
	}
	Record("ui_warmup:loader:done:%d:%d", loadedCount, classFoundCount);
	return loadedCount == kIterations && classFoundCount == kIterations;
}

D2RL_PLUGIN_EXPORT void __cdecl D2RLoaderUnloadPlugin() noexcept {
	Record("ui_warmup:loader:unload");
}
