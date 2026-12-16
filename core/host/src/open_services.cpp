#include "open_services.h"

#include <openloader/api/ol_dispatch.h>

#include <openloader/client/client.h>
#include <openloader/client_world.h>
#include <openloader/gameplay.h>
#include <openloader/hooks.h>
#include <openloader/presentation.h>
#include <openloader/research.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <new>
#include <vector>

namespace openloader::core {

namespace {

struct OpenServicesRegistry {
	std::mutex                 mutex;
	std::vector<OpenServices*> instances;
};

// Immortal storage prevents static-teardown order issues if an instance outlives module exit.
OpenServicesRegistry* ServicesRegistry() noexcept {
	static OpenServicesRegistry* const registry = new (std::nothrow) OpenServicesRegistry();
	return registry;
}

ol_session_policy NormalizeSessionPolicy(const ol_session_policy& policy) noexcept {
	ol_session_policy out {};
	out.structSize    = OL_SESSION_POLICY_V1_SIZE;
	out.sessionMode   = policy.sessionMode;
	out.allowDevTools = policy.allowDevTools != 0u ? 1u : 0u;
	out.serverManaged = policy.serverManaged != 0u ? 1u : 0u;
	out.reserved[0]   = 0u;
	out.reserved[1]   = 0u;
	out.policyFlags   = out.allowDevTools != 0u ? (policy.policyFlags & OL_POLICY_ALLOW_ALL_DEV) : 0u;
	return out;
}

bool IsValidConsoleCommand(const char* command) noexcept {
	if (command == nullptr) return false;
	size_t len = 0;
	bool hasNonWhitespace = false;
	while (len <= OL_DEV_CONSOLE_COMMAND_MAX && command[len] != '\0') {
		const char ch = command[len];
		if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n') {
			hasNonWhitespace = true;
		}
		++len;
	}
	return len > 0 && len <= OL_DEV_CONSOLE_COMMAND_MAX && hasNonWhitespace;
}

// Writes one output record under the structSize convention: the caller's bytes are zeroed, the
// fields are copied and structSize is the number of bytes written.
template <typename T>
ol_result WriteRecord(T* out, T value) {
	if (out == nullptr) return OL_ERR_INVALID_ARG;
	const uint32_t callerSize = out->structSize;
	if (callerSize < sizeof(T)) return OL_ERR_BAD_STRUCT_SIZE;
	value.structSize = static_cast<uint32_t>(sizeof(T));
	std::memset(out, 0, callerSize);
	std::memcpy(out, &value, sizeof(T));
	return OL_OK;
}

// Calls that need a joined server answer UNAVAILABLE; the join manifest is not built (UNSUPPORTED).
ol_result OL_CALL OpenChannel(ol_plugin, const ol_channel_desc*, ol_channel*) OL_NOEXCEPT {
	return OL_ERR_UNAVAILABLE;
}

ol_result OL_CALL CloseChannel(ol_plugin, ol_channel) OL_NOEXCEPT {
	return OL_ERR_NOT_FOUND;
}

ol_result OL_CALL Send(ol_plugin, ol_channel, uint32_t, const void*, uint32_t) OL_NOEXCEPT {
	return OL_ERR_UNAVAILABLE;
}

ol_result OL_CALL RequestDirectJoin(ol_plugin, const ol_direct_join_request*) OL_NOEXCEPT {
	return OL_ERR_UNSUPPORTED;
}

ol_result OL_CALL Leave(ol_plugin) OL_NOEXCEPT {
	return OL_ERR_UNAVAILABLE;
}

ol_result OL_CALL GetJoinStatus(ol_plugin, ol_join_status* out) OL_NOEXCEPT {
	ol_join_status status {};
	status.state      = OL_JOIN_IDLE;
	status.lastResult = OL_OK;
	return WriteRecord(out, status);
}

ol_result OL_CALL GetHandshakeResult(ol_plugin, ol_handshake_result*) OL_NOEXCEPT {
	return OL_ERR_UNAVAILABLE;
}

ol_result OL_CALL GetServerPolicy(ol_plugin, ol_server_policy*) OL_NOEXCEPT {
	return OL_ERR_NOT_FOUND;
}

ol_result OL_CALL EnumPolicyScripts(ol_plugin, ol_policy_script*, uint32_t, uint32_t* outCount) OL_NOEXCEPT {
	if (outCount == nullptr) return OL_ERR_INVALID_ARG;
	*outCount = 0;
	return OL_OK;
}

// Not joined: local rules only (docs/design/lua-ui-push.md 2.7).
ol_result OL_CALL CheckScript(ol_plugin, const char* name, const char* sha256) OL_NOEXCEPT {
	return name == nullptr || sha256 == nullptr ? OL_ERR_INVALID_ARG : OL_OK;
}

ol_result OL_CALL GetWireProfile(ol_plugin, uint32_t*) OL_NOEXCEPT {
	return OL_ERR_UNAVAILABLE;
}

ol_result OL_CALL GetFactsStatus(ol_plugin, ol_facts_status*) OL_NOEXCEPT {
	return OL_ERR_UNAVAILABLE;
}

ol_result OL_CALL DeclareMustMatch(ol_plugin, const char*) OL_NOEXCEPT {
	return OL_ERR_UNSUPPORTED;
}

ol_result OL_CALL EnumMustMatch(ol_plugin, ol_must_match*, uint32_t, uint32_t*) OL_NOEXCEPT {
	return OL_ERR_UNSUPPORTED;
}

ol_result OL_CALL BuildManifest(ol_plugin, void*, size_t, size_t*) OL_NOEXCEPT {
	return OL_ERR_UNSUPPORTED;
}

ol_result OL_CALL GetEnvironmentHash(ol_plugin, uint8_t*) OL_NOEXCEPT {
	return OL_ERR_UNSUPPORTED;
}

ol_result OL_CALL GetGroupDigest(ol_plugin, uint32_t, uint8_t*) OL_NOEXCEPT {
	return OL_ERR_UNSUPPORTED;
}

ol_result OL_CALL GetServerPolicyBody(ol_plugin, void*, size_t, size_t* outSize) OL_NOEXCEPT {
	if (outSize != nullptr) *outSize = 0;
	return OL_ERR_NOT_FOUND;
}

ol_result OL_CALL GetLuaPolicy(ol_plugin, ol_lua_policy* out) OL_NOEXCEPT {
	ol_lua_policy policy {};
	policy.state = OL_LUA_POLICY_NONE;
	return WriteRecord(out, policy);
}

ol_result OL_CALL CheckLuaScript(ol_plugin self, const char* name, const char* sha256, const uint8_t*) OL_NOEXCEPT {
	return CheckScript(self, name, sha256);
}

ol_result OL_CALL GetEndpoint(ol_plugin, const char*, char*, size_t, size_t* outLength) OL_NOEXCEPT {
	if (outLength != nullptr) *outLength = 0;
	return OL_ERR_NOT_FOUND;
}

ol_net_api MakeOfflineNet() {
	ol_net_api t {};
	t.structSize          = OL_NET_API_V1_1_SIZE;
	t.version             = OL_NET_VERSION_1_1;
	t.openChannel         = OpenChannel;
	t.closeChannel        = CloseChannel;
	t.send                = Send;
	t.requestDirectJoin   = RequestDirectJoin;
	t.leave               = Leave;
	t.getJoinStatus       = GetJoinStatus;
	t.getHandshakeResult  = GetHandshakeResult;
	t.getServerPolicy     = GetServerPolicy;
	t.enumPolicyScripts   = EnumPolicyScripts;
	t.checkScript         = CheckScript;
	t.getWireProfile      = GetWireProfile;
	t.getFactsStatus      = GetFactsStatus;
	t.declareMustMatch    = DeclareMustMatch;
	t.enumMustMatch       = EnumMustMatch;
	t.buildManifest       = BuildManifest;
	t.getEnvironmentHash  = GetEnvironmentHash;
	t.getGroupDigest      = GetGroupDigest;
	t.getServerPolicyBody = GetServerPolicyBody;
	t.getLuaPolicy        = GetLuaPolicy;
	t.checkLuaScript      = CheckLuaScript;
	t.getEndpoint         = GetEndpoint;
	return t;
}

} // namespace

