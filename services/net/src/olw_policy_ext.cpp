/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "olw_policy_ext.h"

#include "olw_crypto.h"
#include "olw_wire.h"

#include <toml++/toml.hpp>

#include <algorithm>
#include <cstring>

namespace openloader::olnet {

/* ---- Configuration ------------------------------------------------------- */

namespace {

bool isHexDigit(char c) noexcept {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

std::string lowerAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    }
    return out;
}

}

bool parseServerPolicyConfig(std::string_view tomlText, ServerPolicyConfig& out, std::string* error) {
    auto fail = [&](const char* why) {
        if (error) *error = why;
        return false;
    };
    try {
        toml::table root = toml::parse(tomlText);
        ServerPolicyConfig cfg;
        const toml::node* sp = root.get("server_policy");
        if (sp == nullptr) {
            out = std::move(cfg);
            return true;
        }
        const toml::table* t = sp->as_table();
        if (t == nullptr) return fail("server_policy is not a table");
        if (const toml::node* n = t->get("allow_ui_push")) {
            const toml::value<bool>* b = n->as_boolean();
            if (b == nullptr) return fail("server_policy.allow_ui_push is not a boolean");
            cfg.allowUiPush = b->get();
        }
        if (const toml::node* n = t->get("trusted_keys")) {
            const toml::array* a = n->as_array();
            if (a == nullptr) return fail("server_policy.trusted_keys is not an array");
            for (const toml::node& e : *a) {
                const toml::value<std::string>* s = e.as_string();
                if (s == nullptr) return fail("server_policy.trusted_keys holds a non-string");
                const std::string& v = s->get();
                if (v.size() != 64 || !std::all_of(v.begin(), v.end(), isHexDigit))
                    return fail("server_policy.trusted_keys entry is not 64 hex digits");
                cfg.trustedKeys.push_back(lowerAscii(v));
            }
        }
        out = std::move(cfg);
        return true;
    } catch (const toml::parse_error&) {
        return fail("OpenLoader.toml does not parse");
    } catch (...) {
        return fail("server_policy could not be read");
    }
}

uint32_t clientCapsFor(const ServerPolicyConfig& config) noexcept {
    uint32_t caps = OL_NET_CLIENT_CAP_POLICY_EXT | OL_NET_CLIENT_CAP_LUA;
    if (config.allowUiPush) caps |= OL_NET_CLIENT_CAP_UI_PUSH;
    return caps;
}

bool fingerprintPinned(const ServerPolicyConfig& config, std::string_view fingerprint) noexcept {
    if (fingerprint.size() != 64) return false;
    for (const std::string& k : config.trustedKeys) {
        if (k.size() != 64) continue;
        bool same = true;
        for (size_t i = 0; i < 64; ++i) {
            char a = k[i], b = fingerprint[i];
            if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
            if (a != b) {
                same = false;
                break;
            }
        }
        if (same) return true;
    }
    return false;
}

/* ---- Extension block ----------------------------------------------------- */

namespace {

bool endpointNameChar(uint8_t c) noexcept {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' ||
           c == '-';
}

/* Well-formed UTF-8 without control characters (RFC 3629: no overlongs, no
 * surrogates, at most U+10FFFF). */
bool validUrlText(const uint8_t* p, size_t n) noexcept {
    size_t i = 0;
    while (i < n) {
        uint8_t c = p[i];
        if (c < 0x80) {
            if (c < 0x21 || c == 0x7F) return false; /* controls and spaces */
            ++i;
            continue;
        }
        size_t len;
        uint32_t cp;
        if ((c & 0xE0) == 0xC0) {
            len = 2;
            cp = c & 0x1F;
        } else if ((c & 0xF0) == 0xE0) {
            len = 3;
            cp = c & 0x0F;
        } else if ((c & 0xF8) == 0xF0) {
            len = 4;
            cp = c & 0x07;
        } else {
            return false;
        }
        if (i + len > n) return false;
        for (size_t k = 1; k < len; ++k) {
            if ((p[i + k] & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (p[i + k] & 0x3F);
        }
        if ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && cp < 0x10000)) return false;
        if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
        i += len;
    }
    return true;
}

bool validWssUrl(const uint8_t* p, size_t n) noexcept {
    static const char kScheme[] = "wss://";
    if (n <= 6 || std::memcmp(p, kScheme, 6) != 0) return false;
    if (!validUrlText(p, n)) return false;
    /* No userinfo: no '@' in the authority (up to the first '/', '?' or '#'). */
    size_t i = 6;
    if (i >= n || p[i] == '/' || p[i] == '?' || p[i] == '#') return false; /* empty host */
    for (; i < n; ++i) {
        if (p[i] == '/' || p[i] == '?' || p[i] == '#') break;
        if (p[i] == '@') return false;
    }
    return true;
}

}

