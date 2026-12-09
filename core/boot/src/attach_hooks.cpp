#include <openloader_boot/attach_hooks.hpp>
#include <openloader_boot/log_lines.hpp>
#include <openloader_boot/stats.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <utility>

namespace openloader::boot {

namespace {

using SiteFn = uint64_t(__cdecl*)(uint64_t, uint64_t, uint64_t, uint64_t);
constexpr size_t kSlots = Settings::kMaxHookSites;
constexpr const char* kOwnerName = "openloader-boot";

// One detour instance per slot: the engine gives each link its own `next`, the detour code cannot tell sites apart.
alignas(8) void* g_counterNext[kSlots] = {};
alignas(8) void* g_dialogNext[kSlots] = {};
std::array<std::atomic<uint64_t>, kSlots> g_dialogCount{};
std::array<std::string, kSlots> g_dialogSite;
internal::HostServices* g_dialogServices = nullptr;
uint64_t g_dialogResult = 0;

template <size_t I>
uint64_t __cdecl counterDetour(uint64_t a, uint64_t b, uint64_t c, uint64_t d) noexcept {
    sessionStats().hookHits.fetch_add(1, std::memory_order_relaxed);
    const auto next = reinterpret_cast<SiteFn>(*static_cast<void* volatile*>(&g_counterNext[I]));
    return next(a, b, c, d);
}

template <size_t I>
uint64_t __cdecl dialogDetour(uint64_t, uint64_t, uint64_t, uint64_t) noexcept {
    const uint64_t count = g_dialogCount[I].fetch_add(1, std::memory_order_relaxed) + 1;
    if (g_dialogServices != nullptr) {
        const lines::Line line = std::move(lines::Line(lines::kDialogSuppressed).kv("site", g_dialogSite[I]).kv("count", count));
        g_dialogServices->log(OL_LOG_WARN, lines::kSubsystemBoot, line.c_str());
    }
    return g_dialogResult;
}

template <size_t... I>
std::array<void*, sizeof...(I)> detourTable(std::index_sequence<I...>, bool dialog) {
    return {dialog ? reinterpret_cast<void*>(&dialogDetour<I>) : reinterpret_cast<void*>(&counterDetour<I>)...};
}

const char* statusName(internal::HookStatus status) noexcept {
    using internal::HookStatus;
    switch (status) {
        case HookStatus::Ok: return "ok";
        case HookStatus::InvalidArgument: return "invalid-argument";
        case HookStatus::UnknownSite: return "unknown-site";
        case HookStatus::ManifestRefused: return "manifest-refused";
        case HookStatus::ExclusiveHeld: return "exclusive-held";
        case HookStatus::SiteNotEmpty: return "site-not-empty";
        case HookStatus::ReplaceHeld: return "replace-held";
        case HookStatus::UnsupportedSite: return "unsupported-site";
        case HookStatus::OutOfMemory: return "out-of-memory";
        case HookStatus::NotFound: return "not-found";
        case HookStatus::Busy: return "busy";
        case HookStatus::OwnerInactive: return "owner-inactive";
    }
    return "unknown";
}

} // namespace

AttachHooks::Counts AttachHooks::install(internal::HookService& hooks, internal::HostServices& services,
                                         const Settings& settings) noexcept {
    Counts counts;
    try {
    links_.reserve(2 * kSlots);
    const auto counterTable = detourTable(std::make_index_sequence<kSlots>{}, false);
    const auto dialogTable = detourTable(std::make_index_sequence<kSlots>{}, true);

    const auto request = [&](const std::string& site, bool dialog, size_t slot) {
        internal::HookRequest hook;
        hook.site = site;
        hook.placement = dialog ? internal::HookPlacement::Replace : internal::HookPlacement::Before;
        hook.detour = dialog ? dialogTable[slot] : counterTable[slot];
        hook.next = dialog ? &g_dialogNext[slot] : &g_counterNext[slot];
        hook.owner = internal::kCoreOwner;
        hook.ownerName = kOwnerName;
        internal::HookLinkId id = 0;
        const internal::HookStatus status = hooks.install(hook, id);
        const char* kind = dialog ? "dialog" : "counter";
        if (status != internal::HookStatus::Ok) {
            ++counts.failed;
            const lines::Line line = std::move(lines::Line(lines::kAttachHookFailed).kv("site", site).kv("kind", kind).kv("status", statusName(status)));
            services.log(OL_LOG_ERROR, lines::kSubsystemBoot, line.c_str());
            return;
        }
        links_.push_back({id, dialog, site});
        (dialog ? counts.dialogs : counts.counters) += 1;
        dialogs_ += dialog ? 1u : 0u;
        const lines::Line line = std::move(lines::Line(lines::kAttachHook).kv("site", site).kv("kind", kind).kv("link", id));
        services.log(OL_LOG_INFO, lines::kSubsystemBoot, line.c_str());
    };

    for (size_t i = 0; i < settings.attachHooks.size() && i < kSlots; ++i) {
        request(settings.attachHooks[i], false, i);
    }
    if (settings.noDialogs) {
        g_dialogServices = &services;
        g_dialogResult = settings.dialogResult;
        for (size_t i = 0; i < settings.dialogSites.size() && i < kSlots; ++i) {
            g_dialogSite[i] = settings.dialogSites[i];
            g_dialogCount[i].store(0, std::memory_order_relaxed);
            request(settings.dialogSites[i], true, i);
        }
    }
    } catch (...) {
        ++counts.failed;
    }
    sessionStats().hooksInstalled.store(installed(), std::memory_order_relaxed);
    return counts;
}

void AttachHooks::remove(internal::HookService& hooks, internal::HostServices& services) noexcept {
    while (!links_.empty()) {
        const Link link = std::move(links_.back());
        links_.pop_back();
        try {
        const internal::HookStatus status = hooks.remove(link.id, std::chrono::seconds(2));
        if (status != internal::HookStatus::Ok) {
            const lines::Line line = std::move(lines::Line(lines::kAttachHookFailed).kv("site", link.site).kv("kind", "remove").kv("status", statusName(status)));
            services.log(OL_LOG_ERROR, lines::kSubsystemBoot, line.c_str());
        }
        } catch (...) {
        }
    }
    dialogs_ = 0;
    g_dialogServices = nullptr;
    sessionStats().hooksInstalled.store(0, std::memory_order_relaxed);
}

} // namespace openloader::boot