const ol_net_api& OfflineNetTable() noexcept {
	static const ol_net_api table = MakeOfflineNet();
	return table;
}

// Every service id the Open API assigns, served or not.
bool IsAssignedServiceId(uint32_t serviceId) noexcept {
	switch (serviceId) {
	case OL_SERVICE_CORE:
	case OL_SERVICE_HOOKS:
	case OL_SERVICE_UI:
	case OL_SERVICE_OVERLAY:
	case OL_SERVICE_INPUT:
	case OL_SERVICE_LOCALIZATION:
	case OL_SERVICE_DATA:
	case OL_SERVICE_WORLD:
	case OL_SERVICE_ITEM_ACTIONS:
	case OL_SERVICE_NET:
	case OL_SERVICE_GAMEPLAY:
	// 501..512: the gameplay area tables, whose headers cannot share a translation unit.
	case OL_SERVICE_GAMEPLAY + 1u:
	case OL_SERVICE_GAMEPLAY + 2u:
	case OL_SERVICE_GAMEPLAY + 3u:
	case OL_SERVICE_GAMEPLAY + 4u:
	case OL_SERVICE_GAMEPLAY + 5u:
	case OL_SERVICE_GAMEPLAY + 6u:
	case OL_SERVICE_GAMEPLAY + 7u:
	case OL_SERVICE_GAMEPLAY + 8u:
	case OL_SERVICE_GAMEPLAY + 9u:
	case OL_SERVICE_GAMEPLAY + 10u:
	case OL_SERVICE_GAMEPLAY + 11u:
	case OL_SERVICE_GAMEPLAY + 12u:
	case OL_SERVICE_RESEARCH:
	case OL_SERVICE_DEV_SESSION:
	case OL_SERVICE_UI_EXT:
	case OL_SERVICE_STASH_UI:
	case OL_SERVICE_STRINGS_UI:
	case OL_SERVICE_CHAT:
	case OL_SERVICE_WEBSOCKET:
	case OL_SERVICE_RENDER:
	case OL_SERVICE_AUDIO:
	case OL_SERVICE_CONTROLLER:
	case OL_SERVICE_WORLD_VIEW:
	case OL_SERVICE_AUTOMAP:
		return true;
	default:
		return false;
	}
}