bool parseEndpoints(const uint8_t* value, size_t length, std::vector<PolicyEndpoint>& out) noexcept {
    try {
        std::vector<PolicyEndpoint> list;
        if (length < 2) return false;
        uint16_t count = olw_read_u16(value);
        if (count < 1 || count > OL_NET_POLICY_ENDPOINTS_MAX) return false;
        size_t off = 2;
        for (uint16_t i = 0; i < count; ++i) {
            if (off + 1 > length) return false;
            uint8_t nameLen = value[off];
            off += 1;
            if (nameLen < 1 || nameLen > 63 || off + nameLen > length) return false;
            for (size_t k = 0; k < nameLen; ++k) {
                if (!endpointNameChar(value[off + k])) return false;
            }
            std::string name(reinterpret_cast<const char*>(value + off), nameLen);
            off += nameLen;
            if (off + 2 > length) return false;
            uint16_t urlLen = olw_read_u16(value + off);
            off += 2;
            if (urlLen < 1 || urlLen > 255 || off + urlLen > length) return false;
            if (!validWssUrl(value + off, urlLen)) return false;
            std::string url(reinterpret_cast<const char*>(value + off), urlLen);
            off += urlLen;
            for (const auto& e : list) {
                if (e.name == name) return false;
            }
            list.push_back({std::move(name), std::move(url)});
        }
        if (off != length) return false;
        out = std::move(list);
        return true;
    } catch (...) {
        return false;
    }
}

