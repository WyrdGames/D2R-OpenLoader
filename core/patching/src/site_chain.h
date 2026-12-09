#pragma once

#include "dispatch.h"
#include "hook_engine.h"

#include <openloader/patching/patching.h>
#include <openloader_internal/hook_service.h>

#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace openloader::patching::chain {

struct SiteTarget {
	std::string_view   name;
	uintptr_t          address = 0;
	internal::SiteKind kind    = internal::SiteKind::Function;
	uint32_t           rva     = 0;
	uint32_t           length  = 0;
};

using LogFn = void (*)(void* user, LogLevel level, const char* message) noexcept;

// Chains of manifest links per code address, over the inline hook engine or a pointer slot.
class SiteChains {
public:
	SiteChains(LogFn log, void* logUser) noexcept;
	~SiteChains();
	SiteChains(const SiteChains&)            = delete;
	SiteChains& operator=(const SiteChains&) = delete;

	internal::HookStatus install(const SiteTarget& target, const internal::HookRequest& request, internal::HookLinkId& outId) noexcept;
	internal::HookStatus remove(internal::HookLinkId id, std::chrono::steady_clock::time_point deadline) noexcept;
	internal::HookStatus removeOwner(internal::OwnerToken owner, std::chrono::steady_clock::time_point deadline) noexcept;
	size_t               queryChain(uintptr_t address, internal::HookLinkInfo* out, size_t capacity) const noexcept;
	bool                 hasExclusive(uintptr_t address) const noexcept;

private:
	struct Site;
	struct Link {
		internal::HookLinkId     id = 0;
		internal::OwnerToken     owner = internal::kCoreOwner;
		std::string              ownerName;
		internal::LinkOrderKey   key;
		bool                     exclusive = false;
		void**                   pluginNext = nullptr;
		std::unique_ptr<internal::InFlightGate> gate;
		dispatch::Record         record;
		uint8_t*                 entry = nullptr;
		bool                     bypassed = false;
		uint64_t                 range = 0;
		Site*                    site = nullptr;
	};
	struct Site {
		uintptr_t                      address = 0;
		internal::SiteKind             kind = internal::SiteKind::Function;
		std::unique_ptr<internal::InFlightGate> gate;
		dispatch::Record               head;
		uint8_t*                       headEntry = nullptr;
		void*                          original = nullptr;
		hooks::LinkId                  engineLink = 0;
		std::vector<std::unique_ptr<Link>> links;
		bool                           removed = false;
	};
	struct Prepared;

	Site* findActive(uintptr_t address) const;
	void  rewire(Site& site);
	bool  teardown(Site& site);
	void  log(LogLevel level, const char* message) const noexcept;

	LogFn  log_;
	void*  logUser_;
	mutable std::mutex                            mutex_;
	dispatch::StubArena                           arena_;
	std::map<uintptr_t, std::unique_ptr<Site>>    active_;
	std::vector<std::unique_ptr<Site>>            closing_;
	std::vector<std::unique_ptr<Site>>            zombies_;
	std::vector<std::unique_ptr<Site>>            retiredSites_;
	std::vector<std::unique_ptr<Link>>            retiredLinks_;
	std::unordered_map<internal::HookLinkId, Link*> byId_;
	std::set<internal::OwnerToken>                inactiveOwners_;
	internal::HookLinkId                          nextId_ = 1;
	uint64_t                                      nextSequence_ = 1;
};

}
