#include <openloader/patching/hook_service.h>

#include "internal.h"

#include <map>
#include <mutex>
#include <string>

namespace openloader::patching {

struct PatchingServices::Impl final : HostBridge {
	Impl(internal::HostServices& hostServices, const internal::AttachSnapshot& snapshot) : host(hostServices), attach(snapshot) {}

	bool FindOwner(const D2RL::PluginContext* context, OwnerInfo& owner) noexcept override {
		internal::OwnerRef ref;
		if (resolver == nullptr || !resolver->find(context, ref)) return false;
		Fill(ref, owner);
		return true;
	}

	bool AcquireOwnerUse(const D2RL::PluginContext* context, OwnerInfo& owner, uintptr_t& use) noexcept override {
		internal::OwnerRef ref;
		if (resolver == nullptr || !resolver->acquireUse(context, ref, use)) return false;
		Fill(ref, owner);
		return true;
	}

	void ReleaseOwnerUse(uintptr_t use) noexcept override {
		if (resolver != nullptr) resolver->releaseUse(use);
	}

	void Log(const D2RL::PluginContext*, LogLevel level, const char* message) noexcept override { host.log(Map(level), "patching", message); }
	void LogCore(LogLevel level, const char* message) noexcept override { host.log(Map(level), "core", message); }

	uintptr_t GameImageBase() noexcept override { return attach.moduleBase; }
	uint32_t  GameImageSize() noexcept override { return attach.moduleSize > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(attach.moduleSize); }

	static ol_log_level_t Map(LogLevel level) noexcept { return level == LogLevel::Error ? OL_LOG_ERROR : level == LogLevel::Warn ? OL_LOG_WARN : OL_LOG_INFO; }

	void Fill(const internal::OwnerRef& ref, OwnerInfo& owner) noexcept {
		owner.id          = ref.token;
		owner.generation  = ref.token;
		owner.nativeHooks = ref.nativeHooks;
		owner.pluginId    = PluginId(ref);
	}

	// OwnerInfo wants a NUL-terminated string that outlives the call.
	const char* PluginId(const internal::OwnerRef& ref) noexcept {
		try {
			std::lock_guard lock(mutex);
			auto            found = ids.find(ref.token);
			if (found == ids.end()) found = ids.emplace(ref.token, std::string(ref.pluginId)).first;
			return found->second.c_str();
		}
		catch (...) {
			return nullptr;
		}
	}

	internal::HostServices&                host;
	const internal::AttachSnapshot&        attach;
	internal::OwnerResolver*               resolver  = nullptr;
	internal::compat::ServiceTableRegistrar* registrar = nullptr;
	bool                                   initialized = false;
	std::mutex                             mutex;
	std::map<internal::OwnerToken, std::string> ids;
};

PatchingServices::PatchingServices(internal::HostServices& host, const internal::AttachSnapshot& attach)
    : impl_(std::make_unique<Impl>(host, attach)) {}

PatchingServices::~PatchingServices() = default;

bool PatchingServices::Link(internal::OwnerResolver& owners, internal::compat::ServiceTableRegistrar& registrar) noexcept {
	impl_->resolver  = &owners;
	impl_->registrar = &registrar;
	Initialize(impl_.get());
	impl_->initialized = true;
	const bool diagnostics = registrar.registerTable(static_cast<uint32_t>(internal::compat::ServiceId::Diagnostics),
	                                                 D2RL::DiagnosticsService::AbiVersion, &DiagnosticsServiceTable());
	const bool mutation    = registrar.registerTable(static_cast<uint32_t>(internal::compat::ServiceId::Mutation),
	                                                 D2RL::MutationService::AbiVersion, &MutationServiceTable());
	if (!diagnostics || !mutation) {
		Unlink();
		return false;
	}
	return true;
}

void PatchingServices::Unlink() noexcept {
	if (impl_->registrar != nullptr) {
		impl_->registrar->unregisterTable(static_cast<uint32_t>(internal::compat::ServiceId::Diagnostics));
		impl_->registrar->unregisterTable(static_cast<uint32_t>(internal::compat::ServiceId::Mutation));
		impl_->registrar = nullptr;
	}
}

void PatchingServices::Shutdown() noexcept {
	if (!impl_->initialized) return;
	try {
		::openloader::patching::Shutdown();
	}
	catch (...) {
	}
	Initialize(nullptr);
	impl_->initialized = false;
}

}