PolicyExtStatus parsePolicyExtension(const uint8_t* body, size_t bodyLen, size_t extOffset, PolicyExtension& out,
                                     const char** reason) noexcept {
    auto reject = [&](const char* why) {
        if (reason) *reason = why;
        out = PolicyExtension {};
        return PolicyExtStatus::Rejected;
    };
    if (reason) *reason = nullptr;
    out = PolicyExtension {};
    if (body == nullptr || extOffset > bodyLen) return reject("bad_offset");
    if (bodyLen == extOffset) return PolicyExtStatus::Absent;

    const uint64_t avail = (uint64_t)bodyLen - extOffset;
    if (avail < OL_NET_POLICY_EXT_HEADER_SIZE) return reject("short_block");
    const uint8_t* blk = body + extOffset;
    if (std::memcmp(blk, OL_NET_POLICY_EXT_MAGIC, 4) != 0) return reject("bad_magic");
    if (olw_read_u16(blk + 4) != OL_NET_POLICY_EXT_VERSION) return reject("bad_version");
    if (olw_read_u16(blk + 6) != 0) return reject("reserved_nonzero");
    const uint64_t recordsLength = olw_read_u32(blk + 8);
    if ((uint64_t)OL_NET_POLICY_EXT_HEADER_SIZE + recordsLength != avail) return reject("length_mismatch");
    if ((uint64_t)OL_NET_POLICY_EXT_HEADER_SIZE + recordsLength > OL_NET_POLICY_EXT_MAX) return reject("too_large");

    PolicyExtension ext;
    bool seenKey = false, seenLua = false, seenUnlock = false, seenEndpoints = false, seenSig = false;
    std::vector<uint16_t> seenUnknown;
    const uint64_t recStart = extOffset + OL_NET_POLICY_EXT_HEADER_SIZE;
    const uint64_t recEnd = recStart + recordsLength;
    uint64_t off = recStart;
    try {
        while (off < recEnd) {
            if (seenSig) return reject("signature_not_last");
            if (off + OL_NET_POLICY_TLV_HEADER_SIZE > recEnd) return reject("truncated_record");
            const uint16_t tag = olw_read_u16(body + off);
            const uint64_t len = olw_read_u32(body + off + 2);
            const uint64_t valueOff = off + OL_NET_POLICY_TLV_HEADER_SIZE;
            if (valueOff + len > recEnd) return reject("truncated_record");
            const uint8_t* v = body + valueOff;
            switch (tag) {
            case OL_NET_POLICY_TLV_SIGNING_KEY:
                if (seenKey) return reject("duplicate_tag");
                seenKey = true;
                if (len != OL_NET_POLICY_KEY_SIZE) return reject("bad_record_length");
                ext.hasKey = true;
                std::memcpy(ext.key, v, 32);
                break;
            case OL_NET_POLICY_TLV_LUA:
                if (seenLua) return reject("duplicate_tag");
                seenLua = true;
                if (len != OL_NET_POLICY_LUA_RECORD_SIZE) return reject("bad_record_length");
                ext.hasLua = true;
                ext.lua.flags = olw_read_u32(v);
                ext.lua.maxModuleBytes = olw_read_u32(v + 4);
                ext.lua.maxTotalBytes = olw_read_u32(v + 8);
                ext.lua.instructionBudget = olw_read_u32(v + 12);
                ext.lua.memoryKiB = olw_read_u32(v + 16);
                break;
            case OL_NET_POLICY_TLV_ADMIN_UNLOCK:
                if (seenUnlock) return reject("duplicate_tag");
                seenUnlock = true;
                if (len != OL_NET_POLICY_UNLOCK_RECORD_SIZE) return reject("bad_record_length");
                ext.hasUnlock = true;
                ext.unlockScope = olw_read_u32(v);
                ext.unlockNotAfter = olw_read_u64(v + 8);
                break;
            case OL_NET_POLICY_TLV_ENDPOINTS:
                if (seenEndpoints) return reject("duplicate_tag");
                seenEndpoints = true;
                if (len < 2 || len > 8192) return reject("bad_record_length");
                if (parseEndpoints(v, (size_t)len, ext.endpoints)) {
                    ext.hasEndpoints = true;
                } else {
                    ext.endpointsInvalid = true; /* the record is invalid; the block stands */
                    ext.endpoints.clear();
                    if (reason) *reason = "endpoints_invalid";
                }
                break;
            case OL_NET_POLICY_TLV_SIGNATURE:
                if (seenSig) return reject("duplicate_tag");
                seenSig = true;
                if (len != OL_NET_POLICY_SIGNATURE_SIZE) return reject("bad_record_length");
                ext.hasSignature = true;
                ext.signatureTagOffset = (size_t)off;
                std::memcpy(ext.signature, v, 64);
                break;
            default:
                if (std::find(seenUnknown.begin(), seenUnknown.end(), tag) != seenUnknown.end())
                    return reject("duplicate_tag");
                seenUnknown.push_back(tag);
                break; /* skipped by its length */
            }
            off = valueOff + len;
        }
    } catch (...) {
        return reject("internal");
    }
    out = std::move(ext);
    return PolicyExtStatus::Parsed;
}

/* ---- Snapshot ------------------------------------------------------------ */

ol_lua_policy_state_t PolicySnapshot::luaState() const noexcept {
    if (!hasLua()) return OL_LUA_POLICY_NONE;
    if ((trustFlags & OL_POLICY_EXT_VERIFIED) == 0) return OL_LUA_POLICY_UNVERIFIED;
    if ((trustFlags & OL_POLICY_KEY_TRUSTED) == 0) return OL_LUA_POLICY_VERIFIED;
    return OL_LUA_POLICY_TRUSTED;
}

uint32_t PolicySnapshot::honouredUnlockScope(uint64_t nowUnixSeconds) const noexcept {
    if ((wireFlags & OL_POLICY_ADMIN_UNLOCK) == 0) return 0;
    if (extStatus != PolicyExtStatus::Parsed || !ext.hasUnlock) return 0;
    /* State TRUSTED: EXT_VERIFIED and KEY_TRUSTED (with or without a LUA record:
     * the unlock also serves the v1 checkScript). */
    if ((trustFlags & (OL_POLICY_EXT_VERIFIED | OL_POLICY_KEY_TRUSTED)) !=
        (OL_POLICY_EXT_VERIFIED | OL_POLICY_KEY_TRUSTED))
        return 0;
    if (!(nowUnixSeconds < ext.unlockNotAfter)) return 0;
    return ext.unlockScope & (OL_LUA_UNLOCK_LOCAL_SCRIPTS | OL_LUA_UNLOCK_UI_PUSH);
}

