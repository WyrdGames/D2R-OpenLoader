#include <openloader_guards/guard_lane.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <string>
#include <utility>

namespace openloader::guards {

namespace {

using SiteFn = uint64_t(OL_CALL*)(uint64_t, uint64_t, uint64_t, uint64_t);
inline constexpr const char* kOwnerName = "openloader-guards";
inline constexpr const char* kSubsystem = "guards";

struct GuardSlot {
    GuardKind kind = GuardKind::NullArg;
    GuardPolicy policy = GuardPolicy::Log;
    uint32_t checkIndex = 0;
    uint64_t threshold = 0;
    uint64_t safeReturn = 0;
    uint32_t returnBits = 32;
    bool abortAllowed = true; // false while no_dialogs is on: Abort logs at ERROR and returns the safe value
    std::string site;
    std::atomic<uint64_t> fireCount{0};
};

alignas(8) void* g_guardNext[kMaxGuardSlots] = {};
std::array<GuardSlot, kMaxGuardSlots> g_slots;
internal::HostServices* g_services = nullptr;

uint64_t argByIndex(uint32_t index, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) noexcept {
    switch (index) {
        case 0: return a0;
        case 1: return a1;
        case 2: return a2;
        default: return a3;
    }
}

bool abortDowngraded(const GuardSlot& slot) noexcept {
    return slot.policy == GuardPolicy::Abort && !slot.abortAllowed;
}

std::string guardLogLine(const char* token, const GuardSlot& slot, uint64_t count) {
    std::string line = std::string(token) + " site=" + slot.site +
                       " kind=" + guardKindName(slot.kind) +
                       " policy=" + guardPolicyName(slot.policy) +
                       " count=" + std::to_string(count);
    if (abortDowngraded(slot)) {
        line += " action=log no_dialogs=1";
    }
    return line;
}

bool returnIsNegative(uint64_t result, uint32_t bits) noexcept {
    if (bits == 32) {
        return static_cast<int32_t>(static_cast<uint32_t>(result)) < 0;
    }
    return static_cast<int64_t>(result) < 0;
}

void firePolicy(GuardSlot& slot) noexcept {
    const uint64_t count = slot.fireCount.fetch_add(1, std::memory_order_relaxed) + 1;
    if (slot.policy == GuardPolicy::Ignore) {
        return;
    }
    if (g_services != nullptr) {
        const auto level = slot.policy == GuardPolicy::Abort ? OL_LOG_ERROR : OL_LOG_WARN;
        try {
            const std::string msg = guardLogLine("OL-GUARD", slot, count);
            g_services->log(level, kSubsystem, msg.c_str());
        } catch (...) {
            g_services->log(level, kSubsystem, "OL-GUARD fire");
        }
    }
    if (slot.policy == GuardPolicy::Abort && slot.abortAllowed) {
        std::abort();
    }
}

template <size_t I>
uint64_t OL_CALL guardDetour(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) noexcept {
    GuardSlot& slot = g_slots[I];

    // Pre-call checks (arg validation)
    switch (slot.kind) {
        case GuardKind::NullArg:
            if (argByIndex(slot.checkIndex, a0, a1, a2, a3) == 0) {
                firePolicy(slot);
                return slot.safeReturn;
            }
            break;
        case GuardKind::RangeArg:
            if (argByIndex(slot.checkIndex, a0, a1, a2, a3) > slot.threshold) {
                firePolicy(slot);
                return slot.safeReturn;
            }
            break;
        default:
            break;
    }

    // Call original
    const auto next = reinterpret_cast<SiteFn>(*static_cast<void* volatile*>(&g_guardNext[I]));
    const uint64_t result = next(a0, a1, a2, a3);

    // Post-call checks (return value validation)
    switch (slot.kind) {
        case GuardKind::NullReturn:
            if (result == 0) {
                firePolicy(slot);
                return slot.safeReturn;
            }
            break;
        case GuardKind::FailReturn:
            if (returnIsNegative(result, slot.returnBits)) {
                firePolicy(slot);
                return slot.safeReturn;
            }
            break;
        default:
            break;
    }

    return result;
}

template <size_t... I>
std::array<void*, sizeof...(I)> detourTable(std::index_sequence<I...>) {
    return {reinterpret_cast<void*>(&guardDetour<I>)...};
}

const char* hookStatusName(internal::HookStatus status) noexcept {
    switch (status) {
        case internal::HookStatus::Ok: return "ok";
        case internal::HookStatus::InvalidArgument: return "invalid-argument";
        case internal::HookStatus::UnknownSite: return "unknown-site";
        case internal::HookStatus::ManifestRefused: return "manifest-refused";
        case internal::HookStatus::ExclusiveHeld: return "exclusive-held";
        case internal::HookStatus::SiteNotEmpty: return "site-not-empty";
        case internal::HookStatus::ReplaceHeld: return "replace-held";
        case internal::HookStatus::UnsupportedSite: return "unsupported-site";
        case internal::HookStatus::OutOfMemory: return "out-of-memory";
        case internal::HookStatus::NotFound: return "not-found";
        case internal::HookStatus::Busy: return "busy";
        case internal::HookStatus::OwnerInactive: return "owner-inactive";
    }
    return "unknown";
}

} // namespace

GuardLane::Counts GuardLane::install(internal::HookService& hooks, internal::HostServices& services,
                                     const GuardSettings& settings) noexcept {
    Counts counts;
    if (!settings.enable || settings.guards.empty()) {
        return counts;
    }
    try {
        links_.reserve(settings.guards.size());
        const auto table = detourTable(std::make_index_sequence<kMaxGuardSlots>{});
        g_services = &services;
        for (GuardSlot& slot : g_slots) {
            slot.fireCount.store(0, std::memory_order_relaxed); // totalFired() covers this install only
        }

        for (size_t i = 0; i < settings.guards.size() && i < kMaxGuardSlots; ++i) {
            const GuardDesc& desc = settings.guards[i];

            g_slots[i].kind = desc.kind;
            g_slots[i].policy = desc.policy;
            g_slots[i].checkIndex = desc.checkIndex;
            g_slots[i].threshold = desc.threshold;
            g_slots[i].safeReturn = desc.safeReturn;
            g_slots[i].returnBits = desc.returnBits == 64 ? 64u : 32u;
            g_slots[i].abortAllowed = !settings.noDialogs;
            g_slots[i].site = desc.site;
            g_slots[i].fireCount.store(0, std::memory_order_relaxed);

            internal::HookRequest hook;
            hook.site = desc.site;
            hook.placement = internal::HookPlacement::Replace;
            hook.priority = -1000; // outermost: guards run before plugins
            hook.detour = table[i];
            hook.next = &g_guardNext[i];
            hook.owner = internal::kCoreOwner;
            hook.ownerName = kOwnerName;

            internal::HookLinkId id = 0;
            const internal::HookStatus status = hooks.install(hook, id);
            if (status != internal::HookStatus::Ok) {
                ++counts.failed;
                try {
                    const std::string msg = "OL-GUARD-FAILED site=" + desc.site +
                                            " status=" + hookStatusName(status);
                    services.log(OL_LOG_ERROR, kSubsystem, msg.c_str());
                } catch (...) {}
                continue;
            }
            links_.push_back({id, desc.site});
            ++counts.installed;

            try {
                const std::string msg = "OL-GUARD-INSTALLED site=" + desc.site +
                                        " kind=" + guardKindName(desc.kind) +
                                        " policy=" + guardPolicyName(desc.policy) +
                                        (abortDowngraded(g_slots[i]) ? " action=log no_dialogs=1" : "") +
                                        " link=" + std::to_string(id);
                services.log(OL_LOG_INFO, kSubsystem, msg.c_str());
            } catch (...) {}
        }
    } catch (...) {
        ++counts.failed;
    }
    return counts;
}

void GuardLane::remove(internal::HookService& hooks, internal::HostServices& services) noexcept {
    while (!links_.empty()) {
        const Link link = std::move(links_.back());
        links_.pop_back();
        try {
            const internal::HookStatus status = hooks.remove(link.id, std::chrono::seconds(2));
            if (status != internal::HookStatus::Ok) {
                const std::string msg = "OL-GUARD-FAILED site=" + link.site +
                                        " kind=remove status=" + hookStatusName(status);
                services.log(OL_LOG_ERROR, kSubsystem, msg.c_str());
            }
        } catch (...) {}
    }
    g_services = nullptr;
}

uint64_t GuardLane::totalFired() const noexcept {
    uint64_t total = 0;
    for (size_t i = 0; i < kMaxGuardSlots; ++i) {
        total += g_slots[i].fireCount.load(std::memory_order_relaxed);
    }
    return total;
}

} // namespace openloader::guards
