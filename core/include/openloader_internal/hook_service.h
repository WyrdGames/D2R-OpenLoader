#pragma once

// One manifest-driven hook service for OpenLoaderCore.dll.
//
// This header joins the schema-v2 manifest (manifests/schema/, written by
// tools/scanner and by the private side) with the chained hook engine in
// core/patching. It replaces the Wave 0 kit stack (core/runtime hook.cpp +
// manifest.cpp, schema 1 `[[sites]]` + `hook = true`): after M-L2 there is one
// manifest reader (ManifestStore) and one hook engine (HookService over
// core/patching). ABI 4 address-based hooks (installInlineHook and the
// chained-hook extension) keep their entry points but run on the same engine,
// so named-site links and ABI 4 links at one address form one chain.
//
// Gap IDs: [LH-01] several links per site, priority, call-through, removal;
// [LH-02] before/after/replace, exclusive; [LH-03] per-link owner + chain
// query; [LH-13] in-flight tracking, unload waits; [LH-22] image identity.
//
// Manifest rules (docs/design/manifest-schema.md):
//  - The host's manifestPath is a section file or a directory of section files
//    (*.toml, non-recursive, merged in byte order of file name). Each file is
//    one section named by its stem. Host manifest buffers, when supplied, are the sections instead.
//  - Every section carries the same [image] key (== host imageKey) and, when
//    present, the same [image] sha256 (== host imageHash).
//  - Each [[entry]]: name, side, kind, rva, length, optional mask, sha256.
//    Verify = take `length` bytes at moduleBase + rva (inside moduleSize), AND
//    each with its mask byte (ff keep / 00 zero), SHA-256, compare.
//  - Any parse error, duplicate name, identity mismatch, out-of-bounds entry or
//    hash mismatch refuses the WHOLE manifest: zero hooks, one ERROR line per
//    failing entry, Capability::Manifest = Refused. Attach still succeeds.
//  - Hash-only: no raw bytes in a manifest, ever. PE headers are not consulted.

#include <openloader_internal/registry.h>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <string_view>

