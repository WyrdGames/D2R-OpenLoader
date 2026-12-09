#include <openloader/frontend/common.h>

namespace openloader::frontend {

ProviderBase::~ProviderBase() {
	Detach();
}

bool ProviderBase::AttachTo(core::Core& core) {
	// A new core can reuse a destroyed core's address, so always register.
	Detach();
	core_ = &core;
	OnAttach();
	if (!core.Services().Register(*this)) {
		OnDetach();
		core_ = nullptr;
		return false;
	}
	return true;
}

void ProviderBase::Detach() {
	if (core_ == nullptr) {
		return;
	}
	// The bound core may already be gone; only the active core is touched.
	if (core_ == core::Core::Active() && core_->Services().Find(Id()) == this) {
		core_->Services().Reset(Id());
	}
	OnDetach();
	core_ = nullptr;
}

core::OwnerUse ProviderBase::AcquireOwner(const D2RL::PluginContext* context, core::AcquirePolicy policy) const {
	if (core_ == nullptr || context == nullptr) {
		return {};
	}
	return core_->Owners().Acquire(context, policy);
}

core::OwnerUse ProviderBase::AcquireOwner(const core::OwnerKey& key, core::AcquirePolicy policy) const {
	if (core_ == nullptr || key.context == nullptr) {
		return {};
	}
	return core_->Owners().Acquire(key, policy);
}

void ProviderBase::Log(core::LogLevel level, std::string_view message) const noexcept {
	if (core_ != nullptr) {
		core_->Log().Write(level, message);
	}
}

bool HasPluginId(const D2RL::PluginContext* context) noexcept {
	return context != nullptr && context->pluginId != nullptr && context->pluginId[0] != '\0';
}

}
