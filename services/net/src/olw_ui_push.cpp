/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "olw_ui_push.h"

#include "olw_crypto.h"
#include "olw_wire.h"

#include <cmath>
#include <cstring>

namespace openloader::olnet {

bool validUiModuleName(const char name[64]) noexcept {
    size_t len = strnlen(name, 64);
    if (len == 0 || len > OL_NET_UI_PUSH_NAME_MAX || name[0] == '.') return false;
    for (size_t i = 0; i < len; ++i) {
        char c = name[i];
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.';
        if (!ok) return false;
    }
    for (size_t i = len; i < 64; ++i) {
        if (name[i] != '\0') return false; /* NUL-padded: nothing after the terminator */
    }
    return true;
}

bool parseUiPushHeader(const uint8_t* body, size_t bodyLen, UiPushHeader& out, const char** reason) noexcept {
    auto bad = [&](const char* why) {
        if (reason) *reason = why;
        return false;
    };
    if (body == nullptr || bodyLen < OL_NET_UI_PUSH_HEADER_SIZE) return bad("short_header");
    if (std::memcmp(body, OL_NET_UI_PUSH_MAGIC, 4) != 0) return bad("bad_magic");
    UiPushHeader h;
    h.version = body[4];
    h.op = body[5];
    h.flags = olw_read_u16(body + 6);
    h.policyVersion = olw_read_u32(body + 8);
    h.updateId = olw_read_u32(body + 12);
    h.totalLength = olw_read_u32(body + 16);
    h.offset = olw_read_u32(body + 20);
    std::memcpy(h.name, body + 24, 64);
    std::memcpy(h.sha256, body + 88, 32);
    std::memcpy(h.signature, body + 120, 64);
    h.data = body + OL_NET_UI_PUSH_HEADER_SIZE;
    h.dataLength = (uint32_t)(bodyLen - OL_NET_UI_PUSH_HEADER_SIZE);

    if (h.version != OL_NET_UI_PUSH_VERSION) return bad("bad_version");
    if (h.op < OL_NET_UI_OP_MODULE || h.op > OL_NET_UI_OP_RESET) return bad("bad_op");
    if ((h.flags & ~(uint16_t)OL_NET_UI_FLAG_REPLACE) != 0) return bad("bad_flags");

    if (h.op == OL_NET_UI_OP_RESET) {
        if (!allZero(reinterpret_cast<const uint8_t*>(h.name), 64)) return bad("bad_name");
    } else if (!validUiModuleName(h.name)) {
        return bad("bad_name");
    }

    if (h.op == OL_NET_UI_OP_UNLOAD || h.op == OL_NET_UI_OP_RESET) {
        if (h.totalLength != 0 || h.offset != 0 || h.dataLength != 0) return bad("removal_carries_data");
    } else if (h.op == OL_NET_UI_OP_MODULE) {
        if (h.totalLength > OL_NET_UI_MODULE_MAX) return bad("too_large");
    } else if (h.totalLength > OL_NET_UI_MAX_CONSTANTS_BYTES) {
        return bad("too_large");
    }
    if (h.totalLength == 0 && !allZero(h.sha256, 32)) return bad("bad_sha256");
    if ((uint64_t)h.offset + (uint64_t)h.dataLength > (uint64_t)h.totalLength) return bad("bad_range");

    out = h;
    return true;
}

void uiPushSignedMessage(const UiPushHeader& h, uint8_t out[kUiPushSignedMessageSize]) noexcept {
    std::memcpy(out, OL_NET_UI_PUSH_SIG_CONTEXT, 20);
    out[20] = h.version;
    out[21] = h.op;
    olw_write_u16(out + 22, h.flags);
    olw_write_u32(out + 24, h.policyVersion);
    olw_write_u32(out + 28, h.updateId);
    olw_write_u32(out + 32, h.totalLength);
    std::memcpy(out + 36, h.name, 64);
    std::memcpy(out + 100, h.sha256, 32);
}

bool uiPushSignatureValid(const UiPushHeader& h, const PolicySnapshot* policy) noexcept {
    if (policy == nullptr || !policy->hasKey()) return false;
    if (allZero(h.signature, 64)) return false;
    if (policy->luaState() < OL_LUA_POLICY_VERIFIED) return false;
    uint8_t msg[kUiPushSignedMessageSize];
    uiPushSignedMessage(h, msg);
    return ed25519Verify(h.signature, policy->ext.key, msg, sizeof(msg));
}

/* ---- Constants and module source ----------------------------------------- */

namespace {

bool validUtf8(const uint8_t* p, size_t n) noexcept {
    size_t i = 0;
    while (i < n) {
        uint8_t c = p[i];
        if (c < 0x80) {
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

bool constKeyChar(uint8_t c) noexcept {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
}

}

bool validUiModuleSource(const uint8_t* payload, size_t size, const char** reason) noexcept {
    if (size >= 1 && payload[0] == 0x1B) { /* LUA_SIGNATURE starts with ESC */
        if (reason) *reason = "bytecode";
        return false;
    }
    if (!validUtf8(payload, size)) {
        if (reason) *reason = "not_utf8";
        return false;
    }
    return true;
}

bool parseUiConstants(const uint8_t* payload, size_t size, std::vector<UiConstant>& out, const char** reason) noexcept {
    auto bad = [&](const char* why) {
        if (reason) *reason = why;
        return false;
    };
    try {
        if (payload == nullptr || size < 4) return bad("short_constants");
        uint32_t count = olw_read_u32(payload);
        if (count > OL_NET_UI_CONST_MAX) return bad("too_many_constants");
        std::vector<UiConstant> list;
        list.reserve(count);
        uint64_t off = 4;
        for (uint32_t i = 0; i < count; ++i) {
            if (off + 8 > size) return bad("truncated_constant");
            UiConstant c;
            c.type = payload[off];
            uint8_t keyLen = payload[off + 1];
            uint16_t reserved = olw_read_u16(payload + off + 2);
            uint64_t valueLen = olw_read_u32(payload + off + 4);
            off += 8;
            if (reserved != 0) return bad("constant_reserved");
            if (keyLen < 1 || keyLen > 63) return bad("bad_constant_key");
            if (off + keyLen + valueLen > size) return bad("truncated_constant");
            for (size_t k = 0; k < keyLen; ++k) {
                if (!constKeyChar(payload[off + k])) return bad("bad_constant_key");
            }
            c.key.assign(reinterpret_cast<const char*>(payload + off), keyLen);
            off += keyLen;
            const uint8_t* v = payload + off;
            switch (c.type) {
            case OL_NET_UI_CONST_BOOL:
                if (valueLen != 1 || v[0] > 1) return bad("bad_constant_value");
                c.boolean = v[0] == 1;
                break;
            case OL_NET_UI_CONST_INT:
                if (valueLen != 8) return bad("bad_constant_value");
                c.integer = (int64_t)olw_read_u64(v);
                break;
            case OL_NET_UI_CONST_NUMBER: {
                if (valueLen != 8) return bad("bad_constant_value");
                uint64_t bits = olw_read_u64(v);
                double d;
                std::memcpy(&d, &bits, sizeof(d));
                if (!std::isfinite(d)) return bad("constant_not_finite");
                c.number = d;
                break;
            }
            case OL_NET_UI_CONST_STRING:
                if (valueLen > 4096 || !validUtf8(v, (size_t)valueLen)) return bad("bad_constant_value");
                c.text.assign(reinterpret_cast<const char*>(v), (size_t)valueLen);
                break;
            case OL_NET_UI_CONST_COLOR:
                if (valueLen != 4) return bad("bad_constant_value");
                c.color = olw_read_u32(v);
                break;
            default:
                return bad("bad_constant_type");
            }
            off += valueLen;
            for (const UiConstant& e : list) {
                if (e.key == c.key) return bad("duplicate_constant_key");
            }
            list.push_back(std::move(c));
        }
        if (off != size) return bad("trailing_constant_bytes");
        out = std::move(list);
        return true;
    } catch (...) {
        return bad("internal");
    }
}

/* ---- Reassembly ---------------------------------------------------------- */

UiPushReassembler::Feed UiPushReassembler::feed(const UiPushHeader& h, uint64_t nowMs, const char** reason) noexcept {
    auto drop = [&](const char* why) {
        if (reason) *reason = why;
        return Feed::Dropped;
    };
    if (reason) *reason = nullptr;
    expire(nowMs);
    if (h.offset == 0) {
        /* A new update. Replays (ids not above the last admitted) are dropped and
         * leave any unfinished update alone. */
        if (h.updateId <= lastAdmitted_) return drop("replay");
        discard();
        try {
            buf_.assign(h.totalLength, 0);
        } catch (...) {
            discard();
            return drop("internal");
        }
        head_ = h;
        head_.data = nullptr;
        head_.dataLength = 0;
        active_ = true;
        complete_ = false;
        received_ = 0;
        startedMs_ = nowMs;
    } else {
        if (!active_) return drop("no_update_in_flight");
        const bool same = h.updateId == head_.updateId && h.op == head_.op && h.flags == head_.flags &&
                          h.policyVersion == head_.policyVersion && h.totalLength == head_.totalLength &&
                          std::memcmp(h.name, head_.name, 64) == 0 && std::memcmp(h.sha256, head_.sha256, 32) == 0 &&
                          std::memcmp(h.signature, head_.signature, 64) == 0;
        if (!same || h.offset != received_) {
            discard();
            return drop(same ? "out_of_order" : "fragment_mismatch");
        }
    }
    if (h.dataLength > 0) std::memcpy(buf_.data() + h.offset, h.data, h.dataLength);
    received_ += h.dataLength;
    if (received_ < head_.totalLength) return Feed::Incomplete;

    uint8_t digest[32];
    sha256(buf_.data(), buf_.size(), digest);
    if (head_.totalLength != 0 && !bytesEqual(digest, head_.sha256, 32)) {
        discard();
        return drop("sha256_mismatch");
    }
    complete_ = true;
    return Feed::Complete;
}

UiUpdate UiPushReassembler::take() noexcept {
    UiUpdate u;
    if (!complete_) return u;
    u.header = head_;
    u.payload = std::move(buf_);
    buf_.clear();
    active_ = false;
    complete_ = false;
    received_ = 0;
    return u;
}

bool UiPushReassembler::expire(uint64_t nowMs) noexcept {
    if (active_ && !complete_ && nowMs - startedMs_ > kTimeoutMs) {
        discard();
        return true;
    }
    return false;
}

void UiPushReassembler::discard() noexcept {
    active_ = false;
    complete_ = false;
    buf_.clear();
    buf_.shrink_to_fit();
    received_ = 0;
    head_ = {};
}

void UiPushReassembler::resetJoin() noexcept {
    discard();
    lastAdmitted_ = 0;
}

void UiPushReassembler::markAdmitted(uint32_t updateId) noexcept {
    if (updateId > lastAdmitted_) lastAdmitted_ = updateId;
}

/* ---- Admission ----------------------------------------------------------- */

namespace {

/* Rules 3 and 4 for pushed code and data (MODULE, CONSTANTS). heldBytesAfter is
 * the total of everything held once this update is in place. */
UiAdmission admitCode(const UiPushHeader& h, uint32_t size, const PolicySnapshot* policy,
                      uint64_t heldBytesAfter, uint64_t nowUnixSeconds) noexcept {
    UiAdmission a;
    const bool isSigned = uiPushSignatureValid(h, policy);
    if (!isSigned) {
        a.reason = allZero(h.signature, 64) ? "unsigned" : "bad_signature";
        return a;
    }
    if (policy->luaState() != OL_LUA_POLICY_TRUSTED) {
        a.reason = "policy_not_trusted";
        return a;
    }
    uint32_t flags = OL_UI_PUSH_SIGNED;
    char shaHex[65];
    toHex(h.sha256, 32, shaHex);
    const bool listed = policy->listed(std::string_view(h.name, strnlen(h.name, 64)), std::string_view(shaHex, 64),
                                       OL_SCRIPT_UI_SANDBOX);
    const bool unlocked = (policy->honouredUnlockScope(nowUnixSeconds) & OL_LUA_UNLOCK_UI_PUSH) != 0;
    if (listed) flags |= OL_UI_PUSH_LISTED;
    if (!listed && !unlocked) {
        a.reason = "not_listed";
        return a;
    }
    if (h.op == OL_NET_UI_OP_MODULE && size > policy->clampedMaxModule()) {
        a.reason = "module_too_large";
        return a;
    }
    if (h.op == OL_NET_UI_OP_CONSTANTS && size > OL_NET_UI_MAX_CONSTANTS_BYTES) {
        a.reason = "constants_too_large";
        return a;
    }
    if (heldBytesAfter > policy->clampedMaxTotal()) {
        a.reason = "total_too_large";
        return a;
    }
    if (h.flags & OL_NET_UI_FLAG_REPLACE) flags |= OL_UI_PUSH_REPLACE;
    a.admitted = true;
    a.flags = flags;
    return a;
}

bool rulesOneTwo(const PolicySnapshot* policy, bool joined, const ServerPolicyConfig& config,
                 const char** reason) noexcept {
    if (!config.allowUiPush) {
        *reason = "ui_push_not_allowed";
        return false;
    }
    if (!joined || policy == nullptr) {
        *reason = "no_policy";
        return false;
    }
    if ((policy->capabilities & OL_POLICY_CAP_UI_UPDATE) == 0 || !policy->hasLua() ||
        (policy->ext.lua.flags & OL_LUA_POLICY_UI_PUSH) == 0) {
        *reason = "policy_forbids_ui_push";
        return false;
    }
    return true;
}

}

uint64_t UiPushHeld::totalBytes() const noexcept {
    uint64_t t = 0;
    for (const Entry& e : entries_) t += e.size;
    return t;
}

UiAdmission UiPushHeld::admit(const UiUpdate& update, const PolicySnapshot* policy, bool joined,
                              const ServerPolicyConfig& config, uint64_t nowUnixSeconds) const noexcept {
    UiAdmission a;
    const UiPushHeader& h = update.header;
    if (!rulesOneTwo(policy, joined, config, &a.reason)) return a;
    if (h.policyVersion != policy->policyVersion) {
        a.reason = "policy_version";
        return a;
    }
    if (h.op == OL_NET_UI_OP_UNLOAD || h.op == OL_NET_UI_OP_RESET) {
        a.admitted = true;
        return a;
    }

    /* Payload format: source text for MODULE, a valid table for CONSTANTS. */
    if (h.op == OL_NET_UI_OP_MODULE) {
        if (!validUiModuleSource(update.payload.data(), update.payload.size(), &a.reason)) return a;
    } else {
        std::vector<UiConstant> parsed;
        if (!parseUiConstants(update.payload.data(), update.payload.size(), parsed, &a.reason)) return a;
    }

    /* Rule 5 and the held total after this update. */
    uint64_t after = 0;
    bool held = false;
    for (const Entry& e : entries_) {
        const bool sameName = std::memcmp(e.header.name, h.name, 64) == 0;
        if (sameName && e.op == h.op) {
            held = true;
            continue; /* replaced */
        }
        after += e.size;
    }
    after += update.payload.size();
    if (h.op == OL_NET_UI_OP_MODULE && held && (h.flags & OL_NET_UI_FLAG_REPLACE) == 0) {
        a.reason = "module_already_held";
        return a;
    }
    return admitCode(h, (uint32_t)update.payload.size(), policy, after, nowUnixSeconds);
}

void UiPushHeld::apply(const UiUpdate& update) noexcept {
    const UiPushHeader& h = update.header;
    try {
        if (h.op == OL_NET_UI_OP_RESET) {
            entries_.clear();
            return;
        }
        if (h.op == OL_NET_UI_OP_UNLOAD) {
            for (size_t i = 0; i < entries_.size();) {
                if (entries_[i].op == OL_NET_UI_OP_MODULE && std::memcmp(entries_[i].header.name, h.name, 64) == 0)
                    entries_.erase(entries_.begin() + (ptrdiff_t)i);
                else
                    ++i;
            }
            return;
        }
        for (Entry& e : entries_) {
            if (e.op == h.op && std::memcmp(e.header.name, h.name, 64) == 0) {
                e.header = h;
                e.size = (uint32_t)update.payload.size();
                return;
            }
        }
        Entry e;
        e.op = h.op;
        e.header = h;
        e.size = (uint32_t)update.payload.size();
        entries_.push_back(e);
    } catch (...) {
    }
}

size_t UiPushHeld::revalidate(const PolicySnapshot* policy, bool joined, const ServerPolicyConfig& config,
                              uint64_t nowUnixSeconds) noexcept {
    const char* why = nullptr;
    if (!rulesOneTwo(policy, joined, config, &why)) {
        size_t n = entries_.size();
        entries_.clear();
        return n;
    }
    size_t dropped = 0;
    std::vector<Entry> keep;
    uint64_t total = 0;
    for (const Entry& e : entries_) {
        UiPushHeader h = e.header;
        /* The held content was admitted under the policy version it named; the
         * signature binds that version, so it is checked as signed. */
        UiAdmission a = admitCode(h, e.size, policy, total + e.size, nowUnixSeconds);
        if (a.admitted) {
            try {
                keep.push_back(e);
            } catch (...) {
            }
            total += e.size;
        } else {
            ++dropped;
        }
    }
    entries_ = std::move(keep);
    return dropped;
}

}