namespace openloader::internal {

// ---- Manifest data model ---------------------------------------------------

inline constexpr uint32_t kManifestSchemaVersion = 2;
inline constexpr uint32_t kEntryLengthMax = 4096;
inline constexpr uint32_t kFunctionMinUnmasked = 8; // matches tools/scanner
inline constexpr uint32_t kSlotLength = 8;          // x64 pointer slot

enum class ImageSide : uint8_t { Client = 0, Fakegame = 1 };

enum class SiteKind : uint8_t {
    Function = 0,    // inline hook at a function entry
    IatSlot = 1,     // an import address table slot
    PointerSlot = 2, // a function-pointer table slot
};

[[nodiscard]] constexpr bool parseSide(std::string_view text, ImageSide& out) noexcept {
    if (text == "client") { out = ImageSide::Client; return true; }
    if (text == "fakegame") { out = ImageSide::Fakegame; return true; }
    return false;
}

[[nodiscard]] constexpr bool parseKind(std::string_view text, SiteKind& out) noexcept {
    if (text == "function") { out = SiteKind::Function; return true; }
    if (text == "iat_slot") { out = SiteKind::IatSlot; return true; }
    if (text == "pointer_slot") { out = SiteKind::PointerSlot; return true; }
    return false;
}

// Entry names: 1..64 of [A-Za-z0-9_.-] (as tools/scanner). Names are unique
// across the merged manifest and are the hook point names plugins use.
[[nodiscard]] constexpr bool isValidEntryName(std::string_view name) noexcept {
    if (name.empty() || name.size() > 64) return false;
    for (const char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                        c == '_' || c == '.' || c == '-';
        if (!ok) return false;
    }
    return true;
}

// Section names (file stems): [a-z][a-z0-9_]{0,31}.
[[nodiscard]] constexpr bool isValidSectionName(std::string_view name) noexcept {
    if (name.empty() || name.size() > 32 || !(name[0] >= 'a' && name[0] <= 'z')) return false;
    for (const char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
        if (!ok) return false;
    }
    return true;
}

[[nodiscard]] constexpr int hexNibble(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1; // upper case is not accepted
}

// Parses a mask of exactly 2*length lowercase hex digits whose bytes are all
// 00 or ff into `out` (size >= length). Empty text = no mask (all ff).
// Returns the number of kept (ff) bytes, or -1 when malformed.
[[nodiscard]] constexpr int64_t parseMask(std::string_view text, uint32_t length, std::span<uint8_t> out) noexcept {
    if (length == 0 || length > kEntryLengthMax || out.size() < length) return -1;
    if (text.empty()) {
        for (uint32_t i = 0; i < length; ++i) out[i] = 0xFF;
        return length;
    }
    if (text.size() != static_cast<size_t>(length) * 2u) return -1;
    int64_t kept = 0;
    for (uint32_t i = 0; i < length; ++i) {
        const int hi = hexNibble(text[2u * i]);
        const int lo = hexNibble(text[2u * i + 1u]);
        if (hi < 0 || lo < 0) return -1;
        const int value = hi * 16 + lo;
        if (value != 0x00 && value != 0xFF) return -1;
        out[i] = static_cast<uint8_t>(value);
        kept += value == 0xFF ? 1 : 0;
    }
    return kept;
}

// The bytes that are hashed: image bytes AND mask, byte by byte.
constexpr void applyMask(std::span<const uint8_t> bytes, std::span<const uint8_t> mask, std::span<uint8_t> out) noexcept {
    const size_t n = bytes.size() < mask.size() ? bytes.size() : mask.size();
    for (size_t i = 0; i < n && i < out.size(); ++i) out[i] = static_cast<uint8_t>(bytes[i] & mask[i]);
}

// Shape rules per kind, checked before any image byte is read.
// Function: 8..4096 bytes with >= 8 kept. Slots: exactly 8 bytes, any mask
// (a fully masked slot is bounds-checked only; the validator warns about it).
[[nodiscard]] constexpr bool entryShapeOk(SiteKind kind, uint32_t length, int64_t keptBytes) noexcept {
    if (keptBytes < 0) return false;
    switch (kind) {
        case SiteKind::Function:
            return length >= kFunctionMinUnmasked && length <= kEntryLengthMax && keptBytes >= kFunctionMinUnmasked;
        case SiteKind::IatSlot:
        case SiteKind::PointerSlot:
            return length == kSlotLength;
    }
    return false;
}

// rva + length inside the host's moduleSize (never the PE SizeOfImage).
[[nodiscard]] constexpr bool entryInBounds(uint32_t rva, uint32_t length, size_t moduleSize) noexcept {
    return length != 0 && static_cast<uint64_t>(rva) + length <= static_cast<uint64_t>(moduleSize);
}

// ---- Image identity [LH-22] -------------------------------------------------

enum class IdentityVerdict : uint8_t {
    Match = 0,        // key equal; hash equal or not pinned by the manifest
    KeyMismatch = 1,  // host imageKey != manifest [image] key
    HashMissing = 2,  // manifest pins sha256, host supplied none
    HashMismatch = 3, // both present, different
};

// Byte comparison; both hashes are lowercase hex (checked earlier).
[[nodiscard]] constexpr IdentityVerdict checkImageIdentity(std::string_view hostKey, std::string_view hostHash,
                                                           std::string_view manifestKey,
                                                           std::string_view manifestHash) noexcept {
    if (hostKey != manifestKey) return IdentityVerdict::KeyMismatch;
    if (manifestHash.empty()) return IdentityVerdict::Match;
    if (hostHash.empty()) return IdentityVerdict::HashMissing;
    return hostHash == manifestHash ? IdentityVerdict::Match : IdentityVerdict::HashMismatch;
}

enum class ManifestState : uint8_t { NotLoaded = 0, Verified = 1, Refused = 2 };

// What the image-identity query reports (Open API exposes it later via S1A).
struct ImageIdentity {
    std::string_view key;       // host imageKey
    std::string_view hash;      // host imageHash, empty when none
    bool hashPinned = false;    // the manifest pinned a sha256 and it matched
    ManifestState manifest = ManifestState::NotLoaded;
};

struct SiteInfo {
    std::string_view name;
    std::string_view section;
    ImageSide side = ImageSide::Client;
    SiteKind kind = SiteKind::Function;
    uint32_t rva = 0;
    uint32_t length = 0;
    uintptr_t address = 0; // moduleBase + rva
};

// Loads and verifies the manifest once per session (M-L2, core/runtime).
class ManifestStore {
public:
    static constexpr ComponentId kComponentId = ComponentId::ManifestStore;
    static constexpr uint32_t kInterfaceVersion = 1;

