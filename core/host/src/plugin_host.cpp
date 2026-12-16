#ifdef _WIN32
#include <excpt.h>
#endif

#include <openloader/core/host_session.h>
#include <openloader/core/startup_settings.h>

#include "companion_resources.h"

#include <openloader/api/ol_dispatch.h>
#include <openloader/compat/lifecycle_v2.hpp>
#include <openloader/dev_session.h>
#include <openloader/gamedata/game_rules.h>
#include <openloader/gamedata/gamedata.h>
#include <openloader/runtime/runtime_services.h>

#include <openloader_internal/hook_service.h>
#include <openloader_internal/patch_api.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <unordered_map>

namespace openloader::core {

namespace {

constexpr auto HookRemovalBudget = std::chrono::milliseconds(5000);

std::filesystem::path Utf8Path(std::string_view text) {
	return std::filesystem::path(Widen(text));
}

// [RC-03] The [render] base aspect first, so binding hands the host the effective value at once.
void BindRenderAudio(Core& core, const HostSettings& settings, internal::HostServices& host, LogSink& log) noexcept {
	const RenderSettings& render = settings.render;
	if (render.aspectNumerator != 0 && render.aspectDenominator != 0) {
		ol_aspect_override aspect {};
		aspect.structSize  = OL_ASPECT_OVERRIDE_V1_SIZE;
		aspect.numerator   = render.aspectNumerator;
		aspect.denominator = render.aspectDenominator;
		aspect.flags       = render.aspectPillarboxUi ? OL_ASPECT_PILLARBOX : 0u;
		if (OL_FAILED(core.SetUserAspect(&aspect))) {
			log.Write(LogLevel::Warn, "OpenLoader.toml: the [render] aspect was refused; the game keeps its own.");
		}
	}
	const ol_render_audio_backend* backend = host.renderAudio();
	if (backend == nullptr) {
		return;
	}
	if (const ol_result result = core.BindRenderAudio(backend, host.hostUserData()); OL_FAILED(result)) {
		try {
			log.Write(LogLevel::Warn, "The host's render/audio backend was refused (" + std::to_string(result) + ").");
		} catch (...) {
		}
	}
}

// ABI 2 and 3 plugins are served on the ABI 4 surface.
uint32_t ServedAbi(uint32_t abi) noexcept {
	return abi < 4 ? 4 : abi;
}

internal::OwnerRef MakeRef(const PluginRuntime& runtime) {
	internal::OwnerRef ref;
	ref.token       = runtime.owner.generation;
	ref.pluginId    = runtime.id;
	ref.abi         = ServedAbi(runtime.abi);
	ref.nativeHooks = D2RL::HasFlag(runtime.flags, D2RL::PluginFlags::NativeHooks);
	return ref;
}

struct UseRecord {
	OwnerUse use;
};

AttachBuildMetadata ReadBuildMetadata(const internal::AttachSnapshot& attach) {
	AttachBuildMetadata meta;
	meta.buildVersion        = attach.gameVersion != nullptr ? attach.gameVersion : "";
	meta.buildName           = attach.gameBuild != nullptr ? attach.gameBuild : "";
	meta.runtimeFlags        = attach.runtimeFlags;
	meta.launchPlatform      = attach.launchPlatform;
	meta.modDataVersionBuild = attach.dataBuildNumber;
	return meta;
}

void LogBuildMetadata(LogSink& log, const AttachBuildMetadata& meta) {
	if (meta.buildVersion.empty() && meta.buildName.empty() && meta.modDataVersionBuild == 0) {
		return;
	}
	const std::string dataBuild = meta.modDataVersionBuild != 0 ? std::to_string(meta.modDataVersionBuild) : "?";
	log.Write(LogLevel::Info, "OL-CONTEXT-META version=" + (meta.buildVersion.empty() ? "?" : meta.buildVersion)
	                              + " build=" + (meta.buildName.empty() ? "?" : meta.buildName) + " data_build=" + dataBuild);
}

const char* TooltipAnchorName(D2RL::SharedEvents::ItemTooltipAnchor anchor) noexcept {
	switch (anchor) {
		case D2RL::SharedEvents::ItemTooltipAnchor::None:              return nullptr;
		case D2RL::SharedEvents::ItemTooltipAnchor::Defense:           return "defense";
		case D2RL::SharedEvents::ItemTooltipAnchor::Damage:            return "damage";
		case D2RL::SharedEvents::ItemTooltipAnchor::ChanceToBlock:     return "chance_to_block";
		case D2RL::SharedEvents::ItemTooltipAnchor::Durability:        return "durability";
		case D2RL::SharedEvents::ItemTooltipAnchor::Quantity:          return "quantity";
		case D2RL::SharedEvents::ItemTooltipAnchor::RequiredStrength:  return "required_strength";
		case D2RL::SharedEvents::ItemTooltipAnchor::RequiredDexterity: return "required_dexterity";
		case D2RL::SharedEvents::ItemTooltipAnchor::RequiredLevel:     return "required_level";
		case D2RL::SharedEvents::ItemTooltipAnchor::AttackSpeed:       return "attack_speed";
		case D2RL::SharedEvents::ItemTooltipAnchor::Sockets:           return "sockets";
	}
	return nullptr;
}

class RuntimeEventsFamily final : public ServiceFamily, public internal::GameEventSink {
public:
	explicit RuntimeEventsFamily(CoreEventHub& events) : events_(events) {
		events_.Subscribe(*this);
	}

	~RuntimeEventsFamily() override {
		events_.Unsubscribe(*this);
	}

