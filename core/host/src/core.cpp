#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <openloader/api/ol_dispatch.h>
#include <openloader/core/core.h>
#include <openloader/core/crash_dump.h>
#include <openloader/core/load_order.h>
#include <openloader/core/plugin_order.h>
#include <openloader/core/toml_patch.h>
#include <openloader/frontend/frontend.h>
#include <openloader/gamedata/gamedata.h>
#include <openloader/runtime/runtime_services.h>
#include <openloader/ui_ext/ui_ext_service.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <set>
#include <stdexcept>

#include "olw_net.h"
#include "open_services.h"
#include "seh.h"

namespace openloader::core {

namespace {

std::atomic<Core*> g_activeCore {nullptr};

template <typename... Args>
std::string Format(const char* format, Args... args) {
	char buffer[512] {};
	std::snprintf(buffer, sizeof(buffer), format, args...);
	return buffer;
}

const char* ScopeName(D2RL::LoadScope scope) noexcept {
	return scope == D2RL::LoadScope::Mod ? "mod" : "global";
}

LogLevel LevelFor(LoadEventKind kind) noexcept {
	switch (kind) {
	case LoadEventKind::Loaded:
	case LoadEventKind::ScopeDisabled:
	case LoadEventKind::Skipped:
	case LoadEventKind::Discarded:
		return LogLevel::Info;
	case LoadEventKind::Rejected:
	case LoadEventKind::OrderEntryUnmatched:
		return LogLevel::Warn;
	default:
		return LogLevel::Error;
	}
}

LoadEvent MakeEvent(LoadEventKind kind, const std::wstring& path, std::optional<D2RL::LoadScope> scope, std::string id,
                    std::string title, std::string detail) {
	LoadEvent event;
	event.kind   = kind;
	event.path   = path;
	event.scope  = scope;
	event.id     = std::move(id);
	event.title  = std::move(title);
	event.detail = std::move(detail);
	return event;
}

LogLevel OpenLogLevel(int32_t level) noexcept {
	return level >= OL_LOG_ERROR ? LogLevel::Error : level == OL_LOG_WARN ? LogLevel::Warn : LogLevel::Info;
}

// Text copy-out under the Open API convention.
ol_result CopyOut(const std::string& text, char* buffer, size_t capacity, size_t* outLength) noexcept {
	if (outLength == nullptr) {
		return OL_ERR_INVALID_ARG;
	}
	*outLength = text.size();
	if (buffer == nullptr || capacity <= text.size()) {
		return OL_ERR_BUFFER_TOO_SMALL;
	}
	std::memcpy(buffer, text.data(), text.size());
	buffer[text.size()] = '\0';
	return OL_OK;
}

// An Open API plugin's own writable directory: <plugin directory>/<id>.
std::filesystem::path OpenDataDirectory(const PluginRuntime& runtime) {
	return std::filesystem::path(runtime.pluginDirectory) / Widen(runtime.id);
}

// The typed value at a dotted key; a read never converts, so an integer stays an integer.
ol_result ReadConfigValue(const ConfigDocument& doc, std::string_view key, ui_ext::ConfigValue& out) {
	if (!doc.Has(key)) {
		return OL_ERR_NOT_FOUND;
	}
	out = {};
	if (const auto value = doc.GetBool(key); value.ok()) {
		out.type = ui_ext::ConfigType::Bool;
		out.b    = value.value;
	} else if (const auto integer = doc.GetInt(key); integer.ok()) {
		out.type = ui_ext::ConfigType::Int;
		out.i    = integer.value;
	} else if (const auto number = doc.GetDouble(key); number.ok()) {
		out.type = ui_ext::ConfigType::Float;
		out.f    = number.value;
	} else if (auto text = doc.GetString(key); text.ok()) {
		out.type = ui_ext::ConfigType::String;
		out.s    = std::move(text.value);
	} else {
		return OL_ERR_TYPE_MISMATCH;
	}
	return OL_OK;
}

TomlPatchValue ToPatchValue(const ui_ext::ConfigValue& value) {
	switch (value.type) {
	case ui_ext::ConfigType::Bool: return value.b;
	case ui_ext::ConfigType::Int: return value.i;
	case ui_ext::ConfigType::Float: return value.f;
	case ui_ext::ConfigType::String: break;
	}
	return value.s;
}

std::pair<std::string_view, std::string_view> SplitCommand(std::string_view input) {
	size_t nameEnd = 0;
	while (nameEnd < input.size() && input[nameEnd] != ' ' && input[nameEnd] != '\t') {
		++nameEnd;
	}
	size_t argsStart = nameEnd;
	while (argsStart < input.size() && (input[argsStart] == ' ' || input[argsStart] == '\t')) {
		++argsStart;
	}
	return {input.substr(0, nameEnd), input.substr(argsStart)};
}

std::vector<OrderInput> BuildOrderInputs(const std::vector<PluginCandidate>& candidates,
                                         const std::map<std::string, std::vector<std::string>>& dependencies) {
	std::vector<OrderInput> inputs;
	inputs.reserve(candidates.size());
	for (const auto& candidate : candidates) {
		OrderInput input;
		input.id    = candidate.id;
		input.scope = candidate.scope;
		const auto appendUnique = [&](std::string_view dep) {
			if (std::find(input.dependsOn.begin(), input.dependsOn.end(), dep) == input.dependsOn.end()) {
				input.dependsOn.push_back(std::string(dep));
			}
		};
		if (const auto found = dependencies.find(candidate.id); found != dependencies.end()) {
			for (const std::string& dep : found->second) {
				appendUnique(dep);
			}
		}
		if (candidate.kind == PluginKind::OpenApi) {
			const OpenManifestCopy& manifest = candidate.open.manifest;
			for (uint32_t i = 0; i < manifest.dependencyCount; ++i) {
				if (manifest.dependencies[i].kind == OL_DEP_REQUIRES) {
					appendUnique(manifest.dependencies[i].id);
				}
			}
		}
		inputs.push_back(std::move(input));
	}
	return inputs;
}

}

class Core::UiExtConfigTables final : public ui_ext::UiExtConfig {
public:
	explicit UiExtConfigTables(Core& core) noexcept : core_(core) {}

	ol_result get(uint64_t plugin, const std::string& key, ui_ext::ConfigValue& out) noexcept override {
		try {
			ConfigDocument  doc;
			const ol_result rc = core_.ResolveOpenConfig(ol_plugin {plugin}, OL_CONFIG_PLUGIN, key.c_str(), doc);
			return OL_FAILED(rc) ? rc : ReadConfigValue(doc, key, out);
		} catch (...) {
			return OL_ERR_INTERNAL;
		}
	}

	ol_result set(uint64_t plugin, const std::string& key, const ui_ext::ConfigValue& value) noexcept override {
		try {
			// A float setting accepts an integer in the table, so applying it may make that key a float.
			return core_.WriteOpenConfig(ol_plugin {plugin}, key.c_str(), value, true);
		} catch (...) {
			return OL_ERR_INTERNAL;
		}
	}

