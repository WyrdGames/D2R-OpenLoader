#include "site_chain.h"

#include "internal.h"
#include "memory.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace openloader::patching::chain {

using internal::HookLinkId;
using internal::HookStatus;
using internal::InFlightGate;
using internal::LinkRule;

struct SiteChains::Prepared {
	Site* site;
	Link* link;
};

namespace {

HookStatus FromEngine(hooks::Status status) noexcept {
	switch (status) {
	case hooks::Status::Ok: return HookStatus::Ok;
	case hooks::Status::MemoryAlloc: return HookStatus::OutOfMemory;
	default: return HookStatus::UnsupportedSite;
	}
}

void SetPluginNext(void** field, void* value) noexcept {
	if (field != nullptr) dispatch::StorePointer(field, value);
}

}

SiteChains::SiteChains(LogFn log, void* logUser) noexcept : log_(log), logUser_(logUser) {}

SiteChains::~SiteChains() {
	std::lock_guard patch(detail::PatchMutex());
	std::lock_guard lock(mutex_);
	auto            close = [this](std::unique_ptr<Site>& site) {
        for (auto& link : site->links) {
            link->gate->close();
            if (link->gate->inFlight() != 0) log(LogLevel::Error, "hook link still had calls in flight at session end");
            detail::EraseRange(link->range);
        }
        site->gate->close();
        if (!teardown(*site)) log(LogLevel::Error, "a hook site could not be restored at session end");
	};
	for (auto& [address, site] : active_) close(site);
	for (auto& site : closing_) close(site);
	for (auto& site : zombies_) close(site);
}

void SiteChains::log(LogLevel level, const char* message) const noexcept {
	if (log_ != nullptr) log_(logUser_, level, message);
}

SiteChains::Site* SiteChains::findActive(uintptr_t address) const {
	const auto it = active_.find(address);
	return it == active_.end() ? nullptr : it->second.get();
}

void SiteChains::rewire(Site& site) {
	std::vector<Link*> live;
	for (auto& link : site.links) {
		if (!link->bypassed) live.push_back(link.get());
	}
	for (size_t i = live.size(); i-- > 0;) {
		void* const next = i + 1 < live.size() ? static_cast<void*>(live[i + 1]->entry) : site.original;
		dispatch::StorePointer(&live[i]->record.next, next);
		SetPluginNext(live[i]->pluginNext, next);
	}
	dispatch::StorePointer(&site.head.detour, live.empty() ? site.original : static_cast<void*>(live.front()->entry));
}

bool SiteChains::teardown(Site& site) {
	if (site.kind == internal::SiteKind::Function) {
		const hooks::Status status = hooks::Remove(reinterpret_cast<void*>(site.address), site.engineLink);
		return status == hooks::Status::Ok || status == hooks::Status::NotCreated;
	}
	return memory::CompareExchangeSlot(reinterpret_cast<void*>(site.address), reinterpret_cast<uint64_t>(site.headEntry),
	                                   reinterpret_cast<uint64_t>(site.original));
}

