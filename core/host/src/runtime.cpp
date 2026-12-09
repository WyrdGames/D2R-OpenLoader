#include <openloader/core/runtime.h>

namespace openloader::core {

namespace {

const char* OrNull(const std::string& text) noexcept {
	return text.empty() ? nullptr : text.c_str();
}

const wchar_t* OrNull(const std::wstring& text) noexcept {
	return text.empty() ? nullptr : text.c_str();
}

}

void PluginRuntime::BindContext(const D2RL::PluginApi* api, uintptr_t exeBase, uint32_t runtimeFlags, uint32_t launchPlatform,
                                uint32_t modDataVersionBuild) noexcept {
	context                     = {};
	context.contextSize         = D2RL::PluginContextSize;
	context.abiVersion          = abi;
	context.api                 = api;
	context.loadScope           = scope;
	context.exeBase             = exeBase;
	context.pluginId            = OrNull(id);
	context.activeMod           = OrNull(activeMod);
	context.modDirectory        = OrNull(modDirectory);
	context.pluginConfigPath    = OrNull(configPath);
	context.pluginLogPath       = OrNull(logPath);
	context.scopeRootDirectory  = OrNull(scopeRootDirectory);
	context.pluginDirectory     = OrNull(pluginDirectory);
	context.pluginPath          = OrNull(pluginPath);
	context.modSupportDirectory = OrNull(modSupportDirectory);
	context.buildVersion        = OrNull(buildVersion);
	context.buildName           = OrNull(buildName);
	context.runtimeFlags        = runtimeFlags;
	context.launchPlatform      = launchPlatform;
	context.modDataVersionBuild = modDataVersionBuild;
}

}