OpenServices::OpenServices(const ol_core_api& core, uint32_t phase, LogFn log) : core_(&core), log_(std::move(log)) {
	uiExt_.SetPhase(phase);
	uiExt_.SetEvents(this);
	uiExt_.Install();
	render_audio::CoreBindings bindings;
	bindings.userData   = this;
	bindings.isUiThread = [](void* self) noexcept -> int32_t {
		const std::thread::id ui = static_cast<OpenServices*>(self)->renderAudioThread_.load();
		return ui == std::thread::id {} || ui == std::this_thread::get_id() ? 1 : 0;
	};
	bindings.postEvent = [](const ol_event* event, void* self) noexcept {
		static_cast<OpenServices*>(self)->FireHostEvent(ol_plugin {0}, event);
	};
	bindings.log = [](uint32_t level, const char* line, void* self) noexcept {
		const LogFn& sink = static_cast<OpenServices*>(self)->log_;
		if (!sink || line == nullptr) return;
		try {
			sink(level, line);
		} catch (...) {
		}
	};
	renderAudio_.setCoreBindings(bindings);
	devSessionTable_.structSize            = OL_DEV_SESSION_API_V1_SIZE;
	devSessionTable_.version               = OL_DEV_SESSION_VERSION;
	devSessionTable_.isInGame              = DevSessionIsInGame;
	devSessionTable_.isDebugModeEnabled    = DevSessionIsDebugModeEnabled;
	devSessionTable_.executeConsoleCommand = DevSessionExecuteConsoleCommand;
	devSessionTable_.getSessionPolicy      = DevSessionGetSessionPolicy;
	if (auto* registry = ServicesRegistry(); registry != nullptr) {
		std::lock_guard lock(registry->mutex);
		registry->instances.push_back(this);
	}
}