    virtual ~ManifestStore() = default;

    // Called once by the attach entry, before any hook or plugin. Sets
    // Capability::Manifest and Capability::Hooks. Never throws.
    virtual ManifestState load(const AttachSnapshot& attach) noexcept = 0;
    [[nodiscard]] virtual ManifestState state() const noexcept = 0;
    [[nodiscard]] virtual ImageIdentity identity() const noexcept = 0;
    // Verified sites only; false for unknown names or when not Verified.
    [[nodiscard]] virtual bool findSite(std::string_view name, SiteInfo& out) const noexcept = 0;
    [[nodiscard]] virtual size_t siteCount() const noexcept = 0;
};

// ---- Chains [LH-01..03] -----------------------------------------------------

// Order from the chain entry (outermost) to the original code (innermost):
//   Before links -> After links -> the Replace link -> original.
// Before and After links must call `next` exactly once (they observe);
// Before does its work ahead of the inner chain, After does its work on the
// result of the inner chain (the Replace link or the original). The Replace
// link may skip `next`. Within a band, lower priority runs first (outer);
// ties go to the earlier install.
enum class HookPlacement : uint8_t { Before = 0, After = 1, Replace = 2 };

struct LinkOrderKey {
    HookPlacement placement = HookPlacement::Before;
    int32_t priority = 0;
    uint64_t sequence = 0; // install order, unique per site
};

[[nodiscard]] constexpr bool runsOuter(const LinkOrderKey& a, const LinkOrderKey& b) noexcept {
    if (a.placement != b.placement) return static_cast<uint8_t>(a.placement) < static_cast<uint8_t>(b.placement);
    if (a.priority != b.priority) return a.priority < b.priority;
    return a.sequence < b.sequence;
}

struct LinkRule {
    HookPlacement placement = HookPlacement::Before;
    bool exclusive = false;
};

enum class HookStatus : int32_t {
    Ok = 0,
    InvalidArgument = 1,
    UnknownSite = 2,     // no verified manifest entry with that name
    ManifestRefused = 3, // Capability::Hooks unavailable
    ExclusiveHeld = 4,   // an exclusive link holds the site
    SiteNotEmpty = 5,    // exclusive requested but the site has links
    ReplaceHeld = 6,     // a second Replace link
    UnsupportedSite = 7, // the engine cannot hook this site (prologue, ...)
    OutOfMemory = 8,
    NotFound = 9,        // unknown link id
    Busy = 10,           // removal timed out with calls in flight [LH-13]
    OwnerInactive = 11,
};

// Admission rules for a new link, checked under the site lock.
// Exclusive (the ABI 4 legacy mode included) = the only link at the site.
[[nodiscard]] constexpr HookStatus admitLink(std::span<const LinkRule> existing, LinkRule incoming) noexcept {
    for (const LinkRule& link : existing) {
        if (link.exclusive) return HookStatus::ExclusiveHeld;
    }
    if (incoming.exclusive && !existing.empty()) return HookStatus::SiteNotEmpty;
    if (incoming.placement == HookPlacement::Replace) {
        for (const LinkRule& link : existing) {
            if (link.placement == HookPlacement::Replace) return HookStatus::ReplaceHeld;
        }
    }
    return HookStatus::Ok;
}

using HookLinkId = uint64_t; // never 0, never reused within a session

struct HookRequest {
    std::string_view site;                  // manifest entry name
    HookPlacement placement = HookPlacement::Before;
    int32_t priority = 0;
    bool exclusive = false;
    void* detour = nullptr;                 // same signature as the site
    void** next = nullptr;                  // engine writes and keeps updating
                                            // the next link / original here
    OwnerToken owner = kCoreOwner;
    std::string_view ownerName;             // plugin id, for logs and queries
};

struct HookLinkInfo {
    HookLinkId id = 0;
    OwnerToken owner = kCoreOwner;
    std::array<char, 64> ownerName{};       // NUL-terminated, truncated
    HookPlacement placement = HookPlacement::Before;
    int32_t priority = 0;
    bool exclusive = false;
    bool bypassed = false;                  // removal pending, not entered
    uint64_t inFlight = 0;
};

// ---- In-flight tracking [LH-13] ---------------------------------------------

// Counts calls inside one link. The engine's per-link entry thunk calls
// tryEnter (false = closed: bypass to `next`) and leave on return. Removal
// closes the gate, then waits for the count to reach zero.
class InFlightGate {
public:
    [[nodiscard]] bool tryEnter() noexcept {
        uint64_t s = state_.load(std::memory_order_acquire);
        do {
            if ((s & kClosed) != 0) return false;
        } while (!state_.compare_exchange_weak(s, s + 1, std::memory_order_acq_rel, std::memory_order_acquire));
        return true;
    }