HookStatus SiteChains::install(const SiteTarget& target, const internal::HookRequest& request, HookLinkId& outId) noexcept {
	try {
		outId = 0;
		if (request.detour == nullptr) return HookStatus::InvalidArgument;
		if (request.placement != internal::HookPlacement::Replace && request.next == nullptr) return HookStatus::InvalidArgument;
		if (static_cast<uint8_t>(request.placement) > static_cast<uint8_t>(internal::HookPlacement::Replace)) return HookStatus::InvalidArgument;

		std::lock_guard patch(detail::PatchMutex());
		std::lock_guard lock(mutex_);
		if (request.owner != internal::kCoreOwner && inactiveOwners_.count(request.owner) != 0) return HookStatus::OwnerInactive;

		Site* site = findActive(target.address);
		std::vector<LinkRule> rules;
		if (site != nullptr) {
			for (auto& existing : site->links) {
				if (!existing->bypassed) rules.push_back({existing->key.placement, existing->exclusive});
			}
		}
		else if (target.kind == internal::SiteKind::Function) {
			const hooks::HookInfo foreign = hooks::Query(reinterpret_cast<void*>(target.address));
			for (uint32_t i = 0; foreign.exists && i < foreign.linkCount; ++i) rules.push_back({internal::HookPlacement::Before, false});
		}
		const HookStatus admitted = internal::admitLink(rules, {request.placement, request.exclusive});
		if (admitted != HookStatus::Ok) return admitted;

		auto link        = std::make_unique<Link>();
		link->id         = nextId_;
		link->owner      = request.owner;
		link->ownerName  = request.ownerName.empty() ? std::string("core") : std::string(request.ownerName.substr(0, 63));
		link->key        = {request.placement, request.priority, nextSequence_};
		link->exclusive  = request.exclusive;
		link->pluginNext = request.next;
		link->gate       = std::make_unique<InFlightGate>();
		link->record.gate   = link->gate.get();
		link->record.detour = request.detour;
		link->entry      = arena_.MakeStub(&link->record);
		if (link->entry == nullptr) return HookStatus::OutOfMemory;
		std::unique_ptr<Site> fresh;
		if (site == nullptr) {
			fresh            = std::make_unique<Site>();
			fresh->address   = target.address;
			fresh->kind      = target.kind;
			fresh->gate      = std::make_unique<InFlightGate>();
			fresh->head.gate = fresh->gate.get();
			fresh->headEntry = arena_.MakeStub(&fresh->head);
			if (fresh->headEntry == nullptr) return HookStatus::OutOfMemory;
		}
		link->range = detail::RegisterRange(request.owner, link->ownerName.c_str(), target.rva, target.length, true,
		                                    site != nullptr ? site->headEntry : fresh->headEntry);
		if (link->range == 0) return HookStatus::OutOfMemory;

		if (site != nullptr) {
			link->site = site;
			link->record.next = site->original;
			SetPluginNext(link->pluginNext, site->original);
			const auto position = std::find_if(site->links.begin(), site->links.end(),
			                                   [&](const std::unique_ptr<Link>& other) { return internal::runsOuter(link->key, other->key); });
			Link* const raw = link.get();
			site->links.insert(position, std::move(link));
			rewire(*site);
			byId_[raw->id] = raw;
			outId = raw->id;
			++nextId_;
			++nextSequence_;
			return HookStatus::Ok;
		}

		link->site = fresh.get();
		Prepared prepared{fresh.get(), link.get()};
		const auto prepare = [](void* context, void* original) noexcept {
			auto* p = static_cast<Prepared*>(context);
			p->site->original = original;
			dispatch::StorePointer(&p->site->head.next, original);
			dispatch::StorePointer(&p->site->head.detour, p->link->entry);
			dispatch::StorePointer(&p->link->record.next, original);
			SetPluginNext(p->link->pluginNext, original);
		};

		HookStatus created = HookStatus::Ok;
		if (target.kind == internal::SiteKind::Function) {
			void* original = nullptr;
			created = FromEngine(hooks::CreateChained(reinterpret_cast<void*>(target.address), fresh->headEntry, &original, &fresh->engineLink,
			                                          prepare, &prepared));
		}
		else {
			uint64_t current = 0;
			if (!memory::ReadBytes(reinterpret_cast<void*>(target.address), &current, sizeof(current)) || current == 0) {
				created = HookStatus::UnsupportedSite;
			}
			else {
				prepare(&prepared, reinterpret_cast<void*>(current));
				if (!memory::CompareExchangeSlot(reinterpret_cast<void*>(target.address), current, reinterpret_cast<uint64_t>(fresh->headEntry))) {
					created = HookStatus::UnsupportedSite;
				}
			}
		}
		if (created != HookStatus::Ok) {
			SetPluginNext(request.next, nullptr);
			detail::EraseRange(link->range);
			return created;
		}
		Link* const raw = link.get();
		fresh->links.push_back(std::move(link));
		byId_[raw->id] = raw;
		active_[target.address] = std::move(fresh);
		outId = raw->id;
		++nextId_;
		++nextSequence_;
		return HookStatus::Ok;
	}
	catch (...) {
		return HookStatus::OutOfMemory;
	}
}

