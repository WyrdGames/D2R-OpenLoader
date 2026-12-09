#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <openloader/core/core.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace openloader::core {

namespace {

constexpr uintmax_t MaxConfigFileSize = 1024 * 1024;

std::shared_ptr<PluginRuntime> Resolve(const D2RL::PluginContext* context) {
	Core* core = Core::Active();
	if (core == nullptr || context == nullptr) {
		return nullptr;
	}
	return core->ResolveRuntime(context);
}

void Log(const D2RL::PluginContext* context, LogLevel level, const char* message) noexcept {
	try {
		if (message == nullptr) {
			return;
		}
		if (auto runtime = Resolve(context)) {
			Core::Active()->PluginLog(*runtime, level, message);
		}
	} catch (...) {
	}
}

void __cdecl ApiLogInfo(const D2RL::PluginContext* context, const char* message) noexcept {
	Log(context, LogLevel::Info, message);
}

void __cdecl ApiLogWarn(const D2RL::PluginContext* context, const char* message) noexcept {
	Log(context, LogLevel::Warn, message);
}

void __cdecl ApiLogError(const D2RL::PluginContext* context, const char* message) noexcept {
	Log(context, LogLevel::Error, message);
}

// WritePluginConfigFile. Writes through a temporary file so a
// reader never sees a partial config.
bool WriteConfigFile(const std::wstring& path, std::string_view text, bool onlyIfMissing) {
	std::error_code       error;
	std::filesystem::path target(path);
	if (onlyIfMissing && std::filesystem::exists(target, error)) {
		return true;
	}
	if (target.has_parent_path()) {
		std::filesystem::create_directories(target.parent_path(), error);
	}
	std::filesystem::path temporary = target;
	temporary += L".tmp";
	{
		std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
		if (!out) {
			return false;
		}
		out.write(text.data(), static_cast<std::streamsize>(text.size()));
		if (!out) {
			return false;
		}
	}
	const DWORD flags = onlyIfMissing ? MOVEFILE_WRITE_THROUGH : MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH;
	if (!MoveFileExW(temporary.c_str(), target.c_str(), flags)) {
		const bool alreadyCreated = onlyIfMissing && GetLastError() == ERROR_ALREADY_EXISTS;
		std::filesystem::remove(temporary, error);
		return alreadyCreated;
	}
	return true;
}

bool __cdecl ApiEnsureConfig(const D2RL::PluginContext* context, const char* defaultToml) noexcept {
	try {
		auto runtime = Resolve(context);
		if (!runtime || runtime->configPath.empty()) {
			return false;
		}
		std::lock_guard lock(runtime->configMutex);
		return WriteConfigFile(runtime->configPath, defaultToml != nullptr ? defaultToml : "", true);
	} catch (...) {
		return false;
	}
}

bool __cdecl ApiReadConfig(const D2RL::PluginContext* context, char* output, uint32_t outputSize, uint32_t* requiredSize) noexcept {
	try {
		auto runtime = Resolve(context);
		if (!runtime || runtime->configPath.empty()) {
			return false;
		}
		std::lock_guard lock(runtime->configMutex);
		std::error_code error;
		const auto      size = std::filesystem::file_size(runtime->configPath, error);
		if (error || size > MaxConfigFileSize) {
			return false;
		}
		std::ifstream in(std::filesystem::path(runtime->configPath), std::ios::binary);
		if (!in) {
			return false;
		}
		std::string text(static_cast<size_t>(size), '\0');
		in.read(text.data(), static_cast<std::streamsize>(text.size()));
		if (static_cast<uintmax_t>(in.gcount()) != size) {
			return false;
		}
		const auto needed = static_cast<uint32_t>(text.size() + 1);
		if (requiredSize != nullptr) {
			*requiredSize = needed;
		}
		if (output == nullptr || outputSize < needed) {
			return false;
		}
		std::memcpy(output, text.data(), text.size());
		output[text.size()] = '\0';
		return true;
	} catch (...) {
		return false;
	}
}

bool __cdecl ApiWriteConfig(const D2RL::PluginContext* context, const char* tomlText) noexcept {
	try {
		auto runtime = Resolve(context);
		if (!runtime || runtime->configPath.empty() || tomlText == nullptr) {
			return false;
		}
		std::lock_guard lock(runtime->configMutex);
		return WriteConfigFile(runtime->configPath, tomlText, false);
	} catch (...) {
		return false;
	}
}

// Runs a patch backend call with an owner use held (states 0 and 2).
template <typename Call>
bool WithPatchBackend(const D2RL::PluginContext* context, Call&& call) noexcept {
	try {
		Core* core = Core::Active();
		if (core == nullptr || core->Options().patching == nullptr) {
			return false;
		}
		OwnerUse use = core->Owners().Acquire(context, AcquirePolicy::Active);
		if (!use) {
			return false;
		}
		return call(*core->Options().patching, use.Snapshot().key);
	} catch (...) {
		return false;
	}
}

bool __cdecl ApiPatchBytes(const D2RL::PluginContext* context, uint64_t rva, const void* expected, uint32_t expectedSize,
                           const void* bytes, uint32_t size) noexcept {
	return WithPatchBackend(context, [&](PatchApiBackend& backend, const OwnerKey& owner) {
		return backend.PatchBytes(owner, rva, expected, expectedSize, bytes, size);
	});
}

bool __cdecl ApiPatchFill(const D2RL::PluginContext* context, uint64_t rva, const void* expected, uint32_t expectedSize,
                          uint8_t value, uint32_t size) noexcept {
	return WithPatchBackend(context, [&](PatchApiBackend& backend, const OwnerKey& owner) {
		return backend.PatchFill(owner, rva, expected, expectedSize, value, size);
	});
}

bool __cdecl ApiPatchWrite(const D2RL::PluginContext* context, uint64_t rva, const void* expected, uint32_t expectedSize,
                           uint64_t value, uint32_t size) noexcept {
	return WithPatchBackend(context, [&](PatchApiBackend& backend, const OwnerKey& owner) {
		return backend.PatchWrite(owner, rva, expected, expectedSize, value, size);
	});
}

bool __cdecl ApiPatchRel32(const D2RL::PluginContext* context, uint64_t rva, const void* expected, uint32_t expectedSize,
                           uint64_t targetRva, uint32_t size, D2RL::Rel32PatchKind kind) noexcept {
	return WithPatchBackend(context, [&](PatchApiBackend& backend, const OwnerKey& owner) {
		return backend.PatchRel32(owner, rva, expected, expectedSize, targetRva, size, kind);
	});
}

bool __cdecl ApiCheckExpectedBytes(const D2RL::PluginContext* context, uint64_t rva, const void* expected,
                                   uint32_t expectedSize) noexcept {
	return WithPatchBackend(context, [&](PatchApiBackend& backend, const OwnerKey& owner) {
		return backend.CheckExpectedBytes(owner, rva, expected, expectedSize);
	});
}

bool __cdecl ApiInstallInlineHook(const D2RL::PluginContext* context, const D2RL::InlineHookRegistration* hook) noexcept {
	if (hook == nullptr || hook->registrationSize < D2RL::InlineHookRegistrationRequiredSize) {
		return false;
	}
	D2RL::InlineHookRegistration copy {};
	std::memcpy(&copy, hook, std::min<size_t>(hook->registrationSize, sizeof(copy)));
	copy.registrationSize = std::min<uint32_t>(hook->registrationSize, D2RL::InlineHookRegistrationSize);
	if (copy.registrationSize < D2RL::InlineHookRegistrationOriginalSize) {
		copy.original = nullptr;
	}
	return WithPatchBackend(context, [&](PatchApiBackend& backend, const OwnerKey& owner) {
		return backend.InstallInlineHook(owner, copy);
	});
}

bool __cdecl ApiRegisterConsoleCommand(const D2RL::PluginContext* context, const D2RL::ConsoleCommandRegistration* command) noexcept {
	try {
		auto runtime = Resolve(context);
		return runtime && Core::Active()->RegisterConsoleCommand(*runtime, command);
	} catch (...) {
		return false;
	}
}

void __cdecl ApiWriteConsoleMessage(const D2RL::PluginContext* context, const char* message, D2RL::ConsoleMessageKind kind) noexcept {
	try {
		if (message == nullptr) {
			return;
		}
		auto runtime = Resolve(context);
		if (!runtime || Core::Active()->Options().console == nullptr) {
			return;
		}
		Core::Active()->Options().console->WriteMessage(&runtime->context, message, kind);
	} catch (...) {
	}
}

// PluginApiQueryService forwards to DispatchPluginServiceQuery.
D2RL::ServiceQueryResult __cdecl ApiQueryService(const D2RL::PluginContext* context, D2RL::ServiceId serviceId,
                                                 uint32_t serviceVersion, const void** service) noexcept {
	Core* core = Core::Active();
	if (core == nullptr) {
		if (context == nullptr || service == nullptr) {
			return D2RL::ServiceQueryResult::InvalidArgument;
		}
		*service = nullptr;
		return D2RL::ServiceQueryResult::OwnerInactive;
	}
	return core->Services().Query(context, serviceId, serviceVersion, service);
}

const D2RL::PluginApi PluginApiTable = [] {
	D2RL::PluginApi api {};
	api.apiSize                = D2RL::PluginApiSize;
	api.logInfo                = ApiLogInfo;
	api.logWarn                = ApiLogWarn;
	api.logError               = ApiLogError;
	api.ensureConfig           = ApiEnsureConfig;
	api.readConfig             = ApiReadConfig;
	api.writeConfig            = ApiWriteConfig;
	api.patchBytes             = ApiPatchBytes;
	api.patchFill              = ApiPatchFill;
	api.patchWrite             = ApiPatchWrite;
	api.patchRel32             = ApiPatchRel32;
	api.checkExpectedBytes     = ApiCheckExpectedBytes;
	api.registerConsoleCommand = ApiRegisterConsoleCommand;
	api.writeConsoleMessage    = ApiWriteConsoleMessage;
	api.installInlineHook      = ApiInstallInlineHook;
	api.queryService           = ApiQueryService;
	return api;
}();

static_assert(sizeof(D2RL::PluginApi) == 0xe0);
static_assert(sizeof(D2RL::PluginContext) == 0xc8);
static_assert(sizeof(D2RL::ConsoleCommandContext) == 0x40);

}