    void leave() noexcept {
        const uint64_t prev = state_.fetch_sub(1, std::memory_order_acq_rel);
        if ((prev & kClosed) != 0 && (prev & kCountMask) == 1) {
            std::lock_guard<std::mutex> lock(mutex_);
            idle_.notify_all();
        }
    }

    void close() noexcept { state_.fetch_or(kClosed, std::memory_order_acq_rel); }
    [[nodiscard]] bool closed() const noexcept { return (state_.load(std::memory_order_acquire) & kClosed) != 0; }
    [[nodiscard]] uint64_t inFlight() const noexcept { return state_.load(std::memory_order_acquire) & kCountMask; }

    // After close(): true once no call is inside, false at the deadline.
    [[nodiscard]] bool waitIdle(std::chrono::steady_clock::time_point deadline) noexcept {
        std::unique_lock<std::mutex> lock(mutex_);
        return idle_.wait_until(lock, deadline, [this] { return inFlight() == 0; });
    }

private:
    static constexpr uint64_t kClosed = uint64_t{1} << 63;
    static constexpr uint64_t kCountMask = kClosed - 1;
    std::atomic<uint64_t> state_{0};
    std::mutex mutex_;
    std::condition_variable idle_;
};

// ---- The service ------------------------------------------------------------

// Implemented by M-L2 on core/patching. All calls are thread-safe.
class HookService {
public:
    static constexpr ComponentId kComponentId = ComponentId::HookService;
    static constexpr uint32_t kInterfaceVersion = 1;

    virtual ~HookService() = default;

    // [LH-01/02] Installs one link on a verified manifest site. On Ok, `*next`
    // is valid before the link becomes reachable.
    virtual HookStatus install(const HookRequest& request, HookLinkId& outId) noexcept = 0;

    // [LH-01/13] Bypasses the link at once, then waits up to `budget` for its
    // in-flight calls. Ok = unlinked, `next` no longer used. Busy = still
    // bypassed and installed; the caller must keep the detour's module loaded
    // (log ERROR) and the engine retries at session end.
    virtual HookStatus remove(HookLinkId id, std::chrono::milliseconds budget) noexcept = 0;

    // Every link of one owner, as remove(). The plugin host calls this before
    // a plugin's module is released.
    virtual HookStatus removeOwner(OwnerToken owner, std::chrono::milliseconds budget) noexcept = 0;

    // [LH-03] Links at a site from outermost to innermost. Returns the total
    // count; writes min(count, capacity) entries.
    virtual size_t queryChain(std::string_view site, HookLinkInfo* out, size_t capacity) const noexcept = 0;

    // Attach-time phase: open from ManifestStore::load until the attach entry
    // returns. Links installed in it are in place before the host starts its
    // game (M-L1's attach-time hooks).
    [[nodiscard]] virtual bool attachPhaseOpen() const noexcept = 0;
};

} // namespace openloader::internal
