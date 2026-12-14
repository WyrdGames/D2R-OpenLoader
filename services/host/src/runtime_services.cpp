#include <openloader/runtime/detail/common.h>

#include <openloader/core/fault.h>

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <memory>

namespace openloader::runtime {

namespace {

std::mutex                       g_mutex;
std::unique_ptr<RuntimeServices> g_services;
std::atomic<RuntimeServices*>    g_active {nullptr};

}

RuntimeServices::RuntimeServices(core::Core& core) : core_(core), hooks_(&defaultHooks_) {}

RuntimeServices::~RuntimeServices() = default;

void RuntimeServices::SetGameHooks(GameHooks* hooks) noexcept {
	hooks_.store(hooks != nullptr ? hooks : &defaultHooks_);
}

GameHooks& RuntimeServices::Hooks() noexcept {
	return *hooks_.load();
}

void RuntimeServices::SetGameplayHooks(GameplayHooks* hooks) noexcept {
	gameplayHooks_.store(hooks, std::memory_order_release);
}

bool RuntimeServices::HasGameplayHooks() const noexcept {
	return gameplayHooks_.load(std::memory_order_acquire) != nullptr;
}

GameplaySnapshot RuntimeServices::ReadGameplay() noexcept {
	if (GameplayHooks* hooks = gameplayHooks_.load(std::memory_order_acquire)) {
		return hooks->ReadGameplay();
	}
	return Hooks().ReadGameplay();
}

void register_runtime_services(core::Core& core) {
	std::lock_guard lock(g_mutex);
	// Only one core is active at a time, so the previous services belong to a
	// core that is already gone. They are not detached from it.
	g_active.store(nullptr);
	g_services.reset();
	g_services = std::make_unique<RuntimeServices>(core);
	RuntimeServices& services = *g_services;
	g_active.store(&services);

	auto& registry = core.Services();
	registry.Register(services.lifecycle);
	registry.Register(services.resource);
	registry.Register(services.sharedEvent);
	registry.Register(services.thread);
	registry.Register(services.localization);
	registry.Register(services.communication);

	// The handle edges are the dependency source the core documents, so they
	// are installed when the host supplied none.
	if (core.Options().dependencies == nullptr) {
		core.SetDependencySource(&services.communication);
	}
}

RuntimeServices* ActiveRuntimeServices() noexcept {
	RuntimeServices* services = g_active.load();
	if (services == nullptr || &services->Core() != core::Core::Active()) {
		return nullptr;
	}
	return services;
}

namespace detail {

RuntimeServices* Services() noexcept {
	return ActiveRuntimeServices();
}

OwnerUse AcquireOwner(const D2RL::PluginContext* context, AcquirePolicy policy) noexcept {
	RuntimeServices* services = Services();
	if (services == nullptr || context == nullptr) {
		return {};
	}
	try {
		return services->Core().Owners().Acquire(context, policy);
	} catch (...) {
		return {};
	}
}

OwnerUse AcquirePublishedOwner(const OwnerKey& key) noexcept {
	RuntimeServices* services = Services();
	if (services == nullptr || key.context == nullptr) {
		return {};
	}
	try {
		OwnerUse use = services->Core().Owners().AcquirePublished(key.context);
		if (!use || use.Snapshot().key.generation != key.generation) {
			return {};
		}
		return use;
	} catch (...) {
		return {};
	}
}

std::string Format(const char* format, ...) {
	va_list args;
	va_start(args, format);
	va_list copy;
	va_copy(copy, args);
	const int length = std::vsnprintf(nullptr, 0, format, copy);
	va_end(copy);
	std::string text;
	if (length > 0) {
		text.resize(static_cast<size_t>(length) + 1);
		std::vsnprintf(text.data(), text.size(), format, args);
		text.resize(static_cast<size_t>(length));
	}
	va_end(args);
	return text;
}

void Log(core::LogLevel level, std::string_view message) noexcept {
	if (RuntimeServices* services = Services()) {
		services->Core().Log().Write(level, message);
	}
}

const char* PluginIdOf(const D2RL::PluginContext* context) noexcept {
	return context != nullptr && context->pluginId != nullptr ? context->pluginId : "unknown";
}

bool InvokeGuarded(Thunk thunk, void* arg, api::FaultCapture* fault) noexcept {
	__try {
		thunk(arg);
		return true;
	} __except (core::CaptureFault(GetExceptionInformation(), fault)) {
		return false;
	}
}

void ReportRuntimeFault(const D2RL::PluginContext* context, std::string_view detail, const api::FaultCapture* fault) noexcept {
	if (RuntimeServices* services = Services()) {
		services->Core().HandleRuntimeFault(context, detail, fault);
	}
}

}

}