HookStatus SiteChains::remove(HookLinkId id, std::chrono::steady_clock::time_point deadline) noexcept {
	try {
		InFlightGate* linkGate = nullptr;
		{
			std::lock_guard lock(mutex_);
			const auto      found = byId_.find(id);
			if (found == byId_.end()) return HookStatus::NotFound;
			Link* const link = found->second;
			if (!link->bypassed) {
				link->gate->close();
				link->bypassed = true;
				rewire(*link->site);
			}
			linkGate = link->gate.get();
		}
		if (!linkGate->waitIdle(deadline)) return HookStatus::Busy;

		Site*         closingSite = nullptr;
		InFlightGate* siteGate    = nullptr;
		{
			std::lock_guard patch(detail::PatchMutex());
			std::lock_guard lock(mutex_);
			const auto      found = byId_.find(id);
			if (found == byId_.end()) return HookStatus::Ok;
			Link* const link = found->second;
			Site* const site = link->site;
			detail::EraseRange(link->range);
			byId_.erase(found);
			const auto owned = std::find_if(site->links.begin(), site->links.end(), [link](const std::unique_ptr<Link>& entry) { return entry.get() == link; });
			retiredLinks_.push_back(std::move(*owned));
			site->links.erase(owned);
			if (site->links.empty() && !site->removed) {
				site->removed = true;
				auto node     = active_.extract(site->address);
				closing_.push_back(std::move(node.mapped()));
				closingSite = site;
				siteGate    = site->gate.get();
			}
		}
		if (closingSite == nullptr) return HookStatus::Ok;

		siteGate->close();
		const bool idle = siteGate->waitIdle(deadline);
		std::lock_guard patch(detail::PatchMutex());
		std::lock_guard lock(mutex_);
		const auto      owned = std::find_if(closing_.begin(), closing_.end(), [closingSite](const std::unique_ptr<Site>& s) { return s.get() == closingSite; });
		if (owned == closing_.end()) return HookStatus::Ok;
		if (idle && teardown(*closingSite)) {
			retiredSites_.push_back(std::move(*owned));
		}
		else {
			log(LogLevel::Warn, "a hook site stays bypassed until session end: calls were still inside it");
			zombies_.push_back(std::move(*owned));
		}
		closing_.erase(owned);
		return HookStatus::Ok;
	}
	catch (...) {
		return HookStatus::OutOfMemory;
	}
}

HookStatus SiteChains::removeOwner(internal::OwnerToken owner, std::chrono::steady_clock::time_point deadline) noexcept {
	try {
		std::vector<HookLinkId> ids;
		{
			std::lock_guard lock(mutex_);
			if (owner != internal::kCoreOwner) inactiveOwners_.insert(owner);
			for (const auto& [id, link] : byId_) {
				if (link->owner == owner) ids.push_back(id);
			}
		}
		std::sort(ids.begin(), ids.end(), std::greater<>());
		HookStatus result = HookStatus::Ok;
		for (const HookLinkId id : ids) {
			const HookStatus status = remove(id, deadline);
			if (status != HookStatus::Ok && status != HookStatus::NotFound) result = status;
		}
		return result;
	}
	catch (...) {
		return HookStatus::OutOfMemory;
	}
}

size_t SiteChains::queryChain(uintptr_t address, internal::HookLinkInfo* out, size_t capacity) const noexcept {
	try {
		std::lock_guard lock(mutex_);
		const Site*     site = findActive(address);
		if (site == nullptr) return 0;
		size_t index = 0;
		for (const auto& link : site->links) {
			if (index < capacity && out != nullptr) {
				internal::HookLinkInfo& info = out[index];
				info                         = {};
				info.id                      = link->id;
				info.owner                   = link->owner;
				std::snprintf(info.ownerName.data(), info.ownerName.size(), "%s", link->ownerName.c_str());
				info.placement = link->key.placement;
				info.priority  = link->key.priority;
				info.exclusive = link->exclusive;
				info.bypassed  = link->bypassed;
				info.inFlight  = link->gate->inFlight();
			}
			++index;
		}
		return index;
	}
	catch (...) {
		return 0;
	}
}

bool SiteChains::hasExclusive(uintptr_t address) const noexcept {
	try {
		std::lock_guard lock(mutex_);
		const Site*     site = findActive(address);
		if (site == nullptr) return false;
		return std::any_of(site->links.begin(), site->links.end(), [](const std::unique_ptr<Link>& link) { return link->exclusive && !link->bypassed; });
	}
	catch (...) {
		return false;
	}
}

}