OpenServices::~OpenServices() {
	if (auto* registry = ServicesRegistry(); registry != nullptr) {
		try {
			std::lock_guard lock(registry->mutex);
			auto& instances = registry->instances;
			instances.erase(std::remove(instances.begin(), instances.end(), this), instances.end());
		} catch (...) {
		}
	}
	UnbindRenderAudio();
	uiExt_.Uninstall();
	if (api::OlSession* session = session_.load(std::memory_order_acquire); session != nullptr) {
		uiExt_.Unbind(); // waits out the host's calls, which may be running a plugin's
		session->onClosePlugin = nullptr;
		session->onPluginIdle  = nullptr;
	}
}

void OpenServices::Connect(api::OlSession& session) {
	session_.store(&session, std::memory_order_release);
	session.onClosePlugin = [this](ol_plugin plugin) {
		uiExt_.ClosePlugin(plugin);
		uiExt_.RemovePluginPages(plugin);
		overlay_.OnPluginUnload(plugin);
		renderAudio_.onPluginUnload(plugin);
	};
	session.onPluginIdle  = [this](ol_plugin plugin) {
		return uiExt_.PluginIdle(plugin) && overlay_.PluginIdle(plugin);
	};
	uiExt_.SetDrainedHook([&session] { session.NotifyDrained(); });
	overlay_.SetDrainedHook([&session] { session.NotifyDrained(); });
}

void OpenServices::SetPhase(uint32_t phase) noexcept {
	uiExt_.SetPhase(phase);
}

void OpenServices::BindUi(const ol_ui_backend* backend, void* userData, const UiThread& ui) {
	// Withdrawing the table keeps the thread: UI-ext and queued cleanup still need it.
	if (backend != nullptr) {
		ApplyUiThread(ui);
	}
	ui_.SetBackend(backend, userData);
	overlay_.SetBackend(backend, userData);
}

ol_result OpenServices::BindUiExt(const ol_ui_ext_backend* backend, void* userData, const UiThread& ui) noexcept {
	// The thread changes only once the backend bound before is gone: its teardown belongs to its own.
	return uiExt_.Bind(backend, userData, [this, &ui] { ApplyUiThread(ui); });
}

void OpenServices::ApplyUiThread(const UiThread& ui) {
	std::lock_guard lock(uiThreadMutex_);
	uiThread_ = ui;
	SetRenderAudioUiThread(ui.id);
	ui_.SetUiThread(ui.id, ui.post);
	overlay_.SetUiThread(ui.id, ui.post);
	uiExt_.SetUiThread(ui.id, ui.post);
}

void OpenServices::UpdateUiThreadId(std::thread::id thread) noexcept {
	SetRenderAudioUiThread(thread);
	try {
		std::lock_guard lock(uiThreadMutex_);
		// A service given a thread but no post would drop the cleanup other threads owe it.
		if (!uiThread_.post || uiThread_.id == thread) return;
		uiThread_.id = thread;
		ui_.SetUiThread(thread, uiThread_.post);
		overlay_.SetUiThread(thread, uiThread_.post);
		uiExt_.SetUiThread(thread, uiThread_.post);
	} catch (...) {
	}
}

void OpenServices::ClearUiThreadPost() noexcept {
	try {
		std::lock_guard lock(uiThreadMutex_);
		uiThread_.post = nullptr;
		uiExt_.SetUiThread(uiThread_.id, nullptr);
	} catch (...) {
	}
}