uint32_t PolicySnapshot::clampedMaxModule() const noexcept {
    uint32_t v = hasLua() ? ext.lua.maxModuleBytes : 0;
    return (v == 0 || v > OL_NET_UI_MODULE_MAX) ? OL_NET_UI_MODULE_MAX : v;
}

uint32_t PolicySnapshot::clampedMaxTotal() const noexcept {
    uint32_t v = hasLua() ? ext.lua.maxTotalBytes : 0;
    return (v == 0 || v > OL_NET_UI_TOTAL_MAX) ? OL_NET_UI_TOTAL_MAX : v;
}

uint32_t PolicySnapshot::reportedFlags(uint64_t nowUnixSeconds) const noexcept {
    uint32_t f = OL_POLICY_PRESENT | (wireFlags & OL_POLICY_SIGNED) | trustFlags;
    if (extStatus == PolicyExtStatus::Parsed) f |= OL_POLICY_EXT_PRESENT;
    if (honouredUnlockScope(nowUnixSeconds) != 0) f |= OL_POLICY_ADMIN_UNLOCK;
    return f;
}

void PolicySnapshot::fillLuaPolicy(ol_lua_policy* out, uint64_t nowUnixSeconds) const noexcept {
    std::memset(out, 0, sizeof(*out));
    out->structSize = sizeof(ol_lua_policy);
    out->state = luaState();
    if (hasKey()) std::memcpy(out->signingKey, ext.key, 32);
    if (!hasLua()) return;
    out->flags = ext.lua.flags;
    out->unlockScope = honouredUnlockScope(nowUnixSeconds);
    out->unlockNotAfter = ext.hasUnlock ? ext.unlockNotAfter : 0;
    out->maxModuleBytes = clampedMaxModule();
    out->maxTotalBytes = clampedMaxTotal();
    out->instructionBudget = ext.lua.instructionBudget;
    out->memoryKiB = ext.lua.memoryKiB;
}

bool PolicySnapshot::listed(std::string_view name, std::string_view sha256Hex, uint32_t requiredFlags) const noexcept {
    if (name.empty() || name.size() > 63 || sha256Hex.size() != 64) return false;
    for (const ol_policy_script& s : scripts) {
        if ((s.flags & requiredFlags) != requiredFlags) continue;
        size_t nameLen = strnlen(s.name, sizeof(s.name));
        size_t shaLen = strnlen(s.sha256, sizeof(s.sha256));
        if (nameLen != name.size() || std::memcmp(s.name, name.data(), nameLen) != 0) continue;
        if (shaLen != 64 || std::memcmp(s.sha256, sha256Hex.data(), 64) != 0) continue;
        return true;
    }
    return false;
}