const D2RL::PluginApi& Core::Api() noexcept {
	return PluginApiTable;
}

void Core::PluginLog(PluginRuntime& runtime, LogLevel level, const char* message) noexcept {
	try {
		const char* label = level == LogLevel::Error ? "ERROR" : level == LogLevel::Warn ? "WARN" : "INFO";
		log_->Write(level, "[" + runtime.id + "] " + message);
		if (runtime.logPath.empty()) {
			return;
		}
		std::lock_guard       lock(runtime.logMutex);
		std::error_code       error;
		std::filesystem::path path(runtime.logPath);
		std::filesystem::create_directories(path.parent_path(), error);
		SYSTEMTIME time {};
		GetLocalTime(&time);
		char prefix[64] {};
		std::snprintf(prefix, sizeof(prefix), "[%04u-%02u-%02u %02u:%02u:%02u.%03u] [%s] ", time.wYear, time.wMonth, time.wDay,
		              time.wHour, time.wMinute, time.wSecond, time.wMilliseconds, label);
		std::ofstream out(path, std::ios::binary | std::ios::app);
		// The reference log functions tag each line "Plugin:<id>" ("unknown" without an id).
		out << prefix << "[Plugin:" << (runtime.id.empty() ? std::string("unknown") : runtime.id) << "] " << message << "\r\n";
	} catch (...) {
	}
}

}
