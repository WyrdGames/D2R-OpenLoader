#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <openloader/core/core.h>
#include <openloader/core/load_order.h>
#include <openloader/core/patching_host.h>
#include <openloader/frontend/frontend.h>
#include <openloader/gamedata/gamedata.h>
#include <openloader/runtime/runtime_services.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <fstream>
#include <stdexcept>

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

}

std::vector<OwnerKey> OrderOwnersForUnload(const std::vector<OwnerKey>&                      reverseLoadOrder,
                                           const std::vector<std::pair<OwnerKey, OwnerKey>>& edges) {
	std::vector<OwnerKey> remaining = reverseLoadOrder;
	std::vector<OwnerKey> ordered;
	ordered.reserve(remaining.size());
	const auto isRemaining = [&](const OwnerKey& key) {
		return std::find(remaining.begin(), remaining.end(), key) != remaining.end();
	};
	while (!remaining.empty()) {
		auto next = std::find_if(remaining.begin(), remaining.end(), [&](const OwnerKey& provider) {
			return std::none_of(edges.begin(), edges.end(), [&](const auto& edge) {
				return edge.second == provider && !(edge.first == provider) && isRemaining(edge.first);
			});
		});
		if (next == remaining.end()) {
			ordered.insert(ordered.end(), remaining.begin(), remaining.end());
			break;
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
	try {
		if (options_.builtinPatching) {
			patchingHost_ = std::make_unique<PatchingHost>(*this, options_.patchingEngine);
			patchingHost_->Attach();
			if (options_.patching == nullptr) {
				options_.patching = patchingHost_.get();
			}
		}
		runtime::register_runtime_services(*this);
		frontend::register_frontend_services(*this);
		gamedata::register_gamedata_services(*this);
	} catch (...) {
		if (patchingHost_ != nullptr && options_.patching == patchingHost_.get()) {
			options_.patching = nullptr;
		}
		patchingHost_.reset();
		g_activeCore.store(nullptr);
		throw;
	}
}

void Core::SetDependencySource(DependencySource* source) noexcept {
	options_.dependencies = source;
}

Core::~Core() {
	bool anyLoaded = false;
	{
		std::lock_guard lock(mutex_);
		anyLoaded = !loaded_.empty();
	}
	if (anyLoaded) {
		UnloadLoadedPlugins();
	}
	// Process exit: the engine removes every remaining hook and range record.
	if (patchingHost_ != nullptr) {
		if (options_.patching == patchingHost_.get()) {
			options_.patching = nullptr;
		}
		patchingHost_.reset();
	}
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
	{
		std::lock_guard lock(mutex_);
		memoryPatches_.clear();
	}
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
	// The reference loader scans each scope's patches/ directory right before
	// that scope's plugins: mod patches, mod plugins, global patches, global
	// plugins. With an explicit load order every scope is scanned before the
	// ordered activation.
	if (HasExplicitPluginIds(settings.loadOrder)) {
		for (const auto scope : {D2RL::LoadScope::Mod, D2RL::LoadScope::Global}) {
			ApplyScopeMemoryPatches(settings, scope);
		}
		LoadWithExplicitOrder(settings, enabled, report);
	} else {
		for (const auto scope : {D2RL::LoadScope::Mod, D2RL::LoadScope::Global}) {
			ApplyScopeMemoryPatches(settings, scope);
			if (std::find(enabled.begin(), enabled.end(), scope) != enabled.end()) {
				LoadScopeDirect(settings, scope, report);
			}
		}
	}
	log_->Write(LogLevel::Info, "Plugin loading finished.");
	return report;
}

// ScanMemoryPatchDirectoryImpl for an enabled scope and
// RecordDisabledMemoryPatchDirectoryImpl for a disabled one. The
// mod scope is skipped without an active mod.
void Core::ApplyScopeMemoryPatches(const LoaderSettings& settings, D2RL::LoadScope scope) {
	if (patchingHost_ == nullptr) {
		return;
	}
	const ScopeGate gate = GetScopeGate(settings, scope);
	if (gate == ScopeGate::NoActiveMod) {
		return;
	}
	const bool                                   allowed = gate == ScopeGate::Enabled;
	std::vector<patching::MemoryPatchFileResult> results;
	try {
		patching::ScanMemoryPatchDirectory(ResolveScope(settings, scope).loaderDirectory / L"patches", allowed,
		                                   allowed ? std::string_view {} : std::string_view {DescribeScopeGate(gate, scope)},
		                                   patching::ResolveGameImage(settings.exeBase), results);
	} catch (...) {
		log_->Write(LogLevel::Error, Format("Could not check %s memory patches", ScopeName(scope)));
	}
	for (const auto& result : results) {
		const std::string path = Narrow(result.path.wstring());
		switch (result.status) {
		case patching::MemoryPatchFileStatus::Applied:
			log_->Write(LogLevel::Info, "Applied memory patch '" + (result.name.empty() ? Narrow(result.path.filename().wstring()) : result.name)
			                                + "' (" + path + ")");
			break;
		case patching::MemoryPatchFileStatus::Failed:
			log_->Write(LogLevel::Error, "Memory patch failed: " + result.error + " (" + path + ")");
			break;
		case patching::MemoryPatchFileStatus::Disabled:
			log_->Write(LogLevel::Info, "Skipped memory patch: " + result.error + " (" + path + ")");
			break;
		}
	}
	std::lock_guard lock(mutex_);
	memoryPatches_.insert(memoryPatches_.end(), results.begin(), results.end());
}

std::vector<patching::MemoryPatchFileResult> Core::MemoryPatchResults() const {
	std::lock_guard lock(mutex_);
	return memoryPatches_;
}

void Core::LoadScopeDirect(const LoaderSettings& settings, D2RL::LoadScope scope, LoadReport& report) {
	const ScopeLayout       layout = ResolveScope(settings, scope);
	const EnumerationResult files  = EnumeratePluginDlls(layout.pluginDirectory);
	if (!files.ok) {
		Report(report, MakeEvent(LoadEventKind::ScopeError, layout.pluginDirectory.wstring(), scope, {},
		                         Format("Could not check %s plugins: Windows error %lu", ScopeName(scope), files.windowsError), {}));
		return;
	}
	const LoadedScopeLookup lookup = [this](std::string_view id) { return FindLoadedScope(id); };
	for (size_t i = 0; i < files.files.size(); ++i) {
		const std::wstring path  = files.files[i].wstring();
		ProbeResult        probe = ProbePluginCandidate(path, scope, i, lookup);
		switch (probe.outcome) {
		case ProbeOutcome::Accepted:
			ActivateCandidate(*probe.candidate, settings, report);
			break;
		case ProbeOutcome::Rejected:
			Report(report, MakeEvent(LoadEventKind::Rejected, path, scope, {}, probe.title, probe.detail));
			break;
		case ProbeOutcome::Failed:
			Report(report, MakeEvent(LoadEventKind::Failed, path, scope, {}, probe.title, probe.detail));
			break;
		case ProbeOutcome::Skipped:
			Report(report, MakeEvent(LoadEventKind::Skipped, path, scope, {}, probe.title, probe.detail));
			break;
		}
	}
}

void Core::LoadWithExplicitOrder(const LoaderSettings& settings, const std::vector<D2RL::LoadScope>& scopes, LoadReport& report) {
	// CollectPluginCandidates: probe every enabled scope first.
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
				candidates.push_back(std::move(*probe.candidate));
				continue;
			}
			const LoadEventKind kind = probe.outcome == ProbeOutcome::Failed    ? LoadEventKind::Failed
			                           : probe.outcome == ProbeOutcome::Skipped ? LoadEventKind::Skipped
			                                                                    : LoadEventKind::Rejected;
			Report(report, MakeEvent(kind, path, scope, {}, probe.title, probe.detail));
		}
	}

	std::vector<OrderCandidate> order;
	order.reserve(candidates.size());
	for (const auto& candidate : candidates) {
		order.push_back(OrderCandidate {candidate.id, candidate.scope});
	}
	const CandidateSelection selection = SelectAndOrderCandidates(order, settings.loadOrder);

	for (const auto& [index, reason] : selection.dropped) {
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
	for (const auto& entry : selection.unmatched) {
		Report(report, MakeEvent(LoadEventKind::OrderEntryUnmatched, {}, std::nullopt, entry, "Plugin load order",
		                         Format("Plugin load order entry '%s' does not match an enabled plugin", entry.c_str())));
	}
	for (const size_t index : selection.ordered) {
		ActivateCandidate(candidates[index], settings, report);
	}
}

