/* SPDX-License-Identifier: LGPL-3.0-or-later
 * Client v1.1: the ServerPolicy extension block (type 16), its signatures and the
 * locally computed trust, the Lua policy view and local script admission.
 * Byte-level contract: docs/design/lua-ui-push.md sections 2.1 to 2.7.
 *
 * Rule of thumb (section 1): restrictions apply as sent, permissions need trust.
 * Trust is local only: a key is trusted when its fingerprint is pinned in the
 * user's OpenLoader.toml [server_policy] trusted_keys. No key server, certificate
 * authority or online lookup exists. */
#pragma once

#include <openloader/net.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::olnet {

/* ---- Local configuration ([server_policy] in OpenLoader.toml) ------------ */

struct ServerPolicyConfig {
    bool allowUiPush = false;             /* allow_ui_push; off by default */
    std::vector<std::string> trustedKeys; /* trusted_keys: 64 lowercase hex fingerprints */
};

/* Reads the [server_policy] table of an OpenLoader.toml text. A missing table or
 * key keeps the default. allow_ui_push must be a boolean; trusted_keys must be an
 * array of 64-digit hex strings (either case; stored lowercase). Anything else
 * fails with a one-line reason and leaves out untouched. */
[[nodiscard]] bool parseServerPolicyConfig(std::string_view tomlText, ServerPolicyConfig& out, std::string* error);

/* The CLIENT_CAPS (0x0020) value of the D2EM manifest: POLICY_EXT and LUA, plus
 * UI_PUSH only when the user allowed pushed UI. */
[[nodiscard]] uint32_t clientCapsFor(const ServerPolicyConfig& config) noexcept;

[[nodiscard]] bool fingerprintPinned(const ServerPolicyConfig& config, std::string_view fingerprint) noexcept;

/* ---- The extension block ------------------------------------------------- */

struct LuaPolicyRecord {
    uint32_t flags = 0;
    uint32_t maxModuleBytes = 0; /* as sent; see clampedMaxModule() */
    uint32_t maxTotalBytes = 0;
    uint32_t instructionBudget = 0;
    uint32_t memoryKiB = 0;
};

struct PolicyEndpoint {
    std::string name;
    std::string url;
};

struct PolicyExtension {
    bool hasKey = false;
    uint8_t key[32] {};
    bool hasLua = false;
    LuaPolicyRecord lua;
    bool hasUnlock = false;
    uint32_t unlockScope = 0;
    uint64_t unlockNotAfter = 0;
    bool hasEndpoints = false;     /* a valid ENDPOINTS record */
    bool endpointsInvalid = false; /* an ENDPOINTS record was present but invalid (ignored) */
    std::vector<PolicyEndpoint> endpoints;
    bool hasSignature = false;
    size_t signatureTagOffset = 0; /* P: body offset of the SIGNATURE record's tag */
    uint8_t signature[64] {};
};

enum class PolicyExtStatus {
    Absent,   /* bodyLength == E */
    Parsed,   /* OL_POLICY_EXT_PRESENT */
    Rejected  /* ignored as a whole; the v1 policy still applies */
};

/* Parses the block at body[extOffset, bodyLen). reason gets a short static token
 * for Rejected (and for an ignored ENDPOINTS record). Never throws. */
[[nodiscard]] PolicyExtStatus parsePolicyExtension(const uint8_t* body, size_t bodyLen, size_t extOffset,
                                                   PolicyExtension& out, const char** reason) noexcept;

/* Validates one ENDPOINTS record value (DC-1). */
[[nodiscard]] bool parseEndpoints(const uint8_t* value, size_t length, std::vector<PolicyEndpoint>& out) noexcept;

/* ---- A whole received policy and the trust computed from it -------------- */

