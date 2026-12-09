/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "push_manager.hpp"

#include "olw_crypto.h"
#include "olw_policy_ext.h"
#include "olw_wire.h"

#include <cstring>

namespace openloader::lua {

bool verifyPolicyBody(const PolicyView& view) noexcept {
    const std::vector<uint8_t>& b = view.body;
    if (b.size() < OLW_POLICY_FIXED_SIZE) return false;
    const uint32_t flags = olw_read_u32(b.data());
    const uint32_t scriptCount = olw_read_u32(b.data() + 28);
    size_t scriptStart = OLW_POLICY_FIXED_SIZE;
    if (flags & OL_POLICY_SIGNED) {
        if (b.size() < OLW_POLICY_FIXED_SIZE + 2u) return false;
        scriptStart = OLW_POLICY_FIXED_SIZE + 2u + olw_read_u16(b.data() + OLW_POLICY_FIXED_SIZE);
        if (scriptStart > b.size()) return false;
    }
    olnet::PolicySnapshot snap;
    const olnet::ServerPolicyConfig noPins; /* pins are the core's; this checks signatures only */
    if (!olnet::buildPolicySnapshot(b.data(), b.size(), scriptStart, scriptCount, noPins, snap)) return false;
    if ((snap.trustFlags & OL_POLICY_EXT_VERIFIED) == 0 || !snap.hasKey()) return false;
    return olnet::bytesEqual(snap.ext.key, view.lua.signingKey, 32);
}

bool listedForSandbox(const PolicyView& view, const std::string& name, const uint8_t sha256[32]) {
    char hex[65];
    olnet::toHex(sha256, 32, hex);
    for (const ol_policy_script& s : view.scripts) {
        if ((s.flags & OL_SCRIPT_UI_SANDBOX) == 0) continue;
        if (name == std::string(s.name, strnlen(s.name, sizeof(s.name))) && std::strncmp(s.sha256, hex, 65) == 0)
            return true;
    }
    return false;
}

bool PushManager::admissible(uint32_t op, const std::string& name, const uint8_t sha256[32], uint32_t size,
                             const uint8_t key[32], bool isSigned, const PolicyView& view, uint64_t heldAfter,
                             const char** reason) const {
    if (!view.joined) return (*reason = "not_joined"), false;
    if (!isSigned) return (*reason = "unsigned"), false;
    if (view.lua.state != OL_LUA_POLICY_TRUSTED) return (*reason = "policy_not_trusted"), false;
    if ((view.lua.flags & OL_LUA_POLICY_UI_PUSH) == 0) return (*reason = "policy_forbids_ui_push"), false;
    if (!verifyPolicyBody(view)) return (*reason = "policy_signature"), false;
    if (!olnet::bytesEqual(key, view.lua.signingKey, 32)) return (*reason = "signing_key_changed"), false;
    const bool listed = listedForSandbox(view, name, sha256);
    const bool unlocked = (view.lua.unlockScope & OL_LUA_UNLOCK_UI_PUSH) != 0;
    if (!listed && !unlocked) return (*reason = "not_listed"), false;
    if (op == OL_NET_UI_OP_MODULE && size > view.lua.maxModuleBytes) return (*reason = "module_too_large"), false;
    if (op == OL_NET_UI_OP_CONSTANTS && size > OL_NET_UI_MAX_CONSTANTS_BYTES)
        return (*reason = "constants_too_large"), false;
    if (heldAfter > view.lua.maxTotalBytes) return (*reason = "total_too_large"), false;
    return true;
}

void PushManager::refuse(const char* reason, const std::string& name, uint32_t updateId) {
    ++refused_;
    if (log_) {
        log_("openloader-lua event=ui_push_refused reason=" + std::string(reason) + " updateId=" +
             std::to_string(updateId) + " name=" + name);
    }
}

void PushManager::forget(uint32_t op, const std::string& name) {
    for (size_t i = 0; i < held_.size();) {
        if (held_[i].name == name && (op == 0 || held_[i].op == op))
            held_.erase(held_.begin() + (ptrdiff_t)i);
        else
            ++i;
    }
}

bool PushManager::onUiPush(const ol_event_ui_push& ev, const PolicyView& view) {
    const std::string name(ev.name, strnlen(ev.name, sizeof(ev.name)));
    if (!view.joined) {
        refuse("not_joined", name, ev.updateId);
        return false;
    }
    if (!sandbox_) {
        sandbox_ = UiSandbox::create(host_, UiSandbox::limitsFor(view.lua.instructionBudget, view.lua.memoryKiB));
        if (!sandbox_) {
            refuse("sandbox_unavailable", name, ev.updateId);
            return false;
        }
    }
    PushedUpdate u;
    u.op = ev.op;
    u.updateId = ev.updateId;
    u.flags = ev.flags;
    u.name = name;
    std::memcpy(u.sha256, ev.sha256, 32);

    if (ev.op == OL_NET_UI_OP_RESET) {
        sandbox_->reset();
        held_.clear();
        return true;
    }
    if (ev.op == OL_NET_UI_OP_UNLOAD) {
        sandbox_->unload(name);
        forget(OL_NET_UI_OP_MODULE, name);
        return true;
    }
    if (ev.op != OL_NET_UI_OP_MODULE && ev.op != OL_NET_UI_OP_CONSTANTS) {
        refuse("bad_op", name, ev.updateId);
        return false;
    }
    if (ev.size != 0 && ev.payload == nullptr) {
        refuse("no_payload", name, ev.updateId);
        return false;
    }
    /* The payload must hash to the announced SHA-256 (the core checked; this is
     * the plugin's own copy). */
    uint8_t digest[32];
    olnet::sha256(ev.payload, ev.size, digest);
    if (ev.size != 0 && !olnet::bytesEqual(digest, ev.sha256, 32)) {
        refuse("sha256_mismatch", name, ev.updateId);
        return false;
    }
    uint64_t after = ev.size;
    for (const Held& h : held_) {
        if (!(h.op == ev.op && h.name == name)) after += h.size;
    }
    const char* reason = nullptr;
    if (!admissible(ev.op, name, ev.sha256, ev.size, view.lua.signingKey, (ev.flags & OL_UI_PUSH_SIGNED) != 0, view,
                    after, &reason)) {
        refuse(reason, name, ev.updateId);
        return false;
    }
    u.payload.assign(static_cast<const uint8_t*>(ev.payload), static_cast<const uint8_t*>(ev.payload) + ev.size);
    if (!sandbox_->apply(u)) return false;
    if (ev.op == OL_NET_UI_OP_CONSTANTS && !sandbox_->hasConstants(name)) return false;
    forget(ev.op, name);
    Held h;
    h.op = ev.op;
    h.name = name;
    std::memcpy(h.sha256, ev.sha256, 32);
    h.size = ev.size;
    std::memcpy(h.key, view.lua.signingKey, 32);
    held_.push_back(h);
    return true;
}

size_t PushManager::onPolicyChanged(const PolicyView& view) {
    if (!sandbox_) {
        held_.clear();
        return 0;
    }
    size_t removed = 0;
    std::vector<Held> keep;
    uint64_t total = 0;
    for (const Held& h : held_) {
        const char* reason = nullptr;
        if (admissible(h.op, h.name, h.sha256, h.size, h.key, true, view, total + h.size, &reason)) {
            keep.push_back(h);
            total += h.size;
            continue;
        }
        ++removed;
        if (h.op == OL_NET_UI_OP_MODULE)
            sandbox_->unload(h.name);
        else
            sandbox_->removeConstants(h.name);
        if (log_) {
            log_("openloader-lua event=ui_push_unloaded reason=" + std::string(reason) + " name=" + h.name +
                 " cause=new_policy");
        }
    }
    held_ = std::move(keep);
    return removed;
}

void PushManager::joinEnded() {
    held_.clear();
    sandbox_.reset();
}

}