namespace {

void computeTrust(PolicySnapshot& s, const ServerPolicyConfig& config) noexcept {
    s.trustFlags = 0;
    s.trustNote = nullptr;
    if (!s.hasKey()) return; /* step 2: nothing to verify */

    /* Step 3: the fingerprint of the key must be the fixed part's keyFingerprint
     * (64 lowercase hex, then NUL padding). */
    char fp[65];
    uint8_t digest[32];
    sha256(s.ext.key, 32, digest);
    toHex(digest, 32, fp);
    if (std::memcmp(s.keyFingerprint, fp, 64) != 0 || !allZero(reinterpret_cast<const uint8_t*>(s.keyFingerprint) + 64, 8)) {
        s.trustNote = "fingerprint_mismatch";
        return;
    }

    /* Step 4: the legacy signature over body[0, 108). */
    const uint8_t* b = s.body.data();
    if ((s.wireFlags & OL_POLICY_SIGNED) && s.body.size() >= OLW_POLICY_FIXED_SIZE + 2u) {
        uint16_t sigLen = olw_read_u16(b + OLW_POLICY_FIXED_SIZE);
        if (sigLen == OL_NET_POLICY_SIGNATURE_SIZE &&
            s.body.size() >= OLW_POLICY_FIXED_SIZE + 2u + OL_NET_POLICY_SIGNATURE_SIZE &&
            ed25519Verify(b + OLW_POLICY_FIXED_SIZE + 2u, s.ext.key, b, OLW_POLICY_FIXED_SIZE)) {
            s.trustFlags |= OL_POLICY_VERIFIED;
        }
    }

    /* Step 5: the extension signature over context || body[0, P). A failing
     * extension signature clears VERIFIED even when the legacy one passed. */
    if (s.ext.hasSignature) {
        bool ok = false;
        try {
            std::vector<uint8_t> msg;
            msg.reserve(OL_NET_POLICY_SIG_CONTEXT_SIZE + s.ext.signatureTagOffset);
            msg.insert(msg.end(), OL_NET_POLICY_SIG_CONTEXT, OL_NET_POLICY_SIG_CONTEXT + OL_NET_POLICY_SIG_CONTEXT_SIZE);
            msg.insert(msg.end(), b, b + s.ext.signatureTagOffset);
            ok = ed25519Verify(s.ext.signature, s.ext.key, msg.data(), msg.size());
        } catch (...) {
            ok = false;
        }
        if (ok) {
            s.trustFlags |= OL_POLICY_EXT_VERIFIED | OL_POLICY_VERIFIED;
        } else {
            s.trustFlags &= ~(uint32_t)OL_POLICY_VERIFIED;
        }
    }

    /* Step 6: KEY_TRUSTED from the local pins only. */
    if ((s.trustFlags & OL_POLICY_VERIFIED) && fingerprintPinned(config, std::string_view(fp, 64)))
        s.trustFlags |= OL_POLICY_KEY_TRUSTED;
}

}

bool buildPolicySnapshot(const uint8_t* body, size_t bodyLen, size_t scriptStart, uint32_t scriptCount,
                         const ServerPolicyConfig& config, PolicySnapshot& out) noexcept {
    try {
        if (body == nullptr || bodyLen < OLW_POLICY_FIXED_SIZE || scriptStart > bodyLen) return false;
        const uint64_t extOffset = (uint64_t)scriptStart + (uint64_t)scriptCount * OLW_POLICY_SCRIPT_ENTRY;
        if (extOffset > bodyLen) return false;

        PolicySnapshot s;
        s.body.assign(body, body + bodyLen);
        s.wireFlags = olw_read_u32(body) & (OL_POLICY_SIGNED | OL_POLICY_ADMIN_UNLOCK);
        s.capabilities = olw_read_u64(body + 4);
        s.policyVersion = olw_read_u32(body + 12);
        std::memcpy(s.keyFingerprint, body + 36, 72);
        s.scripts.reserve(scriptCount);
        for (uint32_t i = 0; i < scriptCount; ++i) {
            size_t off = scriptStart + (size_t)i * OLW_POLICY_SCRIPT_ENTRY;
            ol_policy_script script {};
            script.structSize = sizeof(ol_policy_script);
            script.flags = olw_read_u32(body + off);
            std::memcpy(script.name, body + off + 4, 64);
            script.name[63] = '\0';
            std::memcpy(script.sha256, body + off + 68, 72);
            script.sha256[71] = '\0';
            s.scripts.push_back(script);
        }
        s.extOffset = (size_t)extOffset;
        s.extStatus = parsePolicyExtension(s.body.data(), bodyLen, s.extOffset, s.ext, &s.extReason);
        computeTrust(s, config);
        out = std::move(s);
        return true;
    } catch (...) {
        return false;
    }
}

void refreshKeyTrust(PolicySnapshot& snapshot, const ServerPolicyConfig& config) noexcept {
    snapshot.trustFlags &= ~(uint32_t)OL_POLICY_KEY_TRUSTED;
    if (!(snapshot.trustFlags & OL_POLICY_VERIFIED) || !snapshot.hasKey()) return;
    uint8_t digest[32];
    char fp[65];
    sha256(snapshot.ext.key, 32, digest);
    toHex(digest, 32, fp);
    if (fingerprintPinned(config, std::string_view(fp, 64))) snapshot.trustFlags |= OL_POLICY_KEY_TRUSTED;
}

