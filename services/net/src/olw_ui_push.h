/* SPDX-License-Identifier: LGPL-3.0-or-later
 * Client v1.1: envelope type 18, server-pushed Lua UI updates. Header validation,
 * reassembly with replay protection, the push signature, the constants payload and
 * admission. Byte-level contract: docs/design/lua-ui-push.md section 3.
 *
 * Pushed code is a permission: MODULE and CONSTANTS are admitted only with
 * allow_ui_push, a verified push signature and a policy whose key is pinned
 * locally (state TRUSTED). UNLOAD and RESET only remove and need rules 1 and 2. */
#pragma once

#include "olw_policy_ext.h"

#include <openloader/net.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace openloader::olnet {

struct UiPushHeader {
    uint8_t version = 0;
    uint8_t op = 0;
    uint16_t flags = 0;
    uint32_t policyVersion = 0;
    uint32_t updateId = 0;
    uint32_t totalLength = 0;
    uint32_t offset = 0;
    char name[64] {};
    uint8_t sha256[32] {};
    uint8_t signature[64] {};
    const uint8_t* data = nullptr; /* points into the envelope body */
    uint32_t dataLength = 0;
};

/* Module names: 1..63 of [A-Za-z0-9_.], not starting with '.', NUL-padded. */
[[nodiscard]] bool validUiModuleName(const char name[64]) noexcept;

/* Section 3.3 step 1, every check that needs no policy: magic, version, op,
 * flags, name rule, op rules (UNLOAD/RESET carry nothing), totalLength limits and
 * offset + dataLength <= totalLength in 64-bit arithmetic. */
[[nodiscard]] bool parseUiPushHeader(const uint8_t* body, size_t bodyLen, UiPushHeader& out,
                                     const char** reason) noexcept;

/* The 132 signed bytes of section 3.4. */
inline constexpr size_t kUiPushSignedMessageSize = 132;
void uiPushSignedMessage(const UiPushHeader& h, uint8_t out[kUiPushSignedMessageSize]) noexcept;

/* ---- Constants payload (section 3.5) ------------------------------------- */

struct UiConstant {
    uint8_t type = 0; /* OL_NET_UI_CONST_* */
    std::string key;
    bool boolean = false;
    int64_t integer = 0;
    double number = 0;
    std::string text;
    uint32_t color = 0;
};

[[nodiscard]] bool parseUiConstants(const uint8_t* payload, size_t size, std::vector<UiConstant>& out,
                                    const char** reason) noexcept;

/* Lua 5.4 source text: valid UTF-8, never a binary chunk ("\x1bLua"). */
[[nodiscard]] bool validUiModuleSource(const uint8_t* payload, size_t size, const char** reason) noexcept;

/* ---- Reassembly (section 3.3) -------------------------------------------- */

struct UiUpdate {
    UiPushHeader header;          /* data/dataLength cleared */
    std::vector<uint8_t> payload; /* totalLength bytes, hash checked */
};

class UiPushReassembler {
public:
    static constexpr uint64_t kTimeoutMs = 30000;

    enum class Feed {
        Incomplete, /* kept; more fragments needed */
        Complete,   /* take() the update */
        Dropped     /* the fragment (and any update it touched) was discarded */
    };

    /* h passed parseUiPushHeader and the policy-version check. */
    Feed feed(const UiPushHeader& h, uint64_t nowMs, const char** reason) noexcept;
    [[nodiscard]] UiUpdate take() noexcept;

    /* Discards an update older than 30 seconds; true when one was discarded. */
    bool expire(uint64_t nowMs) noexcept;
    /* Discards the unfinished update (a new policy, an error). */
    void discard() noexcept;
    /* A new join (type 8 accept) or the end of one: the replay mark restarts at 0. */
    void resetJoin() noexcept;
    /* The update was admitted (section 3.6): later ids must be greater. */
    void markAdmitted(uint32_t updateId) noexcept;

    [[nodiscard]] uint32_t replayMark() const noexcept { return lastAdmitted_; }
    [[nodiscard]] bool inFlight() const noexcept { return active_; }

private:
    bool active_ = false;
    bool complete_ = false;
    UiPushHeader head_ {};
    std::vector<uint8_t> buf_;
    uint32_t received_ = 0;
    uint64_t startedMs_ = 0;
    uint32_t lastAdmitted_ = 0;
};

/* ---- Admission (section 3.6) and held-content accounting ----------------- */

struct UiAdmission {
    bool admitted = false;
    uint32_t flags = 0;           /* OL_UI_PUSH_* */
    const char* reason = nullptr; /* the refused rule */
};

class UiPushHeld {
public:
    struct Entry {
        uint32_t op = 0; /* MODULE or CONSTANTS */
        UiPushHeader header;
        uint32_t size = 0;
    };

    /* Decides one complete update. */
    [[nodiscard]] UiAdmission admit(const UiUpdate& update, const PolicySnapshot* policy, bool joined,
                                    const ServerPolicyConfig& config, uint64_t nowUnixSeconds) const noexcept;
    /* Records an admitted update. */
    void apply(const UiUpdate& update) noexcept;
    void clear() noexcept { entries_.clear(); }
    /* Section 3.7: drops every held entry whose rules 3 and 4 fail under the new
     * policy; returns how many were dropped. */
    size_t revalidate(const PolicySnapshot* policy, bool joined, const ServerPolicyConfig& config,
                      uint64_t nowUnixSeconds) noexcept;

    [[nodiscard]] const std::vector<Entry>& entries() const noexcept { return entries_; }
    [[nodiscard]] uint64_t totalBytes() const noexcept;

private:
    std::vector<Entry> entries_;
};

/* True when the push signature is present and verifies with the policy's key
 * and the policy state is at least VERIFIED (sets OL_UI_PUSH_SIGNED). */
[[nodiscard]] bool uiPushSignatureValid(const UiPushHeader& h, const PolicySnapshot* policy) noexcept;

}
