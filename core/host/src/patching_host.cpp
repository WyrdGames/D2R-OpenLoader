#include <openloader/core/patching_host.h>

#include <D2RLPlugin/diagnostics.h>
#include <D2RLPlugin/mutations.h>

#include <new>

namespace openloader::core {

namespace {

LogLevel ToCoreLevel(patching::LogLevel level) noexcept {
	switch (level) {
	case patching::LogLevel::Error:
		return LogLevel::Error;
	case patching::LogLevel::Warn:
		return LogLevel::Warn;
	default:
		return LogLevel::Info;
	}
}

}

PatchingHost::PatchingHost(Core& core, const patching::EngineOptions& options)
	: core_(core),
	  mutation_(D2RL::ServiceId::Mutation, D2RL::MutationService::AbiVersion, &patching::MutationServiceTable()),
	  diagnostics_(D2RL::ServiceId::Diagnostics, D2RL::DiagnosticsService::AbiVersion, &patching::DiagnosticsServiceTable()) {
	patching::Initialize(this, options);
	engine_.apiSize = D2RL::PluginApiSize;
	patching::FillPluginApi(engine_);
}

PatchingHost::~PatchingHost() {
	Detach();
	patching::Shutdown();
	patching::Initialize(nullptr);
}

void PatchingHost::Attach() {
	if (attached_) {
		return;
	}
	core_.Owners().AddHook(this);
	core_.Services().Register(mutation_);
	core_.Services().Register(diagnostics_);
	attached_ = true;
}

void PatchingHost::Detach() {
	if (!attached_) {
		return;
	}
	for (TableProvider* provider : {&mutation_, &diagnostics_}) {
		if (core_.Services().Find(provider->Id()) == provider) {
			core_.Services().Reset(provider->Id());
		}
	}
	core_.Owners().RemoveHook(this);
	attached_ = false;
}

bool PatchingHost::Describe(const OwnerKey& key, const D2RL::PluginContext* context, patching::OwnerInfo& owner) noexcept {
	try {
		owner            = {};
		owner.id         = EngineOwner(key);
		owner.generation = key.generation;
		// The runtime outlives its owner record: it is forgotten only after
		// FinishPluginServiceTeardown. The engine copies the id string.
		if (const auto runtime = core_.ResolveRuntime(context)) {
			owner.pluginId    = runtime->id.c_str();
			owner.nativeHooks = D2RL::HasFlag(runtime->flags, D2RL::PluginFlags::NativeHooks);
		}
		return true;
	} catch (...) {
		return false;
	}
}

bool PatchingHost::FindOwner(const D2RL::PluginContext* context, patching::OwnerInfo& owner) noexcept {
	try {
		const auto snapshot = core_.Owners().Find(context);
		return snapshot && Describe(snapshot->key, context, owner);
	} catch (...) {
		return false;
	}
}

bool PatchingHost::AcquireOwnerUse(const D2RL::PluginContext* context, patching::OwnerInfo& owner, uintptr_t& use) noexcept {
	try {
		OwnerUse acquired = core_.Owners().Acquire(context, AcquirePolicy::Active);
		if (!acquired || !Describe(acquired.Snapshot().key, context, owner)) {
			return false;
		}
		use = reinterpret_cast<uintptr_t>(new OwnerUse(std::move(acquired)));
		return true;
	} catch (...) {
		return false;
	}
}

void PatchingHost::ReleaseOwnerUse(uintptr_t use) noexcept {
	delete reinterpret_cast<OwnerUse*>(use);
}

void PatchingHost::Log(const D2RL::PluginContext* context, patching::LogLevel level, const char* message) noexcept {
	if (message == nullptr) {
		return;
	}
	try {
		if (const auto runtime = context != nullptr ? core_.ResolveRuntime(context) : nullptr) {
			core_.PluginLog(*runtime, ToCoreLevel(level), message);
		} else {
			core_.Log().Write(ToCoreLevel(level), message);
		}
	} catch (...) {
	}
}

uintptr_t PatchingHost::GameImageBase() noexcept {
	return core_.GameImageBase();
}

bool PatchingHost::PatchBytes(const OwnerKey& owner, uint64_t rva, const void* expected, uint32_t expectedSize, const void* bytes,
                              uint32_t size) noexcept {
	return engine_.patchBytes(owner.context, rva, expected, expectedSize, bytes, size);
}

bool PatchingHost::PatchFill(const OwnerKey& owner, uint64_t rva, const void* expected, uint32_t expectedSize, uint8_t value,
                             uint32_t size) noexcept {
	return engine_.patchFill(owner.context, rva, expected, expectedSize, value, size);
}

bool PatchingHost::PatchWrite(const OwnerKey& owner, uint64_t rva, const void* expected, uint32_t expectedSize, uint64_t value,
                              uint32_t size) noexcept {
	return engine_.patchWrite(owner.context, rva, expected, expectedSize, value, size);
}

bool PatchingHost::PatchRel32(const OwnerKey& owner, uint64_t rva, const void* expected, uint32_t expectedSize, uint64_t targetRva,
                              uint32_t size, D2RL::Rel32PatchKind kind) noexcept {
	return engine_.patchRel32(owner.context, rva, expected, expectedSize, targetRva, size, kind);
}

bool PatchingHost::CheckExpectedBytes(const OwnerKey& owner, uint64_t rva, const void* expected, uint32_t expectedSize) noexcept {
	return engine_.checkExpectedBytes(owner.context, rva, expected, expectedSize);
}

bool PatchingHost::InstallInlineHook(const OwnerKey& owner, const D2RL::InlineHookRegistration& hook) noexcept {
	return engine_.installInlineHook(owner.context, &hook);
}

void PatchingHost::RemoveOwnerInlineHooks(const OwnerKey& owner) noexcept {
	try {
		patching::OnOwnerRemoveInlineHooks(EngineOwner(owner));
	} catch (...) {
	}
}

void PatchingHost::QuiesceOwner(const OwnerKey& owner) noexcept {
	try {
		patching::OnOwnerQuiesce(EngineOwner(owner));
	} catch (...) {
	}
}

void PatchingHost::FinalizeOwner(const OwnerKey& owner) noexcept {
	try {
		// The engine forgets the owner's hook list at finalize. On a failed
		// load the core finalizes before RemovePluginInlineHooks, so hooks
		// still installed here are removed first; after a regular unload the
		// list is already empty.
		patching::OnOwnerRemoveInlineHooks(EngineOwner(owner));
		patching::OnOwnerFinalize(EngineOwner(owner));
	} catch (...) {
	}
}

}