	ol_result setBatch(uint64_t owner,
	                   const std::vector<std::pair<std::string, ui_ext::ConfigValue>>& entries) noexcept override {
		try {
			return core_.WriteOpenConfigEntries(ol_plugin {owner}, entries, true);
		} catch (...) {
			return OL_ERR_INTERNAL;
		}
	}

private:
	Core& core_;
};

std::vector<OwnerKey> OrderOwnersForUnload(const std::vector<OwnerKey>&                      reverseLoadOrder,
                                           const std::vector<std::pair<OwnerKey, OwnerKey>>& edges) {
	std::vector<OwnerKey> remaining = reverseLoadOrder;
	std::vector<OwnerKey> ordered;
	ordered.reserve(remaining.size());
	const auto isRemaining = [&](const OwnerKey& key) {
		return std::any_of(remaining.begin(), remaining.end(), [&](const OwnerKey& other) { return other == key; });
	};
	// Whether a still consumes b, directly or through other remaining owners.
	const auto consumes = [&](const OwnerKey& a, const OwnerKey& b) {
		std::vector<OwnerKey> seen {a};
		for (size_t i = 0; i < seen.size(); ++i) {
			const OwnerKey from = seen[i];
			for (const auto& [consumer, provider] : edges) {
				if (!(consumer == from) || !isRemaining(provider)) {
					continue;
				}
				if (provider == b) {
					return true;
				}
				if (std::find(seen.begin(), seen.end(), provider) == seen.end()) {
					seen.push_back(provider);
				}
			}
		}
		return false;
	};
	while (!remaining.empty()) {
		auto next = std::find_if(remaining.begin(), remaining.end(), [&](const OwnerKey& provider) {
			return std::none_of(edges.begin(), edges.end(), [&](const auto& edge) {
				return edge.second == provider && !(edge.first == provider) && isRemaining(edge.first);
			});
		});
		if (next == remaining.end()) {
			// A cycle: break one that nothing outside it consumes, so what it consumes still comes after it.
			next = std::find_if(remaining.begin(), remaining.end(), [&](const OwnerKey& member) {
				return std::all_of(remaining.begin(), remaining.end(), [&](const OwnerKey& other) {
					return !consumes(other, member) || consumes(member, other);
				});
			});
		}
		ordered.push_back(*next);
		remaining.erase(next);
	}
	return ordered;
}

Core::Core(CoreOptions options)
	: options_(std::move(options)), log_(options_.log != nullptr ? options_.log : &DefaultLogSink()), services_(owners_) {
	Core* expected = nullptr;
	if (!g_activeCore.compare_exchange_strong(expected, this)) {
		throw std::logic_error("another openloader::core::Core is already active");
	}
	gameImageBase_.store(options_.gameImageBase);
	// Everything the gameplay-fault path needs from the loader (where the dump helper is) is looked up now, not when
	// a plugin has just faulted.
	PrepareCrashDump();
	try {
		openApi_ = std::make_unique<api::OlSession>();
		if (api::OlSession::Active() != openApi_.get()) {
			throw std::logic_error("another Open API session is already active");
		}
		openApi_->onLog = [this](ol_plugin self, int32_t level, const char* text) {
			if (const auto runtime = ResolveOpenRuntime(self)) {
				PluginLog(*runtime, OpenLogLevel(level), text);
			}
		};
		openApi_->Events().SetCallbackGuard(
		    [](ol_event_fn callback, const ol_event* event, void* userData, api::FaultCapture* fault) noexcept {
			    return detail::GuardedEventCallback(callback, event, userData, fault) == detail::CallStatus::Ok;
		    },
		    [this](ol_plugin owner, uint32_t eventId, const api::FaultCapture& fault) { HandleOpenEventFault(owner, eventId, fault); });
		openApi_->onGetPath = [this](ol_plugin self, uint32_t kind, char* buffer, size_t capacity, size_t* outLength) {
			return OpenPath(self, kind, buffer, capacity, outLength);
		};
		openApi_->onConfigGetBool = [this](ol_plugin self, uint32_t scope, const char* key, int32_t* outValue) {
			return OpenConfigGetBool(self, scope, key, outValue);
		};
		openApi_->onConfigGetInt = [this](ol_plugin self, uint32_t scope, const char* key, int64_t* outValue) {
			return OpenConfigGetInt(self, scope, key, outValue);
		};
		openApi_->onConfigGetFloat = [this](ol_plugin self, uint32_t scope, const char* key, double* outValue) {
			return OpenConfigGetFloat(self, scope, key, outValue);
		};
		openApi_->onConfigGetString = [this](ol_plugin self, uint32_t scope, const char* key, char* buffer, size_t capacity,
		                                     size_t* outLength) {
			return OpenConfigGetString(self, scope, key, buffer, capacity, outLength);
		};
		openApi_->onConfigSetBool = [this](ol_plugin self, const char* key, int32_t value) {
			return OpenConfigSetBool(self, key, value);
		};
		openApi_->onConfigSetInt = [this](ol_plugin self, const char* key, int64_t value) {
			return OpenConfigSetInt(self, key, value);
		};
		openApi_->onConfigSetFloat = [this](ol_plugin self, const char* key, double value) {
			return OpenConfigSetFloat(self, key, value);
		};
		openApi_->onConfigSetString = [this](ol_plugin self, const char* key, const char* value) {
			return OpenConfigSetString(self, key, value);
		};
		openServices_ = std::make_unique<OpenServices>(openApi_->Table(), openApi_->Phase(), [this](uint32_t level, const char* line) {
			log_->Write(level == OL_LOG_ERROR ? LogLevel::Error : level == OL_LOG_WARN ? LogLevel::Warn : LogLevel::Info, line);
		});
		openServices_->Connect(*openApi_);
		openServices_->SetUiExtConfig(std::make_unique<UiExtConfigTables>(*this));
		openServices_->SetUiExtOwnerNameResolver([this](uint64_t owner) { return ResolveOpenPluginDisplayName(owner); });
		openServices_->SetOverlayCallbackGuard(
		    [](ol_draw_fn callback, const ol_draw_context* dc, void* userData, api::FaultCapture* fault) noexcept {
			    return detail::GuardedOverlayDraw(callback, dc, userData, fault) == detail::CallStatus::Ok;
		    },
		    [this](ol_plugin owner, const api::FaultCapture& fault) { HandleOpenOverlayFault(owner, fault); });
		openApi_->onPhaseChanged = [this](uint32_t phase) { openServices_->SetPhase(phase); };
		openApi_->onQueryService = [this](ol_plugin, uint32_t id, uint32_t minVersion, const void** table) {
			return openServices_->Query(id, minVersion, table);
		};
		SyncOpenCapabilities();
		runtime::register_runtime_services(*this);
		if (options_.optionalServices) {
			frontend::register_frontend_services(*this);
			gamedata::register_gamedata_services(*this);
		}
	} catch (...) {
		openServices_.reset();
		openApi_.reset();
		g_activeCore.store(nullptr);
		throw;
	}
}

void Core::SetDependencySource(DependencySource* source) noexcept {
	options_.dependencies = source;
}

Core::~Core() {
	olnet::JoinSession* boundSession = nullptr;
	{
		std::lock_guard lock(policyMutex_);
		boundSession                   = boundJoinSession_;
		boundJoinSession_              = nullptr;
		sessionPolicyObserver_         = nullptr;
		sessionPolicyObserverUserData_ = nullptr;
	}
	if (boundSession != nullptr) {
		boundSession->setDevToolsPolicyCallback({});
	}
	bool anyLoaded = false;
	{
		std::lock_guard lock(mutex_);
		anyLoaded = !loaded_.empty();
	}
	if (anyLoaded) {
		UnloadLoadedPlugins();
	}
	SweepRetainedPlugins();
	Core* expected = this;
	g_activeCore.compare_exchange_strong(expected, nullptr);
}

Core* Core::Active() noexcept {
	return g_activeCore.load();
}

void Core::Report(LoadReport& report, LoadEvent event) {
	std::string line = event.title;
	if (!event.detail.empty()) {
		line += ": " + event.detail;
	}
	if (!event.path.empty()) {
		line += " (" + Narrow(event.path) + ")";
	}
	log_->Write(LevelFor(event.kind), line);
	report.events.push_back(std::move(event));
}

LoadReport Core::LoadStartupPlugins(const LoaderSettings& settings) {
	gameImageBase_.store(settings.exeBase);
	LoadReport                   report;
	std::vector<D2RL::LoadScope> enabled;
	for (const auto scope : {D2RL::LoadScope::Mod, D2RL::LoadScope::Global}) {
		const ScopeGate gate = GetScopeGate(settings, scope);
		if (gate == ScopeGate::Enabled) {
			enabled.push_back(scope);
		} else if (gate != ScopeGate::NoActiveMod) {
			Report(report, MakeEvent(LoadEventKind::ScopeDisabled, ResolveScope(settings, scope).pluginDirectory.wstring(), scope, {},
			                         Format("Skipping %s plugins", ScopeName(scope)), DescribeScopeGate(gate, scope)));
		}
	}
	const size_t excluded = LoadEnabledScopes(settings, enabled, report);
	FinishLoadRound(report, excluded);
	return report;
}

void Core::FinishLoadRound(const LoadReport& report, size_t excluded) {
	log_->Write(LogLevel::Info, "Plugin loading finished.");
	if (allLoadedFired_.exchange(true)) {
		return;
	}
	// Every candidate that did not load counts once. Issue-only dependency events (no path)
	// describe excluded candidates, which come in through excluded instead.
	size_t notLoaded = excluded;
	for (const LoadEvent& event : report.events) {
		switch (event.kind) {
		case LoadEventKind::Failed:
		case LoadEventKind::Rejected:
		case LoadEventKind::Skipped:
		case LoadEventKind::Discarded:
			++notLoaded;
			break;
		case LoadEventKind::DependencyIssue:
			notLoaded += event.path.empty() ? 0 : 1;
			break;
		default:
			break;
		}
	}
	openApi_->Events().FireAllLoaded(static_cast<uint32_t>(report.Count(LoadEventKind::Loaded)), static_cast<uint32_t>(notLoaded));
}

size_t Core::LoadEnabledScopes(const LoaderSettings& settings, const std::vector<D2RL::LoadScope>& scopes, LoadReport& report) {
	std::vector<PluginCandidate> candidates;
	const LoadedScopeLookup      lookup = [this](std::string_view id) { return FindLoadedScope(id); };
	for (const auto scope : scopes) {
		const ScopeLayout       layout = ResolveScope(settings, scope);
		const EnumerationResult files  = EnumeratePluginDlls(layout.pluginDirectory);
		if (!files.ok) {
			Report(report, MakeEvent(LoadEventKind::ScopeError, layout.pluginDirectory.wstring(), scope, {},
			                         Format("Could not check %s plugins: Windows error %lu", ScopeName(scope), files.windowsError), {}));
			continue;
		}
		for (size_t i = 0; i < files.files.size(); ++i) {
			const std::wstring path  = files.files[i].wstring();
			ProbeResult        probe = ProbePluginCandidate(path, scope, i, lookup);
			if (probe.outcome == ProbeOutcome::Accepted) {
				if (HeldFromEarlierLoad(*probe.candidate)) {
					Report(report, MakeEvent(LoadEventKind::Rejected, probe.candidate->path, probe.candidate->scope,
					                         probe.candidate->id, "Plugin is still held from an earlier load",
					                         Format("Plugin '%s' still has an active service lease from an earlier load",
					                                probe.candidate->id.c_str())));
					probe.candidate->module.Reset();
					continue;
				}
				candidates.push_back(std::move(*probe.candidate));
				continue;
			}
			const LoadEventKind kind = probe.outcome == ProbeOutcome::Failed    ? LoadEventKind::Failed
			                           : probe.outcome == ProbeOutcome::Skipped ? LoadEventKind::Skipped
			                                                                    : LoadEventKind::Rejected;
			Report(report, MakeEvent(kind, path, scope, {}, probe.title, probe.detail));
		}
	}

	const std::vector<OrderInput> inputs = BuildOrderInputs(candidates, settings.dependencies);
	const OrderResult             order  = OrderPlugins(inputs, settings.loadOrder);
	for (const auto& [index, reason] : order.dropped) {
		PluginCandidate& candidate = candidates[index];
		if (reason == DropReason::SameScopeDuplicate) {
			Report(report, MakeEvent(LoadEventKind::Discarded, candidate.path, candidate.scope, candidate.id,
			                         "Another plugin with this id was discovered",
			                         Format("Plugin id '%s' is already in use by a %s plugin", candidate.id.c_str(), ScopeName(candidate.scope))));
		} else {
			Report(report, MakeEvent(LoadEventKind::Discarded, candidate.path, candidate.scope, candidate.id,
			                         "mod version selected by active mod",
			                         Format("The active mod provides plugin '%s'", candidate.id.c_str())));
		}
		candidate.module.Reset();
	}
	for (const OrderIssue& issue : order.issues) {
		if (issue.kind == OrderIssueKind::UnmatchedOrderEntry) {
			Report(report, MakeEvent(LoadEventKind::OrderEntryUnmatched, {}, std::nullopt, issue.id, "Plugin load order",
			                         Format("Plugin load order entry '%s' does not match an enabled plugin", issue.id.c_str())));
		} else if (issue.kind != OrderIssueKind::DuplicateId) {
			Report(report, MakeEvent(LoadEventKind::DependencyIssue, {}, std::nullopt, issue.id, issue.text, {}));
		}
	}
	for (const size_t index : order.excluded) {
		candidates[index].module.Reset();
	}
	std::set<std::string> loadedIds;
	for (const size_t index : order.ordered) {
		PluginCandidate& candidate = candidates[index];
		// A dependency that failed to load keeps its dependents out as well.
		const auto missing = std::find_if(inputs[index].dependsOn.begin(), inputs[index].dependsOn.end(),
		                                  [&](const std::string& id) { return !loadedIds.contains(id); });
		if (missing != inputs[index].dependsOn.end()) {
			Report(report, MakeEvent(LoadEventKind::DependencyIssue, candidate.path, candidate.scope, candidate.id,
			                         "OL-ORDER-BLOCKED " + candidate.id + " requires " + *missing, {}));
			candidate.module.Reset();
			continue;
		}
		if (ActivateCandidate(candidate, MakeEnv(settings, candidate.scope), report)) {
			loadedIds.insert(candidate.id);
		}
	}
	return order.excluded.size();
}

Core::ActivationEnv Core::MakeEnv(const LoaderSettings& settings, D2RL::LoadScope scope) {
	ActivationEnv env;
	env.layout       = ResolveScope(settings, scope);
	env.activeMod    = settings.activeMod;
	env.buildVersion = settings.buildVersion;
	env.buildName    = settings.buildName;
	if (!settings.activeMod.empty()) {
		const ScopeLayout modLayout = ResolveScope(settings, D2RL::LoadScope::Mod);
		env.modDirectory            = modLayout.root.wstring();
		env.modSupportDirectory     = modLayout.loaderDirectory.wstring();
	}
	env.exeBase             = settings.exeBase;
	env.runtimeFlags        = settings.runtimeFlags;
	env.launchPlatform      = settings.launchPlatform;
	env.modDataVersionBuild = settings.modDataVersionBuild;
	return env;
}

bool Core::ActivateCandidate(PluginCandidate& candidate, const ActivationEnv& env, LoadReport& report) {
	const bool open = candidate.kind == PluginKind::OpenApi;
	const auto fail = [&](std::string title, std::string detail) {
		Report(report, MakeEvent(LoadEventKind::Failed, candidate.path, candidate.scope, candidate.id, std::move(title), std::move(detail)));
		candidate.module.Reset();
		return false;
	};

	if (HeldFromEarlierLoad(candidate)) {
		Report(report, MakeEvent(LoadEventKind::Rejected, candidate.path, candidate.scope, candidate.id,
		                         "Plugin is still held from an earlier load",
		                         Format("Plugin id '%s' and its file stay reserved until the session ends: another plugin still leases from it",
		                                candidate.id.c_str())));
		candidate.module.Reset();
		return false;
	}

	if (open) {
		if ((candidate.open.manifest.flags & OL_PLUGIN_FLAG_DEV_TOOL) != 0u) {
			const ol_session_policy policy = SessionPolicy();
			if (!PolicyAllowsDevPlugins(policy)) {
				Report(report,
				       MakeEvent(LoadEventKind::Skipped, candidate.path, candidate.scope, candidate.id,
				                 "Dev-tool plugin skipped before load by session policy",
				                 Format("Plugin '%s' declares OL_PLUGIN_FLAG_DEV_TOOL (serverManaged=%u, allowDevTools=%u, policyFlags=0x%x)",
				                        candidate.id.c_str(), static_cast<unsigned>(policy.serverManaged),
				                        static_cast<unsigned>(policy.allowDevTools), static_cast<unsigned>(policy.policyFlags))));
				candidate.module.Reset();
				return false;
			}
		}
		const uint64_t missing = candidate.open.manifest.requiredCaps & ~openApi_->Capabilities();
		if (missing != 0) {
			Report(report, MakeEvent(LoadEventKind::Skipped, candidate.path, candidate.scope, candidate.id,
			                         "Plugin needs features this session does not have",
			                         Format("Missing capability bits 0x%llx", static_cast<unsigned long long>(missing))));
			candidate.module.Reset();
			return false;
		}
	}

	std::shared_ptr<PluginRuntime> runtime;
	try {
		const ScopeLayout& layout = env.layout;
		runtime                   = std::make_shared<PluginRuntime>();
		runtime->id               = candidate.id;
		if (open) {
			runtime->name    = std::string(candidate.open.manifest.name, ::strnlen(candidate.open.manifest.name, sizeof(candidate.open.manifest.name)));
			runtime->version = std::string(candidate.open.manifest.version, ::strnlen(candidate.open.manifest.version, sizeof(candidate.open.manifest.version)));
		} else if (candidate.info != nullptr) {
			if (candidate.info->name != nullptr) runtime->name = candidate.info->name;
			if (candidate.info->author != nullptr) runtime->author = candidate.info->author;
			if (candidate.info->version != nullptr) runtime->version = candidate.info->version;
			if (candidate.info->description != nullptr) runtime->description = candidate.info->description;
		}
		runtime->activeMod        = env.activeMod;
		runtime->buildVersion     = env.buildVersion;
		runtime->buildName        = env.buildName;
		runtime->modDirectory        = env.modDirectory;
		runtime->modSupportDirectory = env.modSupportDirectory;
		runtime->scopeRootDirectory = layout.root.wstring();
		runtime->pluginDirectory    = layout.pluginDirectory.wstring();
		runtime->pluginPath         = candidate.path;
		runtime->configPath         = (layout.configDirectory / (Widen(candidate.id) + L".toml")).wstring();
		runtime->logPath            = (layout.logDirectory / (Widen(candidate.id) + L".log")).wstring();
		runtime->scope              = candidate.scope;
		runtime->flags              = candidate.flags;
		runtime->kind               = candidate.kind;
		runtime->abi                = open ? 0 : candidate.info->abiVersion;
		runtime->unload             = candidate.unload;
		runtime->openUnload         = candidate.open.unload;
		{
			std::lock_guard lock(mutex_);
			runtime->loadSequence = nextSequence_++;
			if (open) {
				runtime->openHandle.value = nextOpenHandle_++;
			}
		}
		if (!open) {
			runtime->BindContext(&Api(), env.exeBase, env.runtimeFlags, env.launchPlatform, env.modDataVersionBuild);
		}
	} catch (...) {
		return fail("Could not prepare the plugin runtime", "OpenLoader could not finish loading the plugin");
	}

	{
		// A loaded plugin's log starts afresh as an empty UTF-8 file with a byte order mark.
		std::error_code error;
		std::filesystem::create_directories(std::filesystem::path(runtime->logPath).parent_path(), error);
		std::ofstream log(std::filesystem::path(runtime->logPath), std::ios::binary | std::ios::trunc);
		if (!(log << "\xEF\xBB\xBF")) {
			log_->Write(LogLevel::Warn, Format("Could not clear the log for plugin '%s'.", candidate.id.c_str()));
		}
	}

	EmbeddedConfig embedded;
	std::string    configError;
	if (!open && !ReadEmbeddedConfig(candidate.module.Get(), embedded, configError)) {
		return fail("Plugin configuration could not be read", configError);
	}
	if (embedded.present) {
		std::error_code             error;
		const std::filesystem::path configPath(runtime->configPath);
		if (!std::filesystem::exists(configPath, error)) {
			std::filesystem::create_directories(configPath.parent_path(), error);
			std::ofstream out(configPath, std::ios::binary | std::ios::trunc);
			out.write(embedded.text.data(), static_cast<std::streamsize>(embedded.text.size()));
			if (!out) {
				return fail("Plugin configuration could not be created",
				            "OpenLoader could not create the plugin's config from its embedded default");
			}
		}
	}

	const std::optional<OwnerKey> owner = owners_.Register(&runtime->context);
	if (!owner) {
		return fail("Could not prepare plugin services", "OpenLoader could not finish loading the plugin");
	}
	runtime->owner = *owner;
	{
		std::lock_guard lock(mutex_);
		runtimes_[&runtime->context] = runtime;
	}

	// A module something may still call stays mapped when the load is undone.
	const auto retainIfInUse = [&] {
		if (runtime->keepModuleLoaded.load()) {
			(void)candidate.module.Release();
		}
	};
	// Undoes a load that did not complete: the owner, what other lanes hold for it, the record.
	const auto rollback = [&] {
		owners_.Rollback(*owner);
		if (options_.observer != nullptr) {
			options_.observer->OnPluginRolledBack(*runtime);
		}
		retainIfInUse();
	};

	if (options_.companions != nullptr && !options_.companions->PrepareCompanion(*owner, *runtime)) {
		rollback();
		ForgetRuntime(&runtime->context);
		return fail("Plugin resources could not be loaded", "OpenLoader could not prepare the plugin's companion resources");
	}
	if (options_.observer != nullptr && !options_.observer->OnPluginPrepared(*runtime)) {
		rollback();
		ForgetRuntime(&runtime->context);
		return fail("Plugin could not be bound", Format("No compatibility layer accepted a plugin of ABI %u", runtime->abi));
	}

	std::string loadTitle;
	std::string loadDetail;
	if (!InvokeLoad(candidate, *runtime, loadTitle, loadDetail)) {
		rollback();
		ForgetRuntime(&runtime->context);
		return fail(std::move(loadTitle), std::move(loadDetail));
	}

	if (options_.beforePublish) {
		options_.beforePublish(*runtime);
	}
	const bool published = owners_.Publish(*owner);
	// The fault check comes after the publication, not before: a fault marks the runtime and then quiesces the owner
	// through the owner registry's lock, and publication settles the owner's state under that same lock. So either the
	// fault is already marked when this check runs (the plugin is rolled back here), or the owner was already published
	// when the fault quiesces it. A check made before the publish would leave a gap in which a fault is marked, finds
	// nothing to quiesce, and the plugin is published and kept anyway.
	std::string faultTitle;
	std::string faultDetail;
	const bool  faultedMeanwhile = published && FaultedDuringLoad(*runtime, faultTitle, faultDetail);
	bool        stored           = false;
	if (published && !faultedMeanwhile) {
		try {
			std::lock_guard lock(mutex_);
			loaded_.push_back(runtime);
			stored = true;
		} catch (...) {
			stored = false;
		}
	}
	if (!published || !stored) {
		// A failed Publish already drained the owner; a stored-record failure has not.
		if (published) {
			owners_.Drain(*owner);
		}
		if (options_.observer != nullptr) {
			options_.observer->OnPluginRolledBack(*runtime);
		}
		InvokeUnload(*runtime);
		if (options_.observer != nullptr) {
			options_.observer->OnPluginUnloaded(*runtime);
		}
		retainIfInUse();
		owners_.Finalize(*owner);
		ForgetRuntime(&runtime->context);
		if (faultedMeanwhile) {
			return fail(std::move(faultTitle), std::move(faultDetail));
		}
		return fail(published ? "Could not save the loaded plugin record" : "Could not finish registering plugin services",
		            "OpenLoader could not finish loading the plugin");
	}

	runtime->module = candidate.module.Release();
	if (options_.afterFaultCheck) {
		options_.afterFaultCheck(*runtime);
	}
	if (open) {
		try {
			const OpenManifestCopy& manifest = candidate.open.manifest;
			api::OlPluginRecord     record {};
			record.handle    = runtime->openHandle;
			record.id        = candidate.id;
			record.name      = manifest.name[0] != '\0' ? manifest.name : candidate.id;
			record.version   = manifest.version;
			record.state     = OL_PLUGIN_STATE_LOADED;
			record.kind      = OL_PLUGIN_KIND_OPEN;
			record.loadIndex = static_cast<uint32_t>(runtime->loadSequence);
			record.reason    = OL_OK;
			openApi_->AddPlugin(record);
		} catch (...) {
			log_->Write(LogLevel::Warn, Format("Plugin '%s' could not be added to the Open API plugin list.", candidate.id.c_str()));
		}
	}
	Report(report, MakeEvent(LoadEventKind::Loaded, candidate.path, candidate.scope, candidate.id,
	                         Format("Loaded %s plugin '%s'", ScopeName(candidate.scope), candidate.id.c_str()), {}));
	if (!PublishConsoleCommands(*runtime)) {
		log_->Write(LogLevel::Warn, "Some plugin console commands could not be registered.");
	}
	return true;
}

bool Core::HeldFromEarlierLoad(const PluginCandidate& candidate) const {
	std::lock_guard lock(mutex_);
	for (const auto& [context, runtime] : runtimes_) {
		if (runtime->leaseRetained.load()
		    && (runtime->id == candidate.id
		        || CompareStringOrdinal(runtime->pluginPath.c_str(), -1, candidate.path.c_str(), -1, TRUE) == CSTR_EQUAL)) {
			return true;
		}
	}
	return false;
}

// A plugin that faulted while its load export was running is not loaded, whatever the export returned.
bool Core::FaultedDuringLoad(const PluginRuntime& runtime, std::string& failTitle, std::string& failDetail) {
	if (!runtime.faulted.load()) {
		return false;
	}
	failTitle  = "Plugin crashed while loading";
	failDetail = Format("A callback of the plugin raised exception 0x%08lx while it was loading", runtime.faultCode.load());
	return true;
}

bool Core::InvokeLoad(PluginCandidate& candidate, PluginRuntime& runtime, std::string& failTitle, std::string& failDetail) {
	if (candidate.kind == PluginKind::Abi) {
		bool loaded = false;
		if (detail::GuardedLoad(candidate.load, &runtime.context, &loaded) == detail::CallStatus::Faulted) {
			failTitle  = "Plugin crashed while loading";
			failDetail = Format("D2RLoaderLoadPlugin raised exception 0x%08lx", detail::LastFaultCode());
			return false;
		}
		if (!loaded) {
			failTitle  = "Plugin could not be loaded";
			failDetail = "The plugin reported that it could not load";
			return false;
		}
		return !FaultedDuringLoad(runtime, failTitle, failDetail);
	}

	std::string pluginPath;
	std::string dataDirectory;
	try {
		const std::filesystem::path data = OpenDataDirectory(runtime);
		std::error_code             error;
		std::filesystem::create_directories(data, error);
		pluginPath    = Narrow(runtime.pluginPath);
		dataDirectory = Narrow(data.wstring());
	} catch (...) {
		failTitle  = "Could not prepare the plugin runtime";
		failDetail = "OpenLoader could not finish loading the plugin";
		return false;
	}
	ol_load_params params {};
	params.structSize = OL_LOAD_PARAMS_V1_SIZE;
	params.apiVersion = OL_API_VERSION;
	params.self       = runtime.openHandle;
	params.api        = &openApi_->Table();
	params.pluginPath = pluginPath.c_str();
	params.dataDir    = dataDirectory.c_str();
	params.phase      = openApi_->Phase();

	ol_result result = OL_ERR_INTERNAL;
	if (detail::GuardedOpenLoad(candidate.open.load, &params, &result) == detail::CallStatus::Faulted) {
		failTitle  = "Plugin crashed while loading";
		failDetail = Format("ol_plugin_load raised exception 0x%08lx", detail::LastFaultCode());
	} else if (OL_FAILED(result)) {
		failTitle  = "Plugin could not be loaded";
		failDetail = Format("ol_plugin_load returned %d", static_cast<int>(result));
		ol_detail last {};
		last.structSize = sizeof(last);
		if (OL_SUCCEEDED(openApi_->Details().GetLast(runtime.openHandle, &last)) && last.text[0] != '\0') {
			failDetail += Format(" (%s)", std::string(last.text, strnlen(last.text, sizeof(last.text))).c_str());
		}
	} else if (!FaultedDuringLoad(runtime, failTitle, failDetail)) {
		return true;
	}
	// A refused or crashed load: the core removes what the plugin registered and does not call unload.
	if (QuiesceOpenPlugin(runtime)) {
		RemoveOpenPlugin(runtime.openHandle);
	}
	return false;
}

void Core::InvokeUnload(PluginRuntime& runtime) {
	detail::CallStatus status = detail::CallStatus::Ok;
	if (runtime.kind == PluginKind::OpenApi) {
		// Nothing calls into the plugin once its unload export starts, and nothing it registered outlives the sweep.
		// A plugin still leased from is neither unloaded nor swept: its lessees keep calling it.
		if (QuiesceOpenPlugin(runtime)) {
			if (runtime.openUnload != nullptr) {
				status = detail::GuardedOpenUnload(runtime.openUnload, runtime.openHandle);
			}
			RemoveOpenPlugin(runtime.openHandle);
			openApi_->SetPluginState(runtime.openHandle, OL_PLUGIN_STATE_UNLOADED);
		}
		// Host code, outside every plugin call: a detached plugin that could not be finished earlier may be now.
		openApi_->SweepDetached();
	} else if (runtime.unload != nullptr) {
		status = detail::GuardedUnload(runtime.unload);
	}
	if (status != detail::CallStatus::Ok) {
		runtime.keepModuleLoaded.store(true);
		log_->Write(LogLevel::Error, Format("Plugin '%s' crashed during shutdown (exception 0x%08lx)", runtime.id.c_str(),
		                                    detail::LastFaultCode()));
	}
}

void Core::SyncOpenCapabilities() noexcept {
	openApi_->SetCapabilities(OL_CAP_CONSOLE | openServices_->Capabilities());
}

void Core::BindOpenUi(const ol_ui_backend* backend, void* userData, const UiThread& ui) {
	openServices_->BindUi(backend, userData, ui);
	SyncOpenCapabilities();
}

ol_result Core::BindOpenUiExt(const ol_ui_ext_backend* backend, void* userData, const UiThread& ui) noexcept {
	const ol_result result = openServices_->BindUiExt(backend, userData, ui);
	SyncOpenCapabilities();
	return result;
}

void Core::RunOpenOverlayFrame(uint64_t frameIndex, int32_t viewportWidth, int32_t viewportHeight) {
	if (openServices_ != nullptr) {
		openServices_->RunOverlayFrame(frameIndex, viewportWidth, viewportHeight);
	}
}

ol_result Core::BindRenderAudio(const ol_render_audio_backend* backend, void* userData) noexcept {
	const ol_result result = openServices_->BindRenderAudio(backend, userData);
	SyncOpenCapabilities();
	return result;
}

void Core::UnbindRenderAudio() noexcept {
	openServices_->UnbindRenderAudio();
	SyncOpenCapabilities();
}

ol_result Core::SetUserAspect(const ol_aspect_override* aspect) noexcept {
	return openServices_->SetUserAspect(aspect);
}

void Core::SetRenderAudioUiThread(std::thread::id thread) noexcept {
	openServices_->SetRenderAudioUiThread(thread);
}

void Core::SetUiThreadId(std::thread::id thread) noexcept {
	openServices_->UpdateUiThreadId(thread);
}

void Core::ClearUiThreadPost() noexcept {
	openServices_->ClearUiThreadPost();
}

ol_session_policy Core::ApplyEffectiveSessionPolicyLocked() noexcept {
	const ol_session_policy policy = ResolveSessionPolicy(
	    hasAttachPolicy_ ? &attachPolicy_ : nullptr, hasServerOverride_ ? &serverOverride_ : nullptr, localAllowDevTools_);
	if (openServices_ != nullptr) {
		openServices_->SetSessionPolicy(policy);
	}
	return policy;
}

void Core::OnJoinSessionDevToolsPolicy(const olnet::JoinSession* session, bool joined, bool allowDevTools) noexcept {
	ol_session_policy     policy {};
	SessionPolicyObserver observer = nullptr;
	void*                 userData = nullptr;
	{
		std::lock_guard lock(policyMutex_);
		if (boundJoinSession_ != session) {
			return;
		}
		serverOverride_    = ServerPolicyOverride {.joined = joined, .serverAllowsDevTools = allowDevTools};
		hasServerOverride_ = joined;
		policy             = ApplyEffectiveSessionPolicyLocked();
		observer           = sessionPolicyObserver_;
		userData           = sessionPolicyObserverUserData_;
	}
	if (observer != nullptr) {
		observer(policy, userData);
	}
}

ol_session_policy Core::SessionPolicy() const noexcept {
	return openServices_ != nullptr ? openServices_->SessionPolicy() : DefaultSessionPolicy();
}

void Core::ConfigureSessionPolicy(const ol_session_policy* attachPolicy, bool localAllowDevTools) noexcept {
	ol_session_policy     policy {};
	SessionPolicyObserver observer = nullptr;
	void*                 userData = nullptr;
	{
		std::lock_guard lock(policyMutex_);
		hasAttachPolicy_ = attachPolicy != nullptr;
		if (attachPolicy != nullptr) {
			attachPolicy_ = *attachPolicy;
		} else {
			attachPolicy_ = DefaultSessionPolicy();
		}
		localAllowDevTools_ = localAllowDevTools;
		policy              = ApplyEffectiveSessionPolicyLocked();
		observer            = sessionPolicyObserver_;
		userData            = sessionPolicyObserverUserData_;
	}
	if (observer != nullptr) {
		observer(policy, userData);
	}
}

void Core::SetServerPolicyOverride(const ServerPolicyOverride& override) noexcept {
	ol_session_policy     policy {};
	SessionPolicyObserver observer = nullptr;
	void*                 userData = nullptr;
	{
		std::lock_guard lock(policyMutex_);
		serverOverride_    = override;
		hasServerOverride_ = override.joined;
		policy             = ApplyEffectiveSessionPolicyLocked();
		observer           = sessionPolicyObserver_;
		userData           = sessionPolicyObserverUserData_;
	}
	if (observer != nullptr) {
		observer(policy, userData);
	}
}

void Core::SetSessionPolicyObserver(SessionPolicyObserver observer, void* userData) noexcept {
	ol_session_policy policy {};
	{
		std::lock_guard lock(policyMutex_);
		sessionPolicyObserver_         = observer;
		sessionPolicyObserverUserData_ = observer != nullptr ? userData : nullptr;
		if (observer != nullptr) {
			policy = ApplyEffectiveSessionPolicyLocked();
		}
	}
	if (observer != nullptr) {
		observer(policy, userData);
	}
}

void Core::BindJoinSession(olnet::JoinSession& session) noexcept {
	olnet::JoinSession* previous = nullptr;
	{
		std::lock_guard lock(policyMutex_);
		if (boundJoinSession_ != nullptr && boundJoinSession_ != &session) {
			previous = boundJoinSession_;
		}
		boundJoinSession_ = &session;
	}
	if (previous != nullptr) {
		previous->setDevToolsPolicyCallback({});
	}
	try {
		session.setDevToolsPolicyCallback([this, sessionPtr = &session](bool joined, bool allowDevTools) noexcept {
			OnJoinSessionDevToolsPolicy(sessionPtr, joined, allowDevTools);
		});
	} catch (...) {
		std::lock_guard lock(policyMutex_);
		if (boundJoinSession_ == &session) {
			boundJoinSession_ = nullptr;
		}
	}
}

void Core::UnbindJoinSession(olnet::JoinSession& session) noexcept {
	bool wasBound = false;
	{
		std::lock_guard lock(policyMutex_);
		if (boundJoinSession_ == &session) {
			boundJoinSession_ = nullptr;
			wasBound          = true;
		}
	}
	if (!wasBound) {
		return;
	}
	session.setDevToolsPolicyCallback({});
	SetServerPolicyOverride(ServerPolicyOverride {.joined = false, .serverAllowsDevTools = false});
}

void Core::SetDevSessionCallbacks(const DevSessionCallbacks& callbacks) noexcept {
	if (openServices_ == nullptr) {
		return;
	}
	openloader::core::DevSessionCallbacks mapped;
	mapped.userData              = callbacks.userData;
	mapped.isInGame              = callbacks.isInGame;
	mapped.isDebugModeEnabled    = callbacks.isDebugModeEnabled;
	mapped.executeConsoleCommand = callbacks.executeConsoleCommand;
	mapped.isUiThread            = callbacks.isUiThread;
	openServices_->SetDevSessionCallbacks(mapped);
}

bool Core::QuiesceOpenPlugin(PluginRuntime& runtime) {
	openServices_->QuiescePlugin(runtime.openHandle);
	if (openApi_->QuiescePlugin(runtime.openHandle)) {
		return true;
	}
	runtime.keepModuleLoaded.store(true);
	runtime.leaseRetained.store(true);
	log_->Write(LogLevel::Error, "OL-LEASE-BUSY plugin=" + runtime.id + " module stays loaded");
	return false;
}

void Core::RemoveOpenPlugin(ol_plugin self) {
	openServices_->RemovePlugin(self);
	// QuiesceOpenPlugin already waited for the leases.
	openApi_->RemovePlugin(self, 0);
}

std::shared_ptr<PluginRuntime> Core::ResolveOpenRuntime(ol_plugin self) const {
	if (OL_HANDLE_IS_NULL(self)) {
		return nullptr;
	}
	std::lock_guard lock(mutex_);
	for (const auto& [context, runtime] : runtimes_) {
		if (runtime->kind == PluginKind::OpenApi && runtime->openHandle.value == self.value) {
			return runtime;
		}
	}
	return nullptr;
}

ol_result Core::OpenPath(ol_plugin self, uint32_t kind, char* buffer, size_t capacity, size_t* outLength) const {
	const auto runtime = ResolveOpenRuntime(self);
	if (!runtime) {
		return OL_ERR_STALE_HANDLE;
	}
	switch (kind) {
	case OL_PATH_PLUGIN_DIR:
		return CopyOut(Narrow(runtime->pluginDirectory), buffer, capacity, outLength);
	case OL_PATH_PLUGIN_FILE:
		return CopyOut(Narrow(runtime->pluginPath), buffer, capacity, outLength);
	case OL_PATH_DATA_DIR:
		return CopyOut(Narrow(OpenDataDirectory(*runtime).wstring()), buffer, capacity, outLength);
	case OL_PATH_MOD_DIR:
		return runtime->modDirectory.empty() ? OL_ERR_UNAVAILABLE : CopyOut(Narrow(runtime->modDirectory), buffer, capacity, outLength);
	case OL_PATH_GAME_DIR:
		return OL_ERR_UNAVAILABLE;
	case OL_PATH_CONFIG_FILE:
		return options_.hostConfigPath.empty() ? OL_ERR_NOT_FOUND
		                                       : CopyOut(Narrow(options_.hostConfigPath.wstring()), buffer, capacity, outLength);
	default:
		return OL_ERR_INVALID_ARG;
	}
}

ol_result Core::ResolveOpenConfig(ol_plugin self, uint32_t scope, const char* key, ConfigDocument& outDoc) const {
	if (key == nullptr || key[0] == '\0') {
		return OL_ERR_INVALID_ARG;
	}
	const auto runtime = ResolveOpenRuntime(self);
	if (!runtime) {
		return OL_ERR_STALE_HANDLE;
	}
	if (scope == OL_CONFIG_LOADER) {
		if (options_.hostConfigPath.empty()) {
			return OL_ERR_NOT_FOUND;
		}
		const ConfigDocument host = ConfigDocument::ReadFile(options_.hostConfigPath);
		if (!host.ok()) {
			return OL_ERR_INTERNAL;
		}
		if (host.fileMissing()) {
			return OL_ERR_NOT_FOUND;
		}
		outDoc = host;
		return OL_OK;
	}
	if (scope != OL_CONFIG_PLUGIN) {
		return OL_ERR_INVALID_ARG;
	}
	std::lock_guard lock(runtime->configMutex);
	return LookupPluginConfig(*runtime, key, outDoc);
}

ol_result Core::LookupPluginConfig(const PluginRuntime& runtime, const char* key, ConfigDocument& outDoc) const {
	if (!runtime.configPath.empty()) {
		const ConfigDocument pluginDoc = ConfigDocument::ReadFile(std::filesystem::path(runtime.configPath));
		if (!pluginDoc.ok()) {
			return OL_ERR_INTERNAL;
		}
		if (!pluginDoc.fileMissing() && pluginDoc.Has(key)) {
			outDoc = pluginDoc;
			return OL_OK;
		}
	}
	if (!options_.hostConfigPath.empty()) {
		const ConfigDocument host = ConfigDocument::ReadFile(options_.hostConfigPath);
		if (!host.ok()) {
			return OL_ERR_INTERNAL;
		}
		if (!host.fileMissing()) {
			const ConfigDocument direct = host.Subtable(runtime.id);
			if (!direct.fileMissing() && direct.Has(key)) {
				outDoc = direct;
				return OL_OK;
			}
			const ConfigDocument underPlugins = host.Subtable("plugins").Subtable(runtime.id);
			if (!underPlugins.fileMissing() && underPlugins.Has(key)) {
				outDoc = underPlugins;
				return OL_OK;
			}
		}
	}
	return OL_ERR_NOT_FOUND;
}

ol_result Core::OpenConfigGetBool(ol_plugin self, uint32_t scope, const char* key, int32_t* outValue) const {
	if (outValue == nullptr) {
		return OL_ERR_INVALID_ARG;
	}
	ConfigDocument doc;
	const ol_result rc = ResolveOpenConfig(self, scope, key, doc);
	if (OL_FAILED(rc)) {
		return rc;
	}
	const auto val = doc.GetBool(key);
	if (val.ok()) {
		*outValue = val.value ? 1 : 0;
		return OL_OK;
	}
	return val.status == ConfigStatus::Missing ? OL_ERR_NOT_FOUND : OL_ERR_TYPE_MISMATCH;
}

ol_result Core::OpenConfigGetInt(ol_plugin self, uint32_t scope, const char* key, int64_t* outValue) const {
	if (outValue == nullptr) {
		return OL_ERR_INVALID_ARG;
	}
	ConfigDocument doc;
	const ol_result rc = ResolveOpenConfig(self, scope, key, doc);
	if (OL_FAILED(rc)) {
		return rc;
	}
	const auto val = doc.GetInt(key);
	if (val.ok()) {
		*outValue = val.value;
		return OL_OK;
	}
	return val.status == ConfigStatus::Missing ? OL_ERR_NOT_FOUND : OL_ERR_TYPE_MISMATCH;
}

ol_result Core::OpenConfigGetFloat(ol_plugin self, uint32_t scope, const char* key, double* outValue) const {
	if (outValue == nullptr) {
		return OL_ERR_INVALID_ARG;
	}
	ConfigDocument doc;
	const ol_result rc = ResolveOpenConfig(self, scope, key, doc);
	if (OL_FAILED(rc)) {
		return rc;
	}
	const auto val = doc.GetDouble(key);
	if (val.ok()) {
		*outValue = val.value;
		return OL_OK;
	}
	return val.status == ConfigStatus::Missing ? OL_ERR_NOT_FOUND : OL_ERR_TYPE_MISMATCH;
}

ol_result Core::OpenConfigGetString(ol_plugin self, uint32_t scope, const char* key, char* buffer, size_t capacity,
                                    size_t* outLength) const {
	if (outLength == nullptr) {
		return OL_ERR_INVALID_ARG;
	}
	ConfigDocument doc;
	const ol_result rc = ResolveOpenConfig(self, scope, key, doc);
	if (OL_FAILED(rc)) {
		return rc;
	}
	const auto val = doc.GetString(key);
	if (val.ok()) {
		return CopyOut(val.value, buffer, capacity, outLength);
	}
	return val.status == ConfigStatus::Missing ? OL_ERR_NOT_FOUND : OL_ERR_TYPE_MISMATCH;
}

ol_result Core::OpenConfigSetBool(ol_plugin self, const char* key, int32_t value) {
	ui_ext::ConfigValue typed;
	typed.type = ui_ext::ConfigType::Bool;
	typed.b    = value != 0;
	return WriteOpenConfig(self, key, typed, false);
}

ol_result Core::OpenConfigSetInt(ol_plugin self, const char* key, int64_t value) {
	ui_ext::ConfigValue typed;
	typed.type = ui_ext::ConfigType::Int;
	typed.i    = value;
	return WriteOpenConfig(self, key, typed, false);
}

ol_result Core::OpenConfigSetFloat(ol_plugin self, const char* key, double value) {
	ui_ext::ConfigValue typed;
	typed.type = ui_ext::ConfigType::Float;
	typed.f    = value;
	return WriteOpenConfig(self, key, typed, false);
}

ol_result Core::OpenConfigSetString(ol_plugin self, const char* key, const char* value) {
	if (value == nullptr) {
		return OL_ERR_INVALID_ARG;
	}
	ui_ext::ConfigValue typed;
	typed.type = ui_ext::ConfigType::String;
	typed.s    = value;
	return WriteOpenConfig(self, key, typed, false);
}

ol_result Core::WriteOpenConfig(ol_plugin self, const char* key, const ui_ext::ConfigValue& value, bool floatReplacesInt) {
	if (key == nullptr) {
		return OL_ERR_INVALID_ARG;
	}
	const std::pair<std::string, ui_ext::ConfigValue> entry {key, value};
	return WriteOpenConfigEntries(self, {&entry, 1}, floatReplacesInt);
}

ol_result Core::WriteOpenConfigEntries(ol_plugin self, std::span<const std::pair<std::string, ui_ext::ConfigValue>> entries,
                                       bool floatReplacesInt) {
	std::vector<TomlPatchEntry> edits;
	edits.reserve(entries.size());
	for (const auto& [key, value] : entries) {
		const std::string_view path(key);
		if (path.empty() || path.front() == '.' || path.back() == '.' || path.find("..") != std::string_view::npos) {
			return OL_ERR_INVALID_ARG;
		}
		if (value.type == ui_ext::ConfigType::Float && !std::isfinite(value.f)) {
			return OL_ERR_INVALID_ARG;
		}
		// The dotted path reads resolve: everything before the last dot names the table.
		const size_t dot = path.rfind('.');
		edits.push_back({std::string(path.substr(0, dot == std::string_view::npos ? 0 : dot)),
		                 std::string(path.substr(dot == std::string_view::npos ? 0 : dot + 1)), ToPatchValue(value)});
	}
	const auto runtime = ResolveOpenRuntime(self);
	if (!runtime) {
		return OL_ERR_STALE_HANDLE;
	}
	if (runtime->configPath.empty()) {
		return OL_ERR_UNAVAILABLE;
	}

	std::lock_guard lock(runtime->configMutex);
	for (const auto& [key, value] : entries) {
		ConfigDocument      current;
		const ol_result     found = LookupPluginConfig(*runtime, key.c_str(), current);
		ui_ext::ConfigValue now;
		if (found == OL_OK) {
			const bool sameType = ReadConfigValue(current, key, now) == OL_OK
			                      && (now.type == value.type
			                          || (floatReplacesInt && now.type == ui_ext::ConfigType::Int
			                              && value.type == ui_ext::ConfigType::Float));
			if (!sameType) {
				return OL_ERR_TYPE_MISMATCH;
			}
		} else if (found != OL_ERR_NOT_FOUND) {
			return found;
		}
	}
	std::string error;
	if (!WritePatchedTomlAtomic(std::filesystem::path(runtime->configPath), edits, error)) {
		log_->Write(LogLevel::Error, "OL-CONFIG-WRITE plugin=" + runtime->id + " " + error);
		return OL_ERR_INTERNAL;
	}
	return OL_OK;
}

std::string Core::ResolveOpenPluginDisplayName(uint64_t owner) const {
	const auto runtime = ResolveOpenRuntime(ol_plugin {owner});
	if (!runtime) {
		return {};
	}
	return !runtime->name.empty() ? runtime->name : runtime->id;
}

LoadReport Core::LoadPluginDirectory(const DirectoryLoadRequest& request) {
	gameImageBase_.store(request.imageBase);
	LoadReport report;

	ActivationEnv env;
	env.layout.root            = request.rootDirectory;
	env.layout.loaderDirectory = request.rootDirectory;
	env.layout.pluginDirectory = request.pluginDirectory;
	env.layout.configDirectory = request.configDirectory;
	env.layout.logDirectory    = request.logDirectory;
	env.buildName              = request.buildName;
	env.buildVersion           = request.buildVersion;
	env.exeBase                = request.imageBase;
	env.runtimeFlags           = request.runtimeFlags;
	env.launchPlatform         = request.launchPlatform;
	env.modDataVersionBuild    = request.modDataVersionBuild;

	const EnumerationResult files = EnumeratePluginDlls(request.pluginDirectory);
	if (!files.ok) {
		Report(report, MakeEvent(LoadEventKind::ScopeError, request.pluginDirectory.wstring(), D2RL::LoadScope::Global, {},
		                         Format("Could not check plugins: Windows error %lu", files.windowsError), {}));
		return report;
	}
	std::vector<PluginCandidate> candidates;
	const LoadedScopeLookup      lookup = [this](std::string_view id) { return FindLoadedScope(id); };
	for (size_t i = 0; i < files.files.size(); ++i) {
		const std::wstring path  = files.files[i].wstring();
		ProbeResult        probe = ProbePluginCandidate(path, D2RL::LoadScope::Global, i, lookup);
		if (probe.outcome == ProbeOutcome::Accepted) {
			if (HeldFromEarlierLoad(*probe.candidate)) {
				Report(report, MakeEvent(LoadEventKind::Rejected, probe.candidate->path, probe.candidate->scope,
				                         probe.candidate->id, "Plugin is still held from an earlier load",
				                         Format("Plugin '%s' still has an active service lease from an earlier load",
				                                probe.candidate->id.c_str())));
				probe.candidate->module.Reset();
				continue;
			}
			candidates.push_back(std::move(*probe.candidate));
			continue;
		}
		const LoadEventKind kind = probe.outcome == ProbeOutcome::Failed    ? LoadEventKind::Failed
		                           : probe.outcome == ProbeOutcome::Skipped ? LoadEventKind::Skipped
		                                                                    : LoadEventKind::Rejected;
		Report(report, MakeEvent(kind, path, D2RL::LoadScope::Global, {}, probe.title, probe.detail));
	}

	const std::vector<OrderInput> inputs = BuildOrderInputs(candidates, request.dependencies);
	const OrderResult             order  = OrderPlugins(inputs, request.loadOrder);
	for (const auto& [index, reason] : order.dropped) {
		(void)reason;
		PluginCandidate& candidate = candidates[index];
		Report(report, MakeEvent(LoadEventKind::Discarded, candidate.path, candidate.scope, candidate.id,
		                         "Another plugin with this id was discovered",
		                         Format("Plugin id '%s' is already in use", candidate.id.c_str())));
		candidate.module.Reset();
	}
	for (const OrderIssue& issue : order.issues) {
		if (issue.kind == OrderIssueKind::UnmatchedOrderEntry) {
			Report(report, MakeEvent(LoadEventKind::OrderEntryUnmatched, {}, std::nullopt, issue.id, "Plugin load order",
			                         Format("Plugin load order entry '%s' does not match an installed plugin", issue.id.c_str())));
		} else if (issue.kind != OrderIssueKind::DuplicateId) {
			Report(report, MakeEvent(LoadEventKind::DependencyIssue, {}, std::nullopt, issue.id, issue.text, {}));
		}
	}
	for (const size_t index : order.excluded) {
		candidates[index].module.Reset();
	}
	std::set<std::string> loadedIds;
	for (const size_t index : order.ordered) {
		PluginCandidate& candidate = candidates[index];
		// A dependency that failed to load keeps its dependents out as well.
		const auto missing = std::find_if(inputs[index].dependsOn.begin(), inputs[index].dependsOn.end(),
		                                  [&](const std::string& id) { return !loadedIds.contains(id); });
		if (missing != inputs[index].dependsOn.end()) {
			Report(report, MakeEvent(LoadEventKind::DependencyIssue, candidate.path, candidate.scope, candidate.id,
			                         "OL-ORDER-BLOCKED " + candidate.id + " requires " + *missing, {}));
			candidate.module.Reset();
			continue;
		}
		if (ActivateCandidate(candidate, env, report)) {
			loadedIds.insert(candidate.id);
		}
	}
	FinishLoadRound(report, order.excluded.size());
	return report;
}

std::optional<ConfigDocument> Core::PluginConfig(const D2RL::PluginContext* context) {
	const auto runtime = ResolveRuntime(context);
	if (!runtime || runtime->configPath.empty()) {
		return std::nullopt;
	}
	std::lock_guard lock(runtime->configMutex);
	return ConfigDocument::ReadFile(std::filesystem::path(runtime->configPath));
}

D2RL::ServiceQueryResult Core::QueryService(const D2RL::PluginContext* context, D2RL::ServiceId id, uint32_t version,
                                            const void** service) noexcept {
	if (options_.router != nullptr) {
		return options_.router->Query(context, static_cast<uint32_t>(id), version, service);
	}
	return services_.Query(context, id, version, service);
}

void Core::ForgetRuntime(const D2RL::PluginContext* context) {
	std::vector<uint64_t> tokens;
	{
		std::lock_guard lock(mutex_);
		const auto      it = runtimes_.find(context);
		if (it == runtimes_.end() || it->second->leaseRetained.load()) {
			return;
		}
		const PluginRuntime* runtime = it->second.get();
		for (auto token = commandTokens_.begin(); token != commandTokens_.end();) {
			const auto owner = token->second.first.lock();
			if (!owner || owner.get() == runtime) {
				tokens.push_back(token->first);
				token = commandTokens_.erase(token);
			} else {
				++token;
			}
		}
		runtimes_.erase(it);
	}
	if (options_.console != nullptr) {
		for (const uint64_t token : tokens) {
			options_.console->UnregisterCommand(token);
		}
	}
}

void Core::SweepRetainedPlugins() {
	std::vector<std::shared_ptr<PluginRuntime>> retained;
	{
		std::lock_guard lock(mutex_);
		for (const auto& [context, runtime] : runtimes_) {
			if (runtime->leaseRetained.load()) {
				retained.push_back(runtime);
			}
		}
	}
	for (const auto& runtime : retained) {
		RemoveOpenPlugin(runtime->openHandle);
		runtime->leaseRetained.store(false);
		ForgetRuntime(&runtime->context);
	}
}

void Core::TeardownOwner(PluginRuntime& runtime) {
	// BeginPluginServiceTeardown
	owners_.Drain(runtime.owner);
	// Queued tasks, hooks and workers of the owner go before its unload export.
	if (options_.observer != nullptr) {
		options_.observer->OnPluginUnloading(runtime);
	}
	// InvokePluginUnload
	InvokeUnload(runtime);
	if (options_.observer != nullptr) {
		options_.observer->OnPluginUnloaded(runtime);
	}
	// FinishPluginServiceTeardown
	owners_.Finalize(runtime.owner);
	ForgetRuntime(&runtime.context);
}

void Core::UnloadLoadedPlugins(bool freeLibrary) {
	std::vector<std::shared_ptr<PluginRuntime>> records;
	{
		std::lock_guard lock(mutex_);
		records.swap(loaded_);
	}
	std::reverse(records.begin(), records.end());
	std::vector<OwnerKey> keys;
	keys.reserve(records.size());
	for (const auto& record : records) {
		keys.push_back(record->owner);
	}
	std::vector<std::pair<OwnerKey, OwnerKey>> serviceEdges;
	if (options_.dependencies != nullptr) {
		serviceEdges = options_.dependencies->ServiceHandleEdges();
	}
	const auto ownerOf = [&](ol_plugin plugin) -> std::optional<OwnerKey> {
		for (const auto& record : records) {
			if (record->kind == PluginKind::OpenApi && record->openHandle.value == plugin.value) {
				return record->owner;
			}
		}
		return std::nullopt;
	};
	while (!keys.empty()) {
		// A lease holder goes before its provider. Leases move as plugins unload, so each step reads them again.
		std::vector<std::pair<OwnerKey, OwnerKey>> edges = serviceEdges;
		for (const auto& [holder, provider] : openApi_->Leases().Held()) {
			const auto consumer = ownerOf(holder);
			const auto owner    = ownerOf(provider);
			if (consumer && owner) {
				edges.emplace_back(*consumer, *owner);
			}
		}
		const OwnerKey key = OrderOwnersForUnload(keys, edges).front();
		std::erase(keys, key);
		const auto record = std::find_if(records.begin(), records.end(), [&](const auto& runtime) { return runtime->owner == key; });
		if (record == records.end()) {
			continue;
		}
		PluginRuntime& runtime = **record;
		TeardownOwner(runtime);
		if (freeLibrary && runtime.module != nullptr && !runtime.keepModuleLoaded.load()) {
			if (detail::GuardedFreeLibrary(runtime.module) != detail::CallStatus::Ok) {
				log_->Write(LogLevel::Error, Format("Plugin '%s' crashed during FreeLibrary (exception 0x%08lx)",
				                                    runtime.id.c_str(), detail::LastFaultCode()));
			}
			runtime.module = nullptr;
		}
	}
}

namespace {

// Ends the process through the dump helper, handing it the exception of the guard that caught this fault, when that
// guard kept one. The capture is the caller's own and stays alive while the helper reads it.
void EndProcessWithFaultDump(const CrashDumpOptions& base, const api::FaultCapture* fault) noexcept {
	CrashDumpOptions options = base;
	if (fault != nullptr && fault->valid) {
		options.exceptionPointers = fault->Pointers();
		options.threadId          = fault->threadId;
	}
	EndProcessWithLocalCrashDump(options);
}

}

bool Core::RunFatalPathInGameplay(const char* id, std::string_view what, const api::FaultCapture* fault) noexcept {
	try {
		if (!options_.isInGameplay || !options_.isInGameplay()) {
			return false;
		}
	} catch (...) {
		return false;
	}
	try {
		log_->Write(LogLevel::Error, Format("Plugin '%s' faulted in %.*s", id, static_cast<int>(what.size()), what.data()));
		log_->Write(LogLevel::Error, options_.enableCrashDumps
		                                 ? "A plugin faulted during gameplay; writing a local crash dump and ending the process."
		                                 : "A plugin faulted during gameplay; crash dumps are disabled, ending the process.");
	} catch (...) {
	}
	const auto endWithoutDump = [&]() noexcept {
		if (options_.crashDump.endProcess != nullptr) {
			options_.crashDump.endProcess();
		} else {
			TerminateProcess(GetCurrentProcess(), kCrashExitCode);
		}
	};
	try {
		if (options_.fatalFault) {
			options_.fatalFault();
		} else if (!options_.enableCrashDumps) {
			endWithoutDump();
		} else {
			EndProcessWithFaultDump(options_.crashDump, fault);
		}
	} catch (...) {
		if (!options_.enableCrashDumps) {
			endWithoutDump();
		} else {
			EndProcessWithFaultDump(options_.crashDump, fault);
		}
	}
	return true;
}

void Core::HandleRuntimeFault(const D2RL::PluginContext* context, std::string_view what, const api::FaultCapture* fault) noexcept {
	try {
		const auto  runtime = ResolveRuntime(context);
		const char* id      = runtime ? runtime->id.c_str() : "<unknown>";
		if (RunFatalPathInGameplay(id, what, fault)) {
			return;
		}
		DisableFaultedPlugin(context, runtime, what);
	} catch (...) {
	}
}

// Outside gameplay: logs the fault and stops the plugin.
void Core::DisableFaultedPlugin(const D2RL::PluginContext* context, const std::shared_ptr<PluginRuntime>& runtime,
                                std::string_view what) noexcept {
	try {
		if (runtime) {
			runtime->faulted = true;
		}
		const char* id = runtime ? runtime->id.c_str() : "<unknown>";
		log_->Write(LogLevel::Error, Format("Plugin '%s' faulted in %.*s", id, static_cast<int>(what.size()), what.data()));
		const FaultPolicy policy = runtime && options_.faultPolicy ? options_.faultPolicy(runtime->id) : FaultPolicy::Disable;
		log_->Write(LogLevel::Error, Format("OL-PLUGIN-FAULT %s policy=%s where=%.*s", id, FaultPolicyName(policy),
		                                    static_cast<int>(what.size()), what.data()));
		// Quiesces whatever owner the context has (QuiescePublishedPluginOwner), loaded plugin or not.
		if (const auto owner = owners_.Find(context)) {
			owners_.QuiescePublished(owner->key);
		}
		if (runtime && options_.observer != nullptr) {
			options_.observer->OnPluginDisabled(*runtime);
		}
	} catch (...) {
	}
}

// A subscriber callback of an Open API plugin faulted, on the firing thread, after its subscription was dropped.
// During gameplay the fatal path runs; otherwise the whole plugin is stopped and marked faulted, not only that
// subscription: its other subscriptions, commands and services go, and its hooks are quiesced like any other fault.
void Core::HandleOpenEventFault(ol_plugin owner, uint32_t eventId, const api::FaultCapture& fault) noexcept {
	const unsigned long code = fault.code;
	try {
		// First of all: from here on the plugin can register nothing, and a load still running cannot complete.
		openApi_->ClosePlugin(owner);
		const auto        runtime = ResolveOpenRuntime(owner);
		if (runtime) {
			runtime->faultCode = code;
			runtime->faulted   = true;
		}
		const std::string id      = runtime ? runtime->id : Format("#%llu", static_cast<unsigned long long>(owner.value));
		log_->Write(LogLevel::Error, Format("Plugin '%s' crashed in a callback for event %u (exception 0x%08lx); the subscription was removed.",
		                                    id.c_str(), eventId, code));
		if (RunFatalPathInGameplay(id.c_str(), "an event callback", &fault)) {
			return;
		}
		if (!runtime) {
			return;
		}
		DisableFaultedPlugin(&runtime->context, runtime, "an event callback");
		// This thread is inside event callbacks, maybe of other plugins that fault right now on other threads, each
		// waiting for the other: nothing here may wait for a callback. The drain happens when this thread is out of them.
		openApi_->DetachPlugin(runtime->openHandle);
		openApi_->SetPluginState(runtime->openHandle, OL_PLUGIN_STATE_FAULTED);
	} catch (...) {
	}
}

void Core::HandleOpenOverlayFault(ol_plugin owner, const api::FaultCapture& fault) noexcept {
	const unsigned long code = fault.code;
	try {
		openApi_->ClosePlugin(owner);
		const auto runtime = ResolveOpenRuntime(owner);
		if (runtime) {
			runtime->faultCode = code;
			runtime->faulted   = true;
		}
		const std::string id = runtime ? runtime->id : Format("#%llu", static_cast<unsigned long long>(owner.value));
		log_->Write(LogLevel::Error, Format("Plugin '%s' crashed in an overlay callback (exception 0x%08lx); its overlays were removed.",
		                                    id.c_str(), code));
		if (RunFatalPathInGameplay(id.c_str(), "an overlay callback", &fault)) {
			return;
		}
		if (!runtime) {
			return;
		}
		DisableFaultedPlugin(&runtime->context, runtime, "an overlay callback");
		openApi_->DetachPlugin(runtime->openHandle);
		openApi_->SetPluginState(runtime->openHandle, OL_PLUGIN_STATE_FAULTED);
	} catch (...) {
	}
}

std::shared_ptr<PluginRuntime> Core::ResolveRuntime(const D2RL::PluginContext* context) const {
	std::lock_guard lock(mutex_);
	const auto      it = runtimes_.find(context);
	return it != runtimes_.end() ? it->second : nullptr;
}

const D2RL::PluginContext* Core::FindOwnerContext(uint64_t ownerGeneration) const {
	if (ownerGeneration == 0) {
		return nullptr;
	}
	std::lock_guard lock(mutex_);
	for (const auto& [context, runtime] : runtimes_) {
		if (runtime && runtime->owner.generation == ownerGeneration) {
			return context;
		}
	}
	return nullptr;
}

std::vector<LoadedPlugin> Core::LoadedPlugins() const {
	std::lock_guard           lock(mutex_);
	std::vector<LoadedPlugin> plugins;
	for (const auto& runtime : loaded_) {
		LoadedPlugin entry;
		entry.id          = runtime->id;
		entry.scope       = runtime->scope;
		entry.path        = runtime->pluginPath;
		entry.context     = &runtime->context;
		entry.owner       = runtime->owner;
		entry.name        = runtime->name;
		entry.author      = runtime->author;
		entry.version     = runtime->version;
		entry.description = runtime->description;
		entry.flags       = runtime->flags;
		entry.abi         = runtime->abi;
		entry.kind        = runtime->kind;
		entry.faulted     = runtime->faulted.load(std::memory_order_acquire);
		entry.activeMod   = runtime->activeMod;
		plugins.push_back(std::move(entry));
	}
	return plugins;
}

std::optional<D2RL::LoadScope> Core::FindLoadedScope(std::string_view id) const {
	std::lock_guard lock(mutex_);
	for (const auto& runtime : loaded_) {
		if (runtime->id == id) {
			return runtime->scope;
		}
	}
	return std::nullopt;
}

bool Core::RegisterConsoleCommand(PluginRuntime& runtime, const D2RL::ConsoleCommandRegistration* registration) {
	ConsoleCommandRecord record;
	if (!CopyConsoleRegistration(registration, record)) {
		return false;
	}
	record.plugin = &runtime.context;
	std::shared_ptr<PluginRuntime> shared = ResolveRuntime(&runtime.context);
	if (!shared) {
		return false;
	}
	std::lock_guard commandLock(runtime.commandMutex);
	{
		std::lock_guard lock(mutex_);
		record.token = nextToken_++;
		commandTokens_.emplace(record.token, std::make_pair(std::weak_ptr<PluginRuntime>(shared), runtime.commands.size()));
	}
	if (runtime.deferConsole) {
		runtime.commands.push_back(std::move(record));
		return true;
	}
	record.published = options_.console != nullptr && options_.console->RegisterCommand(record);
	const bool published = record.published;
	runtime.commands.push_back(std::move(record));
	return published;
}

bool Core::PublishConsoleCommands(PluginRuntime& runtime) {
	std::lock_guard commandLock(runtime.commandMutex);
	runtime.deferConsole = false;
	// A plugin that faulted after its load was accepted is already disabled; nothing of it gets published now.
	if (runtime.faulted.load()) {
		return true;
	}
	bool all = true;
	for (auto& record : runtime.commands) {
		if (record.published) {
			continue;
		}
		record.published = options_.console != nullptr && options_.console->RegisterCommand(record);
		all              = all && record.published;
	}
	return all;
}

D2RL::ConsoleCommandResult Core::DispatchConsoleCommand(uint64_t token, D2R::Game::Client* client, std::string_view input) {
	const std::string input_copy(input);
	const auto [nameView, argsView] = SplitCommand(input_copy);
	const std::string name(nameView);
	const std::string args(argsView);
	return DispatchConsoleCommand(token, client, ConsoleInvocation {input_copy, name, args});
}

D2RL::ConsoleCommandResult Core::DispatchConsoleCommand(uint64_t token, D2R::Game::Client* client, const ConsoleInvocation& invocation) {
	std::shared_ptr<PluginRuntime> runtime;
	size_t                         index = 0;
	{
		std::lock_guard lock(mutex_);
		const auto      it = commandTokens_.find(token);
		if (it == commandTokens_.end()) {
			return D2RL::ConsoleCommandResult::Failed;
		}
		runtime = it->second.first.lock();
		index   = it->second.second;
	}
	if (!runtime) {
		return D2RL::ConsoleCommandResult::Failed;
	}
	OwnerUse use = owners_.AcquirePublished(&runtime->context);
	if (!use) {
		return D2RL::ConsoleCommandResult::Failed;
	}
	ConsoleCommandRecord record;
	{
		std::lock_guard commandLock(runtime->commandMutex);
		if (index >= runtime->commands.size()) {
			return D2RL::ConsoleCommandResult::Failed;
		}
		record = runtime->commands[index];
	}
	// The views may not be NUL-terminated; the plugin gets terminated copies.
	const std::string input(invocation.input);
	const std::string name(invocation.name);
	const std::string args(invocation.args);

	D2RL::ConsoleCommandContext command {};
	command.contextSize = D2RL::ConsoleCommandContextSize;
	command.inputLength = static_cast<uint32_t>(input.size());
	command.nameLength  = static_cast<uint32_t>(name.size());
	command.argsLength  = static_cast<uint32_t>(args.size());
	command.input       = input.c_str();
	command.name        = name.c_str();
	command.args        = args.c_str();
	command.plugin      = &runtime->context;

	D2RL::ConsoleCommandResult result = D2RL::ConsoleCommandResult::Failed;
	api::FaultCapture          fault;
	if (detail::GuardedConsoleCommand(record.callback, client, &command, record.userData, &result, &fault) != detail::CallStatus::Ok) {
		use.Release();
		HandleRuntimeFault(&runtime->context, "console command '" + record.name + "'", &fault);
		return D2RL::ConsoleCommandResult::Failed;
	}
	return result;
}

}
