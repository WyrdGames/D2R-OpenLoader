#include <openloader/patching/hook_service.h>

#include "internal.h"
#include "site_chain.h"

#include <chrono>
#include <string>

namespace openloader::patching {
namespace {

std::atomic<chain::SiteChains*> g_chains{nullptr};

bool NamedSiteProbe(const uint8_t* address) noexcept {
	chain::SiteChains* const chains = g_chains.load(std::memory_order_acquire);
	return chains != nullptr && chains->hasExclusive(reinterpret_cast<uintptr_t>(address));
}

class HookServiceImpl final : public internal::HookService {
public:
	HookServiceImpl(internal::ManifestStore& manifest, internal::HostServices& host, const std::atomic<bool>& attachPhase)
	    : manifest_(manifest), host_(host), attachPhase_(attachPhase), chains_(&HookServiceImpl::LogThunk, this) {
		g_chains.store(&chains_, std::memory_order_release);
		detail::SetNamedSiteExclusiveProbe(&NamedSiteProbe);
	}

	~HookServiceImpl() override {
		detail::SetNamedSiteExclusiveProbe(nullptr);
		g_chains.store(nullptr, std::memory_order_release);
	}

	internal::HookStatus install(const internal::HookRequest& request, internal::HookLinkId& outId) noexcept override {
		outId = 0;
		if (manifest_.state() != internal::ManifestState::Verified) return internal::HookStatus::ManifestRefused;
		internal::SiteInfo info;
		if (!manifest_.findSite(request.site, info)) return internal::HookStatus::UnknownSite;
		const chain::SiteTarget target{info.name, info.address, info.kind, info.rva, info.length};
		return chains_.install(target, request, outId);
	}

	internal::HookStatus remove(internal::HookLinkId id, std::chrono::milliseconds budget) noexcept override {
		return chains_.remove(id, std::chrono::steady_clock::now() + budget);
	}

	internal::HookStatus removeOwner(internal::OwnerToken owner, std::chrono::milliseconds budget) noexcept override {
		const internal::HookStatus status = chains_.removeOwner(owner, std::chrono::steady_clock::now() + budget);
		if (owner != internal::kCoreOwner) {
			OnOwnerQuiesce(owner);
			OnOwnerRemoveInlineHooks(owner);
		}
		return status;
	}

	size_t queryChain(std::string_view site, internal::HookLinkInfo* out, size_t capacity) const noexcept override {
		internal::SiteInfo info;
		if (!manifest_.findSite(site, info)) return 0;
		return chains_.queryChain(info.address, out, capacity);
	}

	bool attachPhaseOpen() const noexcept override { return attachPhase_.load(std::memory_order_acquire); }

private:
	static void LogThunk(void* user, LogLevel level, const char* message) noexcept {
		auto* self = static_cast<HookServiceImpl*>(user);
		const ol_log_level_t mapped = level == LogLevel::Error ? OL_LOG_ERROR : level == LogLevel::Warn ? OL_LOG_WARN : OL_LOG_INFO;
		self->host_.log(mapped, "hooks", message);
	}

	internal::ManifestStore&  manifest_;
	internal::HostServices&   host_;
	const std::atomic<bool>&  attachPhase_;
	chain::SiteChains         chains_;
};

}

std::unique_ptr<internal::HookService> CreateHookService(internal::ManifestStore& manifest, internal::HostServices& host,
                                                         const std::atomic<bool>& attachPhase) {
	return std::make_unique<HookServiceImpl>(manifest, host, attachPhase);
}

}