	void onDispatchMonsterDeath(const void* eventData, uint32_t eventSize) noexcept override {
		if (eventData == nullptr || eventSize < sizeof(D2RL::Lifecycle::MonsterDeathEvent)) {
			return;
		}
		runtime::RuntimeServices* services = runtime::ActiveRuntimeServices();
		if (services == nullptr) {
			return;
		}
		D2RL::Lifecycle::MonsterDeathEvent ev {};
		std::memcpy(&ev, eventData, sizeof(ev));
		if (ev.structSize < D2RL::Lifecycle::MonsterDeathEventRequiredSize) {
			return;
		}
		services->lifecycle.DispatchMonsterDeath(ev);
	}

	bool onSharedEventRunItemTooltipListeners(void* item, ol_item_tooltip_contribution_visitor_fn visitor,
	                                          void* userData) noexcept override {
		try {
			runtime::RuntimeServices* services = runtime::ActiveRuntimeServices();
			if (services == nullptr) {
				return false;
			}
			const auto contributions = services->sharedEvent.DispatchItemTooltip(item);
			if (visitor != nullptr) {
				for (const auto& entry : contributions) {
					ol_item_tooltip_contribution wire {};
					wire.structSize = sizeof(ol_item_tooltip_contribution);
					wire.placement  = static_cast<uint32_t>(entry.position);
					wire.priority   = entry.priority;
					wire.reserved   = 0;
					wire.text       = entry.text.c_str();
					wire.anchor     = TooltipAnchorName(entry.anchor);
					wire.region     = static_cast<uint32_t>(entry.region);
					wire.anchorId   = static_cast<uint32_t>(entry.anchor);
					wire.fallback   = static_cast<uint32_t>(entry.fallback);
					wire.slot       = entry.slot;
					visitor(&wire, userData);
				}
			}
			return true;
		} catch (...) {
			return false;
		}
	}

private:
	CoreEventHub& events_;
};

struct HostVirtualResourceStore {
	std::mutex                                  mutex;
	std::unordered_map<std::string, std::string> entries;
};

HostVirtualResourceStore& VirtualResourceStore() noexcept {
	static HostVirtualResourceStore store;
	return store;
}

std::string NormalizeVirtualResourcePath(std::string_view raw) {
	std::string out;
	out.reserve(raw.size());
	for (char c : raw) {
		if (c == '\\') {
			c = '/';
		} else if (c >= 'A' && c <= 'Z') {
			c = static_cast<char>(c - 'A' + 'a');
		}
		out.push_back(c);
	}
	const size_t first = out.find_first_not_of('/');
	if (first == std::string::npos) {
		return {};
	}
	if (first > 0) {
		out.erase(0, first);
	}
	return out;
}

runtime::RuntimeServices* SessionRuntimeServices(const Core* core) noexcept {
	runtime::RuntimeServices* services = runtime::ActiveRuntimeServices();
	return services != nullptr && &services->Core() == core ? services : nullptr;
}

bool IsValidDevConsoleCommand(const char* command) noexcept {
	if (command == nullptr) {
		return false;
	}
	size_t length           = 0;
	bool   hasNonWhitespace = false;
	while (length <= OL_DEV_CONSOLE_COMMAND_MAX && command[length] != '\0') {
		const unsigned char ch = static_cast<unsigned char>(command[length]);
		if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n' && ch != '\v' && ch != '\f') {
			hasNonWhitespace = true;
		}
		++length;
	}
	return length > 0 && length <= OL_DEV_CONSOLE_COMMAND_MAX && hasNonWhitespace;
}

bool GuardedReadActiveGame(const void* clientSession, uintptr_t activeGameField, bool* outInGame) noexcept {
	if (clientSession == nullptr || outInGame == nullptr) {
		return false;
	}
	*outInGame = false;
#ifdef _WIN32
	__try {
		uintptr_t activeGame = 0;
		std::memcpy(&activeGame, static_cast<const uint8_t*>(clientSession) + activeGameField, sizeof(activeGame));
		*outInGame = activeGame != 0;
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		*outInGame = false;
		return false;
	}
#else
	uintptr_t activeGame = 0;
	std::memcpy(&activeGame, static_cast<const uint8_t*>(clientSession) + activeGameField, sizeof(activeGame));
	*outInGame = activeGame != 0;
	return true;
#endif
}

bool GuardedReadDebugMode(const uint8_t* debugDisabled, const bool* debugDisabledByMod) noexcept {
	if (debugDisabled == nullptr) {
		return false;
	}
#ifdef _WIN32
	__try {
		uint8_t disabledByte = 1u;
		std::memcpy(&disabledByte, debugDisabled, sizeof(disabledByte));
		if (disabledByte != 0u) {
			return false;
		}
		if (debugDisabledByMod != nullptr) {
			uint8_t modDisabledByte = 0u;
			std::memcpy(&modDisabledByte, debugDisabledByMod, sizeof(modDisabledByte));
			if (modDisabledByte != 0u) {
				return false;
			}
		}
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
#else
	uint8_t disabledByte = 1u;
	std::memcpy(&disabledByte, debugDisabled, sizeof(disabledByte));
	if (disabledByte != 0u) {
		return false;
	}
	if (debugDisabledByMod != nullptr) {
		uint8_t modDisabledByte = 0u;
		std::memcpy(&modDisabledByte, debugDisabledByMod, sizeof(modDisabledByte));
		if (modDisabledByte != 0u) {
			return false;
		}
	}
	return true;
#endif
}

#if defined(_WIN32) || defined(_MSC_VER)
using CompatExecConsoleFnAlias  = bool(__cdecl*)(const char*);
using DirectExecConsoleFnAlias  = void(__cdecl*)(const char*);
using GetCheatsEnabledFnAlias   = int32_t(__cdecl*)();
using SetCheatsEnabledFnAlias   = void(__cdecl*)(int32_t);
using SetCompatDevPolicyFnAlias = void(__cdecl*)(uint8_t, uint8_t);
#else
using CompatExecConsoleFnAlias  = bool (*)(const char*);
using DirectExecConsoleFnAlias  = void (*)(const char*);
using GetCheatsEnabledFnAlias   = int32_t (*)();
using SetCheatsEnabledFnAlias   = void (*)(int32_t);
using SetCompatDevPolicyFnAlias = void (*)(uint8_t, uint8_t);
#endif

void GuardedSetCompatDevPolicy(SetCompatDevPolicyFnAlias fn, uint8_t allowDebug, uint8_t allowConsole) noexcept {
	if (fn == nullptr) {
		return;
	}
#ifdef _WIN32
	__try {
		fn(allowDebug, allowConsole);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
	}
#else
	fn(allowDebug, allowConsole);
#endif
}

ol_result GuardedExecuteCompatConsole(CompatExecConsoleFnAlias fn, const char* command) noexcept {
	if (fn == nullptr) {
		return OL_ERR_UNAVAILABLE;
	}
#ifdef _WIN32
	__try {
		return fn(command) ? OL_OK : OL_ERR_UNAVAILABLE;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return OL_ERR_INTERNAL;
	}
#else
	return fn(command) ? OL_OK : OL_ERR_UNAVAILABLE;
#endif
}

ol_result GuardedExecuteDirectConsole(DirectExecConsoleFnAlias consoleExecute, GetCheatsEnabledFnAlias getCheatsEnabled,
                                      SetCheatsEnabledFnAlias setCheatsEnabled, const char* command) noexcept {
	if (consoleExecute == nullptr) {
		return OL_ERR_UNAVAILABLE;
	}
	const bool hasCheats = getCheatsEnabled != nullptr && setCheatsEnabled != nullptr;
	int32_t    saved     = 0;
#ifdef _WIN32
	if (hasCheats) {
		__try {
			saved = getCheatsEnabled();
			setCheatsEnabled(1);
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			return OL_ERR_INTERNAL;
		}
	}
	ol_result result = OL_OK;
	__try {
		consoleExecute(command);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		result = OL_ERR_INTERNAL;
	}
	if (hasCheats) {
		__try {
			setCheatsEnabled(saved);
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			result = OL_ERR_INTERNAL;
		}
	}
	return result;
#else
	if (hasCheats) {
		saved = getCheatsEnabled();
		setCheatsEnabled(1);
	}
	consoleExecute(command);
	if (hasCheats) {
		setCheatsEnabled(saved);
	}
	return OL_OK;
#endif
}

}

void RegisterHostVirtualResource(std::string virtualPath, std::string content) {
	std::string key = NormalizeVirtualResourcePath(virtualPath);
	if (key.empty()) {
		return;
	}
	auto& store = VirtualResourceStore();
	std::lock_guard<std::mutex> lock(store.mutex);
	store.entries.insert_or_assign(std::move(key), std::move(content));
}

void UnregisterHostVirtualResource(std::string_view virtualPath) {
	const std::string key = NormalizeVirtualResourcePath(virtualPath);
	if (key.empty()) {
		return;
	}
	auto& store = VirtualResourceStore();
	std::lock_guard<std::mutex> lock(store.mutex);
	store.entries.erase(key);
}

int32_t TryReadHostVirtualResource(const char* virtualPath, void* buffer, size_t bufferCapacity,
                                   size_t* outBytesRead) noexcept {
	if (outBytesRead == nullptr) {
		return OL_ERR_INVALID_ARG;
	}
	*outBytesRead = 0;
	if (virtualPath == nullptr || (buffer == nullptr && bufferCapacity != 0)) {
		return OL_ERR_INVALID_ARG;
	}
	try {
		const std::string key = NormalizeVirtualResourcePath(virtualPath);
		if (key.empty()) {
			return OL_ERR_NOT_FOUND;
		}
		auto& store = VirtualResourceStore();
		std::lock_guard<std::mutex> lock(store.mutex);
		const auto it = store.entries.find(key);
		if (it == store.entries.end()) {
			return OL_ERR_NOT_FOUND;
		}
		const std::string& content = it->second;
		*outBytesRead              = content.size();
		if (content.size() > bufferCapacity) {
			return OL_ERR_BUFFER_TOO_SMALL;
		}
		if (!content.empty()) {
			std::memcpy(buffer, content.data(), content.size());
		}
		return OL_OK;
	} catch (...) {
		return OL_ERR_INTERNAL;
	}
}

void HostLogSink::Write(LogLevel level, std::string_view message) noexcept {
	const bool wanted = level == LogLevel::Error || (level == LogLevel::Warn && level_ != LoaderLogLevel::Error)
	                    || (level == LogLevel::Info
	                        && (level_ == LoaderLogLevel::Info || level_ == LoaderLogLevel::Debug
	                            || level_ == LoaderLogLevel::Trace));
	if (!wanted) {
		return;
	}
	try {
		const std::string text(message);
		host_.log(level == LogLevel::Error ? OL_LOG_ERROR : level == LogLevel::Warn ? OL_LOG_WARN : OL_LOG_INFO, "plugin-host",
		          text.c_str());
	} catch (...) {
	}
}

HostSession::HostSession(internal::Registry& registry, const internal::AttachSnapshot& attach, internal::HostServices& host)
	: registry_(registry),
	  attach_(attach),
	  host_(host),
	  settings_(LoadHostSettings(Utf8Path(attach.configPath),
	                             attach.configPath.empty() ? Utf8Path(attach.pluginDir).parent_path()
	                                                       : Utf8Path(attach.configPath).parent_path())),
	  log_(host, settings_.logLevel),
	  console_(log_),
	  companions_(std::make_unique<CompanionResourceLoader>(log_)) {
	CoreOptions options;
	options.log              = &log_;
	options.console          = &console_;
	options.patching         = &patching_;
	options.optionalServices = false; // the host registers optional services per family (core/host/src/families)
	options.observer         = this;
	options.router           = &router_;
	options.companions       = companions_.get();
	options.faultPolicy      = [this](std::string_view id) { return settings_.FaultPolicyFor(id); };
	options.gameImageBase    = attach.moduleBase;
	options.isInGameplay     = [] {
		const runtime::RuntimeServices* services = runtime::ActiveRuntimeServices();
		return services != nullptr && services->lifecycle.InActiveGame();
	};
	options.enableCrashDumps = settings_.crashDumps;
	options.hostConfigPath   = Utf8Path(attach.configPath);
	core_ = std::make_unique<Core>(std::move(options));
	core_->ConfigureSessionPolicy(attach_.hasSessionPolicy ? &attach_.sessionPolicy : nullptr,
	                              settings_.EffectiveLocalAllowDevTools());
	ResolveDevSessionSymbols();
	BindDevSession();
	tables_.Bind(core_.get());
	workers_.onStuck = [this](const std::string& name) {
		const std::string line = "OL-WORKER-STUCK " + name;
		host_.log(OL_LOG_ERROR, "plugin-host", line.c_str());
	};
	workers_.onFault = [this](uint64_t owner, const std::string& name, const api::FaultCapture& fault) {
		try {
			const std::string line = "OL-WORKER-FAULT " + name;
			host_.log(OL_LOG_ERROR, "plugin-host", line.c_str());
			const D2RL::PluginContext* context = core_->FindOwnerContext(owner);
			core_->HandleRuntimeFault(context, "worker '" + name + "'", &fault);
		} catch (...) {
		}
	};
	for (const std::string& warning : settings_.warnings) {
		log_.Write(LogLevel::Warn, "OpenLoader.toml: " + warning);
	}
}

HostSession::~HostSession() {
	Unlink();
	unloadAll();
	UnbindDevSession();
	ReleaseFamilies();
	workers_.StopAll();
	router_.SetAdapter(nullptr);
	patching_.SetApi(nullptr);
	tables_.Bind(nullptr);
	core_.reset();
}

bool HostSession::Link() {
	hub_     = registry_.findAs<internal::LifecycleHub>();
	queues_  = registry_.findAs<internal::ThreadQueues>();
	hooks_   = registry_.findAs<internal::HookService>();
	adapter_ = registry_.findAs<internal::compat::CompatAdapter>();
	if (hub_ == nullptr || queues_ == nullptr) {
		return false;
	}
	devQueues_.store(queues_, std::memory_order_release);
	ResolveDevSessionSymbols();
	BindDevSession();
	router_.SetAdapter(adapter_);
	patching_.SetApi(registry_.findAs<internal::PatchApi>());
	if (adapter_ == nullptr) {
		log_.Write(LogLevel::Warn, "No ABI compatibility layer is present; plugins cannot be loaded.");
	}
	runtime::RuntimeServices* services = runtime::ActiveRuntimeServices();
	if (services == nullptr) {
		return false;
	}
	services->thread.Attach(queues_);
	services->resource.SetDataDirectory(settings_.dataDirectory);
	if (host_.hasVfsRead()) {
		internal::HostServices* host = &host_;
		services->resource.SetHostVfs([host](const char* path, void* buffer, size_t capacity, size_t* bytes) noexcept {
			return host->vfsRead(path, buffer, capacity, bytes);
		});
	}
	// Families go first: a family's sink must see a game event before plugins hear of it.
	try {
		gamedata::GameDataServices* gameServices = gamedata::register_gamedata_services(*core_);
		if (gameServices == nullptr) {
			log_.Write(LogLevel::Error, "The game-data services could not be registered.");
			Unlink();
			return false;
		}
		pluginSettingsStore_ = std::make_unique<settings_ui::PluginSettingsStore>();
		ServiceFamilyContext context {*core_, tables_, gamedata_, host_.hasGameSymbols() ? &symbols_ : nullptr, &events_, log_,
		                              host_, *queues_, *hub_, &settings_, pluginSettingsStore_.get()};
		for (auto create : {&CreateDataFamily, &CreateItemFamily, &CreateSettingsUiFamily, &CreateMultiplayerUiFamily,
		                    &CreateUiFamily, &CreateOverlayFamily, &CreateNetworkFamily, &CreateLocalizationFamily,
		                    &CreateGameplayFamily}) {
			if (std::unique_ptr<ServiceFamily> family = create(context)) {
				AddFamily(std::move(family));
			}
		}
		AddFamily(std::make_unique<RuntimeEventsFamily>(events_));
		gameServices->Bind(gamedata_);
		gameRules_.store(&gameServices->GameRules(), std::memory_order_release);
	} catch (...) {
		Unlink();
		return false;
	}
	BindRenderAudio(*core_, settings_, host_, log_);
	BindUiExt();
	// Single coordinated sink brackets SDK and Open API callbacks inside runtime session and shutdown windows.
	ownedSinks_.push_back(std::make_unique<OpenLifecycleSink>(*this));
	for (const auto& sink : ownedSinks_) {
		if (!hub_->addSink(*sink)) {
			Unlink();
			return false;
		}
		sinks_.push_back(sink.get());
	}
	return true;
}

void HostSession::Unlink() noexcept {
	gameRules_.store(nullptr, std::memory_order_release);
	if (hub_ != nullptr) {
		for (auto it = sinks_.rbegin(); it != sinks_.rend(); ++it) {
			hub_->removeSink(**it);
		}
	}
	sinks_.clear();
	ownedSinks_.clear();
	if (runtime::RuntimeServices* services = runtime::ActiveRuntimeServices()) {
		services->thread.Attach(nullptr);
		services->resource.SetHostVfs(nullptr);
	}
	patching_.SetApi(nullptr);
	hub_ = nullptr;
	unloadAll();
	UnbindDevSession();
	// After the plugins: their overrides are gone, so clearing the user aspect hands the host back stock.
	if (core_ != nullptr) {
		core_->UnbindRenderAudio();
	}
	// No UI frame comes any more: with the post cleared, the unbind below cannot stall on a dropped task.
	CloseUiTasks();
	if (pluginSettingsBackend_ != nullptr) {
		(void)core_->BindOpenUiExt(nullptr, nullptr, {});
		pluginSettingsBackend_.reset();
	}
	ReleaseFamilies();
	pluginSettingsStore_.reset();
}

void HostSession::BindUiExt() noexcept {
	const ol_ui_ext_backend* hostUiExt = host_.uiExt();
	if (hostUiExt == nullptr) {
		return;
	}
	try {
		pluginSettingsBackend_ =
		    std::make_unique<settings_ui::PluginSettingsUiExtBackend>(*pluginSettingsStore_, hostUiExt, host_.hostUserData());
		{
			std::lock_guard lock(uiTasksMutex_);
			uiTasksOpen_ = true;
		}
		// The first UI frame supplies the thread's id.
		const UiThread thread {{}, [this](std::function<void()> task) { PostUiTask(std::move(task)); }};
		const ol_result result =
		    core_->BindOpenUiExt(pluginSettingsBackend_->Table(), pluginSettingsBackend_->UserData(), thread);
		if (OL_FAILED(result)) {
			log_.Write(LogLevel::Warn, "The host's UI-ext backend was refused (" + std::to_string(result) + ").");
		}
	} catch (...) {
		log_.Write(LogLevel::Warn, "The host's UI-ext backend could not be bound.");
	}
}

void HostSession::PostUiTask(std::function<void()> task) {
	std::lock_guard lock(uiTasksMutex_);
	if (uiTasksOpen_) {
		uiTasks_.push_back(std::move(task));
	}
}

void HostSession::DrainUiTasks() noexcept {
	try {
		std::deque<std::function<void()>> tasks;
		{
			std::lock_guard lock(uiTasksMutex_);
			tasks.swap(uiTasks_);
		}
		for (const auto& task : tasks) {
			try {
				task();
			} catch (...) {
				log_.Write(LogLevel::Error, "A queued UI-thread task failed.");
			}
		}
	} catch (...) {
	}
}

void HostSession::CloseUiTasks() noexcept {
	try {
		std::deque<std::function<void()>> dropped; // destroyed outside the lock
		std::lock_guard                   lock(uiTasksMutex_);
		uiTasksOpen_ = false;
		dropped.swap(uiTasks_);
	} catch (...) {
	}
	if (core_ != nullptr) {
		core_->ClearUiThreadPost();
	}
}

void HostSession::ReleaseFamilies() noexcept {
	try {
		if (core_ != nullptr) {
			if (gamedata::GameDataServices* gameServices = gamedata::GameDataServices::For(*core_)) {
				gameServices->Unbind();
			}
		}
		families_.clear();
		gamedata_ = gamedata::GameData {};
	} catch (...) {
	}
}

void HostSession::OpenLifecycleSink::onFrame(uint64_t frameIndex) noexcept {
	try {
		if (session_.core_ != nullptr) {
			session_.core_->OpenApi().Events().FireGameFrame(frameIndex);
		}
	} catch (...) {
	}
}

void HostSession::OpenLifecycleSink::onUiFrame(uint64_t frameIndex) noexcept {
	// First, so whatever this frame calls sees the thread and the work queued for it.
	const std::thread::id currentThread = std::this_thread::get_id();
	session_.uiThreadId_.store(currentThread, std::memory_order_release);
	if (session_.core_ != nullptr) {
		session_.core_->SetUiThreadId(currentThread);
	}
	session_.DrainUiTasks();
	// GameJoined, GameLeft and the other gameplay events dispatch here, on the UI thread only.
	if (runtime::RuntimeServices* services = SessionRuntimeServices(session_.core_.get())) {
		runtime::GameplaySnapshot snapshot {};
		if (services->HasGameplayHooks()) {
			snapshot = services->ReadGameplay();
		} else {
			snapshot.game = static_cast<uintptr_t>(session_.activeHostSession_.load(std::memory_order_acquire));
		}
		services->lifecycle.PollGameplay(snapshot);
	}
	try {
		if (session_.core_ != nullptr) {
			session_.core_->RunOpenOverlayFrame(frameIndex);
		}
	} catch (...) {
	}
}

void HostSession::OpenLifecycleSink::onGameCreate(uint32_t sessionId) noexcept {
	session_.activeHostSession_.store(sessionId, std::memory_order_release);
	if (runtime::RuntimeServices* services = SessionRuntimeServices(session_.core_.get())) {
		services->lifecycle.BeginGameSession();
		services->thread.BeginSession(sessionId);
	}
	try {
		if (session_.core_ != nullptr) {
			session_.core_->OpenApi().Events().FireSessionCreate(sessionId);
		}
	} catch (...) {
	}
}

void HostSession::OpenLifecycleSink::onGameDestroy(uint32_t sessionId) noexcept {
	uint32_t   expected = sessionId;
	const bool matched  = session_.activeHostSession_.compare_exchange_strong(expected, 0, std::memory_order_acq_rel);
	// A stale destroy arriving after a newer create must neither clear nor end that newer session.
	if (!matched && expected != 0) {
		return;
	}
	try {
		if (session_.core_ != nullptr) {
			session_.core_->OpenApi().Events().FireSessionDestroy(sessionId);
		}
	} catch (...) {
	}
	if (runtime::RuntimeServices* services = SessionRuntimeServices(session_.core_.get())) {
		services->lifecycle.EndGameSession();
		services->thread.EndSession(sessionId);
	}
}

void HostSession::OpenLifecycleSink::onShutdown() noexcept {
	session_.activeHostSession_.store(0, std::memory_order_release);
	try {
		if (session_.core_ != nullptr) {
			session_.core_->OpenApi().SetPhase(OL_PHASE_SHUTDOWN);
			session_.core_->OpenApi().Events().FireShutdown();
		}
	} catch (...) {
	}
	session_.workers_.StopAll();
	if (runtime::RuntimeServices* services = SessionRuntimeServices(session_.core_.get())) {
		services->lifecycle.Shutdown();
		services->thread.Shutdown();
	}
}

int32_t HostSession::loadAll() noexcept {
	try {
		if (loaded_) {
			return OL_OK;
		}
		loaded_ = true;
		const LaunchScope launch = ResolveLaunchScope(ProcessEnvironment());
		for (const std::string& warning : launch.warnings) {
			log_.Write(LogLevel::Warn, warning);
		}
		const AttachBuildMetadata buildMeta = ReadBuildMetadata(attach_);
		LogBuildMetadata(log_, buildMeta);
		if (!launch.gameDirectory.empty()) {
			LoadScopes(launch);
			return OL_OK;
		}
		if (!launch.activeMod.empty()) {
			log_.Write(LogLevel::Warn, "An active mod was named without a game folder; mod plugins are not loaded.");
		}
		if (attach_.pluginDir.empty()) {
			log_.Write(LogLevel::Info, "No plugin directory was supplied; no plugins to load.");
			return OL_OK;
		}
		const std::filesystem::path base = attach_.configPath.empty() ? Utf8Path(attach_.pluginDir).parent_path()
		                                                              : Utf8Path(attach_.configPath).parent_path();
		DirectoryLoadRequest request;
		request.pluginDirectory = Utf8Path(attach_.pluginDir);
		request.configDirectory = base / L"config";
		request.logDirectory    = base / L"logs";
		request.rootDirectory   = base;
		request.loadOrder       = settings_.loadOrder;
		request.dependencies    = settings_.dependencies;
		request.imageBase       = attach_.moduleBase;
		request.buildVersion        = buildMeta.buildVersion;
		request.buildName           = buildMeta.buildName;
		request.runtimeFlags        = buildMeta.runtimeFlags;
		request.launchPlatform      = buildMeta.launchPlatform;
		request.modDataVersionBuild = buildMeta.modDataVersionBuild;
		report_                     = core_->LoadPluginDirectory(request);
		return OL_OK;
	} catch (...) {
		return OL_ERR_INTERNAL;
	}
}

void HostSession::LoadScopes(const LaunchScope& launch) {
	const StartupSettings startup = ReadStartupSettings(launch, settings_, attach_.moduleBase, ReadBuildMetadata(attach_));
	for (const std::string& note : startup.notes) {
		log_.Write(LogLevel::Info, note);
	}
	for (const std::string& warning : startup.warnings) {
		log_.Write(LogLevel::Warn, warning);
	}
	if (!attach_.pluginDir.empty()) {
		log_.Write(LogLevel::Warn, "The supplied plugin directory is not used: plugins load from the game folder's scopes.");
	}
	report_ = core_->LoadStartupPlugins(startup.loader);
}

void HostSession::attachEnded() noexcept {
	if (core_ == nullptr) {
		return;
	}
	core_->OpenApi().SetPhase(OL_PHASE_RUNNING);
	if (!readyFired_.exchange(true)) {
		try {
			core_->OpenApi().Events().FireReady();
		} catch (...) {
		}
	}
}

void HostSession::unloadAll() noexcept {
	try {
		// Detach game string hooks before tearing down all plugins on host shutdown:
		// during process exit the game's VFS/CASC may already be torn down, so
		// RefreshStringsAfterRemoval must not call back into game file readers.
		if (runtime::RuntimeServices* services = runtime::ActiveRuntimeServices()) {
			services->SetGameHooks(nullptr);
			services->SetGameplayHooks(nullptr);
		}
		if (core_ != nullptr) {
			// Run every plugin's unload export (joining managed threads such as
			// d2rl-enemy-health-bars.dll's worker) without calling FreeLibrary:
			// plugins without an unload export (e.g. statbook.dll) may still have
			// live raw worker threads until ExitProcess terminates peer threads,
			// so unmapping their code pages here would cause an execute AV.
			core_->UnloadLoadedPlugins(/*freeLibrary=*/false);
		}
	} catch (...) {
	}
}

size_t HostSession::loadedCount() const noexcept {
	try {
		return core_ != nullptr ? core_->LoadedPlugins().size() : 0;
	} catch (...) {
		return 0;
	}
}

void HostSession::registerHostVirtualResource(std::string virtualPath, std::string content) {
	RegisterHostVirtualResource(std::move(virtualPath), std::move(content));
}

void HostSession::unregisterHostVirtualResource(std::string_view virtualPath) {
	UnregisterHostVirtualResource(virtualPath);
}

int32_t HostSession::readPluginResource(const char* virtualPath, void* buffer, size_t bufferCapacity,
                                        size_t* outBytesRead) noexcept {
	if (outBytesRead == nullptr) {
		return OL_ERR_INVALID_ARG;
	}
	*outBytesRead = 0;
	if (virtualPath == nullptr || (buffer == nullptr && bufferCapacity != 0)) {
		return OL_ERR_INVALID_ARG;
	}
	try {
		const int32_t hostStatus = TryReadHostVirtualResource(virtualPath, buffer, bufferCapacity, outBytesRead);
		if (hostStatus != OL_ERR_NOT_FOUND) {
			return hostStatus;
		}
		runtime::RuntimeServices* services = runtime::ActiveRuntimeServices();
		if (services == nullptr) {
			return OL_ERR_UNAVAILABLE;
		}
		const auto bytes = services->resource.Resolve(virtualPath);
		if (!bytes) {
			return OL_ERR_NOT_FOUND;
		}
		*outBytesRead = bytes->size();
		if (bytes->size() > bufferCapacity) {
			return OL_ERR_BUFFER_TOO_SMALL;
		}
		if (!bytes->empty()) {
			std::memcpy(buffer, bytes->data(), bytes->size());
		}
		return OL_OK;
	} catch (...) {
		return OL_ERR_INTERNAL;
	}
}

bool HostSession::isCustomTownLevel(uint32_t levelId) const noexcept {
	const gamedata::GameRuleProvider* rules = gameRules_.load(std::memory_order_acquire);
	return rules != nullptr && rules->IsCustomTownLevel(levelId);
}

bool HostSession::find(const void* pluginContext, internal::OwnerRef& out) const noexcept {
	try {
		const auto* context = static_cast<const D2RL::PluginContext*>(pluginContext);
		const auto  runtime = core_->ResolveRuntime(context);
		if (!runtime) {
			return false;
		}
		out = MakeRef(*runtime);
		return true;
	} catch (...) {
		return false;
	}
}

bool HostSession::acquireUse(const void* pluginContext, internal::OwnerRef& out, uintptr_t& use) noexcept {
	try {
		const auto* context = static_cast<const D2RL::PluginContext*>(pluginContext);
		const auto  runtime = core_->ResolveRuntime(context);
		if (!runtime) {
			return false;
		}
		OwnerUse held = core_->Owners().Acquire(context, AcquirePolicy::Active);
		if (!held) {
			return false;
		}
		auto record = std::make_unique<UseRecord>(UseRecord {std::move(held)});
		out         = MakeRef(*runtime);
		use         = reinterpret_cast<uintptr_t>(record.release());
		return true;
	} catch (...) {
		return false;
	}
}

void HostSession::releaseUse(uintptr_t use) noexcept {
	delete reinterpret_cast<UseRecord*>(use);
}

bool HostSession::OnPluginPrepared(const PluginRuntime& runtime) noexcept {
	// Open API plugins take the core's ol_core_api table; only PluginSDK plugins bind to the compat adapter.
	if (runtime.kind == PluginKind::OpenApi) {
		return true;
	}
	if (adapter_ == nullptr) {
		return false;
	}
	const uint32_t abi = ServedAbi(runtime.abi);
	if (!adapter_->supportsAbi(abi)) {
		return false;
	}
	internal::compat::PluginBinding binding;
	binding.pluginContext = &runtime.context;
	binding.pluginId      = runtime.id;
	binding.abi           = abi;
	binding.owner         = runtime.owner.generation;
	return adapter_->bindPlugin(binding);
}

void HostSession::ReleaseOwnerResources(const PluginRuntime& runtime) noexcept {
	const internal::OwnerToken token = runtime.owner.generation;
	if (queues_ != nullptr) {
		queues_->cancelOwner(token);
	}
	if (workers_.StopOwner(token) > 0) {
		runtime.keepModuleLoaded.store(true);
		log_.Write(LogLevel::Error, "OL-WORKER-STUCK plugin=" + runtime.id + " module stays loaded");
	}
	if (hooks_ != nullptr) {
		const internal::HookStatus status = hooks_->removeOwner(token, HookRemovalBudget);
		if (status == internal::HookStatus::Busy) {
			runtime.keepModuleLoaded.store(true);
			log_.Write(LogLevel::Error, "OL-HOOK-BUSY plugin=" + runtime.id + " module stays loaded");
		}
	}
}

void HostSession::OnPluginRolledBack(const PluginRuntime& runtime) noexcept {
	ReleaseOwnerResources(runtime);
	if (adapter_ != nullptr && runtime.kind == PluginKind::Abi) {
		adapter_->unbindPlugin(&runtime.context);
	}
}

void HostSession::OnPluginDisabled(const PluginRuntime& runtime) noexcept {
	ReleaseOwnerResources(runtime);
}

void HostSession::OnPluginUnloading(const PluginRuntime& runtime) noexcept {
	ReleaseOwnerResources(runtime);
}

void HostSession::ResolveDevSessionSymbols() noexcept {
	DevSessionNative resolved {};
	resolved.clientSession = symbols_.Var("game.var.client_session");
	if (const std::optional<uintptr_t> field = symbols_.Field("game.field.client_session_active_game")) {
		resolved.activeGameField    = *field;
		resolved.hasActiveGameField = true;
	}
	resolved.debugDisabled      = static_cast<const uint8_t*>(symbols_.Var("game.var.debug_disabled"));
	resolved.debugDisabledByMod = static_cast<const bool*>(symbols_.Var("core.var.debug_disabled_by_mod"));
	resolved.compatExecConsole  = symbols_.Fn<CompatExecConsoleFn>("compat.fn.execute_console_command");
	resolved.consoleExecute     = symbols_.Fn<DirectExecConsoleFn>("game.fn.console_execute");
	resolved.getCheatsEnabled   = symbols_.Fn<GetCheatsEnabledFn>("game.fn.get_cheats_enabled");
	resolved.setCheatsEnabled   = symbols_.Fn<SetCheatsEnabledFn>("game.fn.set_cheats_enabled");
	resolved.setCompatDevPolicy = symbols_.Fn<SetCompatDevPolicyFn>("compat.fn.set_dev_session_policy");
	std::lock_guard lock(devSessionMutex_);
	devSessionNative_ = resolved;
}

void HostSession::OnSessionPolicyChanged(const ol_session_policy& policy, void* userData) noexcept {
	if (userData != nullptr) {
		static_cast<const HostSession*>(userData)->PushCompatDevSessionPolicy(policy);
	}
}

void HostSession::PushCompatDevSessionPolicy(const ol_session_policy& policy) const noexcept {
	const DevSessionNative native = SnapshotDevSessionNative();
	GuardedSetCompatDevPolicy(native.setCompatDevPolicy, static_cast<uint8_t>(PolicyAllowsDebugMode(policy) ? 1u : 0u),
	                          static_cast<uint8_t>(PolicyAllowsConsoleExec(policy) ? 1u : 0u));
}

HostSession::DevSessionNative HostSession::SnapshotDevSessionNative() const noexcept {
	std::lock_guard lock(devSessionMutex_);
	return devSessionNative_;
}

void HostSession::BindDevSession() noexcept {
	if (core_ != nullptr) {
		Core::DevSessionCallbacks callbacks {};
		callbacks.userData = this;
		callbacks.isInGame = [](void* userData) noexcept -> bool {
			return static_cast<HostSession*>(userData)->DevIsInGame();
		};
		callbacks.isDebugModeEnabled = [](void* userData) noexcept -> bool {
			return static_cast<HostSession*>(userData)->DevIsDebugModeEnabled();
		};
		callbacks.executeConsoleCommand = [](void* userData, const char* command) noexcept -> ol_result {
			return static_cast<HostSession*>(userData)->DevExecuteConsoleCommand(command);
		};
		callbacks.isUiThread = [](void* userData) noexcept -> bool {
			return static_cast<HostSession*>(userData)->DevIsUiThread();
		};
		core_->SetDevSessionCallbacks(callbacks);
		core_->SetSessionPolicyObserver(&HostSession::OnSessionPolicyChanged, this);
	}
	if (runtime::RuntimeServices* services = SessionRuntimeServices(core_.get())) {
		runtime::DevSessionHooks hooks {};
		hooks.userData = this;
		hooks.isInGame = [](void* userData) noexcept -> bool {
			return static_cast<HostSession*>(userData)->DevIsInGame();
		};
		hooks.isDebugModeEnabled = [](void* userData) noexcept -> bool {
			return static_cast<HostSession*>(userData)->DevIsDebugModeEnabled();
		};
		hooks.executeConsoleCommand = [](void* userData, const char* command) noexcept -> bool {
			return OL_SUCCEEDED(static_cast<HostSession*>(userData)->DevExecuteConsoleCommand(command));
		};
		hooks.getSessionPolicy = [](void* userData, D2RL::Lifecycle::SessionPolicy* out) noexcept -> bool {
			return static_cast<HostSession*>(userData)->DevGetSessionPolicy(out);
		};
		services->lifecycle.SetDevSessionHooks(hooks);
	}
}

void HostSession::UnbindDevSession() noexcept {
	devQueues_.store(nullptr, std::memory_order_release);
	uiThreadId_.store(std::thread::id {}, std::memory_order_release);
	if (core_ != nullptr) {
		core_->SetSessionPolicyObserver(nullptr, nullptr);
		core_->SetDevSessionCallbacks({});
	}
	if (runtime::RuntimeServices* services = SessionRuntimeServices(core_.get())) {
		services->lifecycle.SetDevSessionHooks({});
	}
}

bool HostSession::DevIsInGame() const noexcept {
	const DevSessionNative native = SnapshotDevSessionNative();
	if (native.clientSession != nullptr && native.hasActiveGameField) {
		bool inGame = false;
		return GuardedReadActiveGame(native.clientSession, native.activeGameField, &inGame) && inGame;
	}
	const runtime::RuntimeServices* services = SessionRuntimeServices(core_.get());
	return services != nullptr && services->lifecycle.InActiveGame();
}

bool HostSession::DevIsDebugModeEnabled() const noexcept {
	if (core_ == nullptr || !PolicyAllowsDebugMode(core_->SessionPolicy())) {
		return false;
	}
	const DevSessionNative native = SnapshotDevSessionNative();
	return GuardedReadDebugMode(native.debugDisabled, native.debugDisabledByMod);
}

bool HostSession::DevIsUiThread() const noexcept {
	const std::thread::id         latched = uiThreadId_.load(std::memory_order_acquire);
	const internal::ThreadQueues* queues  = devQueues_.load(std::memory_order_acquire);
	if (latched != std::thread::id {}) {
		return latched == std::this_thread::get_id() && (queues == nullptr || queues->isUiThread());
	}
	return queues != nullptr && queues->isUiThread();
}

ol_result HostSession::DevExecuteConsoleCommand(const char* command) noexcept {
	if (core_ == nullptr || !PolicyAllowsConsoleExec(core_->SessionPolicy())) {
		return OL_ERR_DENIED;
	}
	if (!IsValidDevConsoleCommand(command)) {
		return OL_ERR_INVALID_ARG;
	}
	if (!DevIsUiThread()) {
		return OL_ERR_WRONG_THREAD;
	}
	const DevSessionNative native = SnapshotDevSessionNative();
	if (native.compatExecConsole != nullptr) {
		return GuardedExecuteCompatConsole(native.compatExecConsole, command);
	}
	if (native.consoleExecute != nullptr) {
		return GuardedExecuteDirectConsole(native.consoleExecute, native.getCheatsEnabled, native.setCheatsEnabled, command);
	}
	return OL_ERR_UNAVAILABLE;
}

bool HostSession::DevGetSessionPolicy(D2RL::Lifecycle::SessionPolicy* out) const noexcept {
	if (core_ == nullptr || out == nullptr || out->structSize < D2RL::Lifecycle::SessionPolicyRequiredSize) {
		return false;
	}
	const uint32_t callerSize = out->structSize;
	if (callerSize > D2RL::Lifecycle::SessionPolicySize) {
		std::memset(reinterpret_cast<uint8_t*>(out) + D2RL::Lifecycle::SessionPolicySize, 0,
		            callerSize - D2RL::Lifecycle::SessionPolicySize);
	}
	const ol_session_policy policy = core_->SessionPolicy();
	out->structSize                = D2RL::Lifecycle::SessionPolicySize;
	out->sessionMode               = static_cast<D2RL::Lifecycle::SessionMode>(policy.sessionMode);
	out->allowDevTools             = policy.allowDevTools;
	out->serverManaged             = policy.serverManaged;
	out->reserved[0]               = 0u;
	out->reserved[1]               = 0u;
	out->policyFlags               = policy.policyFlags;
	return true;
}

void HostSession::OnPluginUnloaded(const PluginRuntime& runtime) noexcept {
	if (adapter_ != nullptr && runtime.kind == PluginKind::Abi) {
		adapter_->unbindPlugin(&runtime.context);
	}
}

}