void OpenServices::SetUiExtConfig(std::unique_ptr<ui_ext::UiExtConfig> config) noexcept {
	uiExt_.SetConfig(config.get());
	uiExtConfig_ = std::move(config);
}

void OpenServices::SetUiExtOwnerNameResolver(std::function<std::string(uint64_t owner)> resolver) noexcept {
	uiExt_.SetOwnerNameResolver(std::move(resolver));
}

void OpenServices::raise(uint64_t target, const ol_event* event) noexcept {
	FireHostEvent(ol_plugin {target}, event);
}

void OpenServices::FireHostEvent(ol_plugin target, const ol_event* event) noexcept {
	api::OlSession* session = session_.load(std::memory_order_acquire);
	if (session == nullptr || event == nullptr || event->structSize < sizeof(ol_event)) return;
	// The core stamps the sequence, so the event is copied first.
	alignas(std::max_align_t) unsigned char copy[256];
	if (event->structSize > sizeof(copy)) return;
	std::memcpy(copy, event, event->structSize);
	auto* stamped     = reinterpret_cast<ol_event*>(copy);
	stamped->source   = ol_plugin {0};
	stamped->sequence = session->Events().NextSequence();
	try {
		if (OL_HANDLE_IS_NULL(target)) {
			session->Events().Fire(stamped);
		} else {
			session->Events().FireTo(target, *stamped);
		}
	} catch (...) {
	}
}

ol_result OpenServices::BindRenderAudio(const ol_render_audio_backend* backend, void* userData) noexcept {
	if (backend == nullptr) {
		UnbindRenderAudio();
		return OL_OK;
	}
	return renderAudio_.bindBackend(backend, userData);
}

void OpenServices::UnbindRenderAudio() noexcept {
	renderAudio_.setUserAspect(nullptr);
	renderAudio_.unbindBackend();
}

ol_result OpenServices::SetUserAspect(const ol_aspect_override* aspect) noexcept {
	return renderAudio_.setUserAspect(aspect);
}

void OpenServices::SetRenderAudioUiThread(std::thread::id thread) noexcept {
	if (thread != std::thread::id {} && renderAudioThread_.load() != thread) renderAudioThread_.store(thread);
}

void OpenServices::SetSessionPolicy(const ol_session_policy& policy) noexcept {
	const ol_session_policy normalized = NormalizeSessionPolicy(policy);
	std::lock_guard lock(devSessionMutex_);
	sessionPolicy_ = normalized;
}

ol_session_policy OpenServices::SessionPolicy() const noexcept {
	std::lock_guard lock(devSessionMutex_);
	return sessionPolicy_;
}

void OpenServices::SetDevSessionCallbacks(const DevSessionCallbacks& callbacks) noexcept {
	std::lock_guard lock(devSessionMutex_);
	devSessionCallbacks_ = callbacks;
}

bool OpenServices::IsUiThread() const noexcept {
	std::thread::id ui = renderAudioThread_.load();
	if (ui == std::thread::id {}) {
		try {
			std::lock_guard lock(uiThreadMutex_);
			ui = uiThread_.id;
		} catch (...) {
		}
	}
	return ui == std::thread::id {} || ui == std::this_thread::get_id();
}

bool OpenServices::OwnsPlugin(ol_plugin self) const noexcept {
	const api::OlSession* session = session_.load(std::memory_order_acquire);
	if (session == nullptr || OL_HANDLE_IS_NULL(self)) return false;
	try {
		const auto plugins = session->Plugins();
		for (const auto& r : plugins) {
			if (r.handle.value == self.value) return true;
		}
	} catch (...) {
	}
	return false;
}

