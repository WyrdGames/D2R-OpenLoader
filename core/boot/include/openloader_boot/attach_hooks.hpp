#pragma once

#include <openloader_boot/settings.hpp>
#include <openloader_internal/hook_service.h>

#include <string>
#include <vector>

namespace openloader::boot {

// The links the boot lane installs while the attach phase is open, so the host starts its game with
// them in place: diagnostic counter links ([boot] attach_hooks) and, while no_dialogs is on, a Replace
// link on each dialog site ([boot] dialog_sites) that returns [boot] dialog_result and never calls the
// original. Both detours forward four integer arguments: they suit sites that take at most four
// integer or pointer arguments (the fakegame sites do).
class AttachHooks {
public:
    struct Counts {
        uint32_t counters = 0;
        uint32_t dialogs = 0;
        uint32_t failed = 0;
    };

    Counts install(internal::HookService& hooks, internal::HostServices& services, const Settings& settings) noexcept;
    // Reverse install order; idempotent.
    void remove(internal::HookService& hooks, internal::HostServices& services) noexcept;

    [[nodiscard]] uint32_t installed() const noexcept { return static_cast<uint32_t>(links_.size()); }
    [[nodiscard]] uint32_t installedDialogs() const noexcept { return dialogs_; }

private:
    struct Link {
        internal::HookLinkId id = 0;
        bool dialog = false;
        std::string site;
    };
    std::vector<Link> links_;
    uint32_t dialogs_ = 0;
};

} // namespace openloader::boot