struct PolicySnapshot {
    std::vector<uint8_t> body;            /* the raw type 16 body */
    uint32_t wireFlags = 0;               /* flags as sent (client-computed bits ignored) */
    uint64_t capabilities = 0;
    uint32_t policyVersion = 0;
    char keyFingerprint[72] {};
    std::vector<ol_policy_script> scripts;
    size_t extOffset = 0;                 /* E */
    PolicyExtStatus extStatus = PolicyExtStatus::Absent;
    const char* extReason = nullptr;
    PolicyExtension ext;
    uint32_t trustFlags = 0;              /* OL_POLICY_VERIFIED | KEY_TRUSTED | EXT_VERIFIED */
    const char* trustNote = nullptr;      /* why trust stopped early (fingerprint mismatch), or null */

    [[nodiscard]] bool hasLua() const noexcept { return extStatus == PolicyExtStatus::Parsed && ext.hasLua; }
    [[nodiscard]] bool hasKey() const noexcept { return extStatus == PolicyExtStatus::Parsed && ext.hasKey; }
    [[nodiscard]] ol_lua_policy_state_t luaState() const noexcept;
    /* Section 2.6: ADMIN_UNLOCK flag, state TRUSTED, a record, now < notAfter. */
    [[nodiscard]] uint32_t honouredUnlockScope(uint64_t nowUnixSeconds) const noexcept;
    [[nodiscard]] uint32_t clampedMaxModule() const noexcept;
    [[nodiscard]] uint32_t clampedMaxTotal() const noexcept;
    /* The flags reported by getServerPolicy: PRESENT, SIGNED as sent, the trust
     * flags, EXT_PRESENT, and ADMIN_UNLOCK only while the unlock is honoured. */
    [[nodiscard]] uint32_t reportedFlags(uint64_t nowUnixSeconds) const noexcept;
    void fillLuaPolicy(ol_lua_policy* out, uint64_t nowUnixSeconds) const noexcept;
    /* (name, sha256 hex) equals a script entry; with requiredFlags all set. */
    [[nodiscard]] bool listed(std::string_view name, std::string_view sha256Hex,
                              uint32_t requiredFlags = 0) const noexcept;
};

/* Builds a snapshot from a type 16 body whose fixed part, legacy signature and
 * script entries the v1 parser already accepted (scriptStart = S). Computes the
 * trust flags with the configuration's pins (section 2.6). */
[[nodiscard]] bool buildPolicySnapshot(const uint8_t* body, size_t bodyLen, size_t scriptStart, uint32_t scriptCount,
                                       const ServerPolicyConfig& config, PolicySnapshot& out) noexcept;

/* Recomputes only KEY_TRUSTED (the pins changed; the signatures did not). */
void refreshKeyTrust(PolicySnapshot& snapshot, const ServerPolicyConfig& config) noexcept;

/* ---- Local script admission (section 2.7) and the v1 checkScript --------- */

/* The bytes a local script's detached signature covers:
 * "openloader.script.v1" || name NUL-padded to 64 || SHA-256 raw (116 bytes). */
inline constexpr size_t kScriptSignedMessageSize = 20 + 64 + 32;
[[nodiscard]] bool scriptSignedMessage(std::string_view name, const uint8_t sha256Raw[32],
                                       uint8_t out[kScriptSignedMessageSize]) noexcept;

/* snapshot == null or !joined: OL_OK (local rules only). detail (optional) gets a
 * one-line reason naming the rule for every DENIED. */
[[nodiscard]] ol_result checkLuaScript(const PolicySnapshot* snapshot, bool joined, const char* name,
                                       const char* sha256Hex, const uint8_t* signature, uint64_t nowUnixSeconds,
                                       std::string* detail) noexcept;

/* The v1 checkScript: listed, or an honoured unlock with LOCAL_SCRIPTS. */
[[nodiscard]] ol_result checkScriptV1(const PolicySnapshot* snapshot, const char* name, const char* sha256Hex,
                                      uint64_t nowUnixSeconds) noexcept;

[[nodiscard]] bool isLowerSha256Hex(const char* text) noexcept;

}