/* ---- Script admission ---------------------------------------------------- */

bool isLowerSha256Hex(const char* text) noexcept {
    if (text == nullptr) return false;
    for (size_t i = 0; i < 64; ++i) {
        char c = text[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return text[64] == '\0';
}

bool scriptSignedMessage(std::string_view name, const uint8_t sha256Raw[32],
                         uint8_t out[kScriptSignedMessageSize]) noexcept {
    if (name.empty() || name.size() > 63) return false;
    std::memset(out, 0, kScriptSignedMessageSize);
    std::memcpy(out, OL_LUA_SCRIPT_SIG_CONTEXT, 20);
    std::memcpy(out + 20, name.data(), name.size());
    std::memcpy(out + 84, sha256Raw, 32);
    return true;
}

ol_result checkLuaScript(const PolicySnapshot* snapshot, bool joined, const char* name, const char* sha256Hex,
                         const uint8_t* signature, uint64_t nowUnixSeconds, std::string* detail) noexcept {
    auto deny = [&](const char* rule, const char* text) {
        if (detail) {
            try {
                *detail = std::string("checkLuaScript denied rule=") + rule + " script=" + (name ? name : "") +
                          " reason=" + text;
            } catch (...) {
            }
        }
        return (ol_result)OL_ERR_DENIED;
    };
    if (name == nullptr || sha256Hex == nullptr) return OL_ERR_INVALID_ARG;
    size_t nameLen = strnlen(name, 64);
    if (nameLen == 0 || nameLen > 63 || !isLowerSha256Hex(sha256Hex)) return OL_ERR_INVALID_ARG;

    /* 1. Not joined, or no LUA record: local rules only. */
    if (!joined || snapshot == nullptr || !snapshot->hasLua()) return OL_OK;

    const uint32_t flags = snapshot->ext.lua.flags;
    const bool unlocked = (snapshot->honouredUnlockScope(nowUnixSeconds) & OL_LUA_UNLOCK_LOCAL_SCRIPTS) != 0;
    const std::string_view nm(name, nameLen);
    const std::string_view sha(sha256Hex, 64);

    /* 2. DISABLE. */
    if ((flags & OL_LUA_POLICY_DISABLE) && !unlocked)
        return deny("DISABLE", "the server disabled local scripts for this join");
    /* 3. WHITELIST. */
    if ((flags & OL_LUA_POLICY_WHITELIST) && !unlocked && !snapshot->listed(nm, sha))
        return deny("WHITELIST", "(name, sha256) is not in the server's script list");
    /* 4. SIGNATURE_REQUIRED. */
    if (flags & OL_LUA_POLICY_SIGNATURE_REQUIRED) {
        if (!snapshot->hasKey()) return deny("SIGNATURE_REQUIRED", "the policy carries no signing key");
        if (signature == nullptr) return deny("SIGNATURE_REQUIRED", "no detached signature");
        uint8_t raw[32];
        uint8_t msg[kScriptSignedMessageSize];
        if (!fromHex(sha, raw, 32) || !scriptSignedMessage(nm, raw, msg) ||
            !ed25519Verify(signature, snapshot->ext.key, msg, sizeof(msg)))
            return deny("SIGNATURE_REQUIRED", "the detached signature does not verify with the policy key");
    }
    /* 5. */
    return OL_OK;
}

ol_result checkScriptV1(const PolicySnapshot* snapshot, const char* name, const char* sha256Hex,
                        uint64_t nowUnixSeconds) noexcept {
    if (name == nullptr || sha256Hex == nullptr) return OL_ERR_INVALID_ARG;
    size_t nameLen = strnlen(name, 64);
    if (nameLen == 0 || nameLen > 63 || !isLowerSha256Hex(sha256Hex)) return OL_ERR_INVALID_ARG;
    if (snapshot == nullptr) return OL_OK;
    if (snapshot->listed(std::string_view(name, nameLen), std::string_view(sha256Hex, 64))) return OL_OK;
    if (snapshot->honouredUnlockScope(nowUnixSeconds) & OL_LUA_UNLOCK_LOCAL_SCRIPTS) return OL_OK;
    return OL_ERR_DENIED;
}

}