bool Core::ActivateCandidate(PluginCandidate& candidate, const LoaderSettings& settings, LoadReport& report) {
	const auto fail = [&](std::string title, std::string detail) {
		Report(report, MakeEvent(LoadEventKind::Failed, candidate.path, candidate.scope, candidate.id, std::move(title), std::move(detail)));
		candidate.module.Reset();
		return false;
	};

	std::shared_ptr<PluginRuntime> runtime;
	try {
		const ScopeLayout layout = ResolveScope(settings, candidate.scope);
		runtime                  = std::make_shared<PluginRuntime>();
		runtime->id              = candidate.id;
		runtime->activeMod       = settings.activeMod;
		runtime->buildVersion    = settings.buildVersion;
		runtime->buildName       = settings.buildName;
		if (!settings.activeMod.empty()) {
			const ScopeLayout modLayout   = ResolveScope(settings, D2RL::LoadScope::Mod);
			runtime->modDirectory         = modLayout.root.wstring();
			runtime->modSupportDirectory  = modLayout.loaderDirectory.wstring();
		}
		runtime->scopeRootDirectory = layout.root.wstring();
		runtime->pluginDirectory    = layout.pluginDirectory.wstring();
		runtime->pluginPath         = candidate.path;
		runtime->configPath         = (layout.configDirectory / (Widen(candidate.id) + L".toml")).wstring();
		runtime->logPath            = (layout.logDirectory / (Widen(candidate.id) + L".log")).wstring();
		runtime->scope              = candidate.scope;
		runtime->flags              = candidate.flags;
		runtime->abi                = candidate.info->abiVersion;
		runtime->unload             = candidate.unload;
		{
			std::lock_guard lock(mutex_);
			runtime->loadSequence = nextSequence_++;
		}
		runtime->BindContext(&Api(), settings.exeBase, settings.runtimeFlags, settings.launchPlatform, settings.modDataVersionBuild);
	} catch (...) {
		return fail("Could not prepare the plugin runtime", "OpenLoader could not finish loading the plugin");
	}

	{
		// The reference host starts every loaded plugin's log afresh as an empty
		// UTF-8 file with a byte order mark.
		std::error_code error;
		std::filesystem::create_directories(std::filesystem::path(runtime->logPath).parent_path(), error);
		std::ofstream log(std::filesystem::path(runtime->logPath), std::ios::binary | std::ios::trunc);
		if (!(log << "\xEF\xBB\xBF")) {
			log_->Write(LogLevel::Warn, Format("Could not clear the log for plugin '%s'.", candidate.id.c_str()));
		}
	}

	EmbeddedConfig embedded;
	std::string    configError;
	if (!ReadEmbeddedConfig(candidate.module.Get(), embedded, configError)) {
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

	if (options_.companions != nullptr && !options_.companions->PrepareCompanion(*owner, *runtime)) {
		owners_.Rollback(*owner);
		ForgetRuntime(&runtime->context);
		return fail("Plugin resources could not be loaded", "OpenLoader could not prepare the plugin's companion resources");
	}

	bool             loaded = false;
	const auto       status = detail::GuardedLoad(candidate.load, &runtime->context, &loaded);
	PatchApiBackend* patching = options_.patching;
	if (status == detail::CallStatus::Faulted) {
		const unsigned long code = detail::LastFaultCode();
		owners_.Rollback(*owner);
		if (patching != nullptr) {
			patching->RemoveOwnerInlineHooks(*owner);
		}
		ForgetRuntime(&runtime->context);
		return fail("Plugin crashed while loading", Format("D2RLoaderLoadPlugin raised exception 0x%08lx", code));
	}
	if (!loaded) {
		Report(report, MakeEvent(LoadEventKind::Failed, candidate.path, candidate.scope, candidate.id, "Plugin could not be loaded",
		                         "The plugin reported that it could not load"));
		owners_.Rollback(*owner);
		if (patching != nullptr) {
			patching->RemoveOwnerInlineHooks(*owner);
		}
		ForgetRuntime(&runtime->context);
		candidate.module.Reset();
		return false;
	}

	const bool published = owners_.Publish(*owner);
	bool       stored    = false;
	if (published) {
		try {
			std::lock_guard lock(mutex_);
			loaded_.push_back(runtime);
			stored = true;
		} catch (...) {
			stored = false;
		}
	}
	if (!published || !stored) {
		if (published) {
			owners_.Drain(*owner);
		}
		if (patching != nullptr) {
			patching->RemoveOwnerInlineHooks(*owner);
		}
		if (runtime->unload != nullptr && detail::GuardedUnload(runtime->unload) != detail::CallStatus::Ok) {
			log_->Write(LogLevel::Error, Format("Plugin '%s' crashed during shutdown", candidate.id.c_str()));
		}
		owners_.Finalize(*owner);
		ForgetRuntime(&runtime->context);
		return fail(published ? "Could not save the loaded plugin record" : "Could not finish registering plugin services",
		            "OpenLoader could not finish loading the plugin");
	}

	runtime->module = candidate.module.Release();
	Report(report, MakeEvent(LoadEventKind::Loaded, candidate.path, candidate.scope, candidate.id,
	                         Format("Loaded %s plugin '%s'", ScopeName(candidate.scope), candidate.id.c_str()), {}));
	if (!PublishConsoleCommands(*runtime)) {
		log_->Write(LogLevel::Warn, "Some plugin console commands could not be registered.");
	}
	return true;
}

void Core::ForgetRuntime(const D2RL::PluginContext* context) {
	std::vector<uint64_t> tokens;
	{
		std::lock_guard lock(mutex_);
		const auto      it = runtimes_.find(context);
		if (it == runtimes_.end()) {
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

void Core::TeardownOwner(PluginRuntime& runtime, bool callUnload) {
	// BeginPluginServiceTeardown
	owners_.Drain(runtime.owner);
	// RemovePluginInlineHooks
	if (options_.patching != nullptr) {
		options_.patching->RemoveOwnerInlineHooks(runtime.owner);
	}
	// InvokePluginUnload
	if (callUnload && runtime.unload != nullptr && detail::GuardedUnload(runtime.unload) != detail::CallStatus::Ok) {
		log_->Write(LogLevel::Error, Format("Plugin '%s' crashed during shutdown (exception 0x%08lx)", runtime.id.c_str(),
		                                    detail::LastFaultCode()));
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
	std::vector<std::pair<OwnerKey, OwnerKey>> edges;
	if (options_.dependencies != nullptr) {
		edges = options_.dependencies->ServiceHandleEdges();
	}
	for (const OwnerKey& key : OrderOwnersForUnload(keys, edges)) {
		const auto record = std::find_if(records.begin(), records.end(), [&](const auto& runtime) { return runtime->owner == key; });
		if (record == records.end()) {
			continue;
		}
		PluginRuntime& runtime = **record;
		TeardownOwner(runtime, true);
		if (freeLibrary && runtime.module != nullptr) {
			FreeLibrary(static_cast<HMODULE>(runtime.module));
			runtime.module = nullptr;
		}
	}
}

void Core::HandleRuntimeFault(const D2RL::PluginContext* context, std::string_view what) noexcept {
	try {
		const auto  runtime = ResolveRuntime(context);
		const char* id      = runtime ? runtime->id.c_str() : "<unknown>";
		log_->Write(LogLevel::Error, Format("Plugin '%s' faulted in %.*s", id, static_cast<int>(what.size()), what.data()));
		if (options_.isInGameplay && options_.isInGameplay()) {
			log_->Write(LogLevel::Error, "A plugin faulted during gameplay; writing a crash report.");
			if (options_.fatalFault) {
				options_.fatalFault();
			} else {
				__fastfail(FAST_FAIL_FATAL_APP_EXIT);
			}
			return;
		}
		// The reference handler quiesces whatever owner the context has
		// (QuiescePublishedPluginOwner), loaded plugin or not.
		if (const auto owner = owners_.Find(context)) {
			owners_.QuiescePublished(owner->key);
		}
	} catch (...) {
	}
}

std::shared_ptr<PluginRuntime> Core::ResolveRuntime(const D2RL::PluginContext* context) const {
	std::lock_guard lock(mutex_);
	const auto      it = runtimes_.find(context);
	return it != runtimes_.end() ? it->second : nullptr;
}

std::vector<LoadedPlugin> Core::LoadedPlugins() const {
	std::lock_guard           lock(mutex_);
	std::vector<LoadedPlugin> plugins;
	for (const auto& runtime : loaded_) {
		plugins.push_back(LoadedPlugin {runtime->id, runtime->scope, runtime->pluginPath, &runtime->context, runtime->owner});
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
	bool all             = true;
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
	if (detail::GuardedConsoleCommand(record.callback, client, &command, record.userData, &result) != detail::CallStatus::Ok) {
		use.Release();
		HandleRuntimeFault(&runtime->context, "console command '" + record.name + "'");
		return D2RL::ConsoleCommandResult::Failed;
	}
	return result;
}

}