ol_result OpenServices::SnapshotDevSession(ol_plugin self, ol_session_policy* outPolicy,
                                           DevSessionCallbacks* outCallbacks, bool* outIsUiThread) noexcept {
	if (OL_HANDLE_IS_NULL(self)) return OL_ERR_INVALID_ARG;
	auto* registry = ServicesRegistry();
	if (registry == nullptr) return OL_ERR_UNAVAILABLE;
	try {
		std::lock_guard regLock(registry->mutex);
		OpenServices* target = nullptr;
		for (OpenServices* candidate : registry->instances) {
			if (candidate->OwnsPlugin(self)) {
				target = candidate;
				break;
			}
		}
		if (target == nullptr) {
			if (registry->instances.empty()) return OL_ERR_UNAVAILABLE;
			if (registry->instances.size() != 1u) return OL_ERR_INVALID_ARG;
			target = registry->instances[0];
		}
		// Lock order: registry mutex -> devSessionMutex_, then release before uiThreadMutex_ via IsUiThread().
		if (outPolicy != nullptr || outCallbacks != nullptr) {
			std::lock_guard devLock(target->devSessionMutex_);
			if (outPolicy != nullptr) *outPolicy = target->sessionPolicy_;
			if (outCallbacks != nullptr) *outCallbacks = target->devSessionCallbacks_;
		}
		if (outIsUiThread != nullptr) {
			*outIsUiThread = target->IsUiThread();
		}
		return OL_OK;
	} catch (...) {
		return OL_ERR_UNAVAILABLE;
	}
}

ol_result OL_CALL OpenServices::DevSessionIsInGame(ol_plugin self, uint8_t* outInGame) OL_NOEXCEPT {
	if (outInGame == nullptr) return OL_ERR_INVALID_ARG;
	DevSessionCallbacks cb {};
	const ol_result rc = SnapshotDevSession(self, nullptr, &cb, nullptr);
	if (rc != OL_OK) return rc;
	const bool inGame = cb.isInGame != nullptr ? cb.isInGame(cb.userData) : false;
	*outInGame        = inGame ? 1u : 0u;
	return OL_OK;
}

ol_result OL_CALL OpenServices::DevSessionIsDebugModeEnabled(ol_plugin self, uint8_t* outEnabled) OL_NOEXCEPT {
	if (outEnabled == nullptr) return OL_ERR_INVALID_ARG;
	ol_session_policy policy {};
	DevSessionCallbacks cb {};
	const ol_result rc = SnapshotDevSession(self, &policy, &cb, nullptr);
	if (rc != OL_OK) return rc;
	if (policy.allowDevTools == 0u || (policy.policyFlags & OL_POLICY_ALLOW_DEBUG_MODE) == 0u) {
		*outEnabled = 0u;
		return OL_OK;
	}
	const bool enabled = cb.isDebugModeEnabled != nullptr ? cb.isDebugModeEnabled(cb.userData) : false;
	*outEnabled        = enabled ? 1u : 0u;
	return OL_OK;
}

ol_result OL_CALL OpenServices::DevSessionExecuteConsoleCommand(ol_plugin self, const char* command) OL_NOEXCEPT {
	ol_session_policy policy {};
	DevSessionCallbacks cb {};
	bool fallbackUiThread = false;
	const ol_result rc = SnapshotDevSession(self, &policy, &cb, &fallbackUiThread);
	if (rc != OL_OK) return rc;
	if (policy.allowDevTools == 0u || (policy.policyFlags & OL_POLICY_ALLOW_CONSOLE_EXEC) == 0u) {
		return OL_ERR_DENIED;
	}
	if (!IsValidConsoleCommand(command)) {
		return OL_ERR_INVALID_ARG;
	}
	const bool onUiThread = cb.isUiThread != nullptr ? cb.isUiThread(cb.userData) : fallbackUiThread;
	if (!onUiThread) {
		return OL_ERR_WRONG_THREAD;
	}
	if (cb.executeConsoleCommand == nullptr) {
		return OL_ERR_UNAVAILABLE;
	}
	return cb.executeConsoleCommand(cb.userData, command);
}

ol_result OL_CALL OpenServices::DevSessionGetSessionPolicy(ol_plugin self, ol_session_policy* outPolicy) OL_NOEXCEPT {
	if (outPolicy == nullptr) return OL_ERR_INVALID_ARG;
	ol_session_policy policy {};
	const ol_result rc = SnapshotDevSession(self, &policy, nullptr, nullptr);
	if (rc != OL_OK) return rc;
	return WriteRecord(outPolicy, policy);
}

ServiceTable OpenServices::Find(uint32_t serviceId) const noexcept {
	switch (serviceId) {
	case OL_SERVICE_CORE:
		return {core_, OL_API_VERSION};
	case OL_SERVICE_NET:
		return {&OfflineNetTable(), OL_NET_VERSION_1_1};
	case OL_SERVICE_DEV_SESSION:
		return {&devSessionTable_, OL_DEV_SESSION_VERSION};
	case OL_SERVICE_UI:
		return ui_.HasBackend() ? ServiceTable {ui_.Table(), OL_UI_VERSION} : ServiceTable {};
	case OL_SERVICE_OVERLAY:
		return {overlay_.Table(), OL_OVERLAY_VERSION};
	case OL_SERVICE_UI_EXT:
		return uiExt_.Bound() ? ServiceTable {uiExt_.Table(), OL_UI_EXT_VERSION} : ServiceTable {};
	case OL_SERVICE_RENDER:
		return renderAudio_.hasRenderCapability() ? ServiceTable {renderAudio_.renderTable(), OL_RENDER_VERSION} : ServiceTable {};
	case OL_SERVICE_AUDIO:
		return renderAudio_.hasAudioCapability() ? ServiceTable {renderAudio_.audioTable(), OL_AUDIO_VERSION} : ServiceTable {};
	default:
		return {};
	}
}

uint64_t OpenServices::Capabilities() const noexcept {
	uint64_t caps = OL_CAP_OVERLAY;
	if (ui_.HasBackend()) {
		caps |= OL_CAP_UI | OL_CAP_UI_THREAD;
	}
	if (uiExt_.Bound()) {
		caps |= OL_CAP_UI_EXT | OL_CAP_UI_THREAD;
	}
	if (renderAudio_.hasRenderCapability()) caps |= OL_CAP_RENDER;
	if (renderAudio_.hasAudioCapability()) caps |= OL_CAP_AUDIO;
	return caps;
}

void OpenServices::RunOverlayFrame(uint64_t frameIndex, int32_t viewportWidth, int32_t viewportHeight) {
	overlay_.RunFrame(frameIndex, viewportWidth, viewportHeight);
}

void OpenServices::SetOverlayCallbackGuard(frontend::v1::OverlayService::CallbackGuard guard,
                                           frontend::v1::OverlayService::FaultFn onFault) {
	overlay_.SetCallbackGuard(guard, std::move(onFault));
}

ol_result OpenServices::Query(uint32_t serviceId, uint32_t minVersion, const void** outTable) const noexcept {
	if (!IsAssignedServiceId(serviceId)) {
		return OL_ERR_NOT_FOUND;
	}
	const ServiceTable found = Find(serviceId);
	if (found.table == nullptr) {
		return OL_ERR_UNSUPPORTED;
	}
	if (OL_VERSION_MAJOR_OF(minVersion) != OL_VERSION_MAJOR_OF(found.version) || minVersion > found.version) {
		return OL_ERR_UNSUPPORTED_VERSION;
	}
	*outTable = found.table;
	return OL_OK;
}

void OpenServices::QuiescePlugin(ol_plugin plugin) noexcept {
	uiExt_.QuiescePlugin(plugin);
	overlay_.QuiescePlugin(plugin);
}

void OpenServices::RemovePlugin(ol_plugin plugin) noexcept {
	uiExt_.OnPluginUnload(plugin);
	overlay_.OnPluginUnload(plugin);
	ui_.OnPluginUnload(plugin);
	renderAudio_.onPluginUnload(plugin);
}

} // namespace openloader::core
