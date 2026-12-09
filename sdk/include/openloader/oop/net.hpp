/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2026 WyrdGames / D2R-OpenLoader contributors
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

/*
 * <openloader/oop/net.hpp> - OOP v1.1: C++20 wrappers of <openloader/net.h>.
 *
 * Additive to the Wave 1 OOP layer. Header only, no exceptions thrown and no RTTI
 * used: every fallible call returns Result or Expected<T>. The v1.1 functions
 * (getServerPolicyBody .. getEndpoint) are reached only when the provider's table
 * is long enough (structSize) and the slot is filled; otherwise they answer
 * ErrorCode::Unsupported, so a plugin built against v1.1 runs on a v1 core.
 *
 *   auto net = openloader::Net::query(core);
 *   if (net && net.value().hasV1_1()) {
 *       auto lua = net.value().luaPolicy();
 *       if (lua && lua.value().trusted()) { ... }
 *   }
 */

#ifndef OPENLOADER_OOP_NET_HPP
#define OPENLOADER_OOP_NET_HPP

#include <openloader/net.h>
#include <openloader/oop/core.hpp>
#include <openloader/oop/expected.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace openloader {

/* The client's view of the LUA record and its trust (ol_lua_policy). */
class LuaPolicy {
public:
    LuaPolicy() noexcept { std::memset(&raw_, 0, sizeof(raw_)); raw_.structSize = sizeof(raw_); }
    explicit LuaPolicy(const ol_lua_policy& raw) noexcept : raw_(raw) {}

    [[nodiscard]] const ol_lua_policy& raw() const noexcept { return raw_; }
    [[nodiscard]] ol_lua_policy_state_t state() const noexcept {
        return static_cast<ol_lua_policy_state_t>(raw_.state);
    }
    /* A LUA record is in effect (any state but NONE). */
    [[nodiscard]] bool present() const noexcept { return raw_.state != OL_LUA_POLICY_NONE; }
    /* The policy's signature verified (VERIFIED or TRUSTED). */
    [[nodiscard]] bool verified() const noexcept { return raw_.state >= OL_LUA_POLICY_VERIFIED; }
    /* Verified and the key pinned locally: the only state that grants. */
    [[nodiscard]] bool trusted() const noexcept { return raw_.state == OL_LUA_POLICY_TRUSTED; }
    [[nodiscard]] uint32_t flags() const noexcept { return raw_.flags; }
    [[nodiscard]] bool has(uint32_t luaPolicyFlag) const noexcept { return (raw_.flags & luaPolicyFlag) == luaPolicyFlag; }
    [[nodiscard]] bool whitelist() const noexcept { return has(OL_LUA_POLICY_WHITELIST); }
    [[nodiscard]] bool signatureRequired() const noexcept { return has(OL_LUA_POLICY_SIGNATURE_REQUIRED); }
    [[nodiscard]] bool uiPush() const noexcept { return has(OL_LUA_POLICY_UI_PUSH); }
    [[nodiscard]] bool hotReload() const noexcept { return has(OL_LUA_POLICY_HOT_RELOAD); }
    [[nodiscard]] bool disabled() const noexcept { return has(OL_LUA_POLICY_DISABLE); }
    /* OL_LUA_UNLOCK_* honoured now (the core re-checks the expiry per read). */
    [[nodiscard]] uint32_t unlockScope() const noexcept { return raw_.unlockScope; }
    [[nodiscard]] uint64_t unlockNotAfter() const noexcept { return raw_.unlockNotAfter; }
    [[nodiscard]] uint32_t maxModuleBytes() const noexcept { return raw_.maxModuleBytes; }
    [[nodiscard]] uint32_t maxTotalBytes() const noexcept { return raw_.maxTotalBytes; }
    [[nodiscard]] uint32_t instructionBudget() const noexcept { return raw_.instructionBudget; }
    [[nodiscard]] uint32_t memoryKiB() const noexcept { return raw_.memoryKiB; }
    [[nodiscard]] std::span<const uint8_t, 32> signingKey() const noexcept {
        return std::span<const uint8_t, 32>(raw_.signingKey, 32);
    }
    [[nodiscard]] bool hasSigningKey() const noexcept {
        uint8_t acc = 0;
        for (uint8_t b : raw_.signingKey) acc |= b;
        return acc != 0;
    }

private:
    ol_lua_policy raw_;
};

/* A read-only view of an OL_EVENT_UI_PUSH payload. Valid only during the event
 * callback, like the event itself: copy what you keep. */
class UiPushEvent {
public:
    explicit UiPushEvent(const ol_event_ui_push& e) noexcept : e_(&e) {}

    /* Null when the event is not a complete ol_event_ui_push. */
    [[nodiscard]] static const ol_event_ui_push* cast(const ol_event* ev) noexcept {
        if (ev == nullptr || ev->eventId != OL_EVENT_UI_PUSH || ev->structSize < sizeof(ol_event_ui_push))
            return nullptr;
        return reinterpret_cast<const ol_event_ui_push*>(ev);
    }

    [[nodiscard]] const ol_event_ui_push& raw() const noexcept { return *e_; }
    [[nodiscard]] uint32_t op() const noexcept { return e_->op; }
    [[nodiscard]] bool isModule() const noexcept { return e_->op == OL_NET_UI_OP_MODULE; }
    [[nodiscard]] bool isConstants() const noexcept { return e_->op == OL_NET_UI_OP_CONSTANTS; }
    [[nodiscard]] bool isUnload() const noexcept { return e_->op == OL_NET_UI_OP_UNLOAD; }
    [[nodiscard]] bool isReset() const noexcept { return e_->op == OL_NET_UI_OP_RESET; }
    [[nodiscard]] uint32_t updateId() const noexcept { return e_->updateId; }
    [[nodiscard]] uint32_t flags() const noexcept { return e_->flags; }
    [[nodiscard]] bool isSigned() const noexcept { return (e_->flags & OL_UI_PUSH_SIGNED) != 0; }
    [[nodiscard]] bool isListed() const noexcept { return (e_->flags & OL_UI_PUSH_LISTED) != 0; }
    [[nodiscard]] bool replaces() const noexcept { return (e_->flags & OL_UI_PUSH_REPLACE) != 0; }
    [[nodiscard]] std::string_view name() const noexcept {
        return std::string_view(e_->name, strnlen(e_->name, sizeof(e_->name)));
    }
    [[nodiscard]] std::span<const uint8_t> payload() const noexcept {
        if (e_->payload == nullptr || e_->size == 0) return {};
        return std::span<const uint8_t>(static_cast<const uint8_t*>(e_->payload), e_->size);
    }
    [[nodiscard]] std::string_view payloadText() const noexcept {
        auto p = payload();
        return std::string_view(reinterpret_cast<const char*>(p.data()), p.size());
    }
    [[nodiscard]] std::span<const uint8_t, 32> sha256() const noexcept {
        return std::span<const uint8_t, 32>(e_->sha256, 32);
    }

private:
    const ol_event_ui_push* e_;
};

/* The net table (OL_SERVICE_NET), v1 and v1.1. */
class Net {
public:
    Net() noexcept = default;
    Net(ol_plugin self, const ol_net_api* api) noexcept : self_(self), api_(api) {}

    [[nodiscard]] static Expected<Net> query(const Core& core) noexcept {
        auto t = core.queryService<ol_net_api>(OL_SERVICE_NET, OL_NET_VERSION);
        if (!t) return t.error();
        if (t.value() == nullptr) return ErrorCode::Unavailable;
        return Net(core.self(), t.value());
    }

    [[nodiscard]] const ol_net_api* raw() const noexcept { return api_; }
    [[nodiscard]] bool valid() const noexcept { return api_ != nullptr; }

    /* The provider fills every v1.1 slot (structSize reaches getEndpoint). */
    [[nodiscard]] bool hasV1_1() const noexcept {
        return has(offsetof(ol_net_api, getServerPolicyBody)) && has(offsetof(ol_net_api, getLuaPolicy)) &&
               has(offsetof(ol_net_api, checkLuaScript)) && has(offsetof(ol_net_api, getEndpoint)) &&
               api_->getServerPolicyBody != nullptr && api_->getLuaPolicy != nullptr &&
               api_->checkLuaScript != nullptr && api_->getEndpoint != nullptr;
    }

    /* -- v1 ------------------------------------------------------------------ */

    [[nodiscard]] Expected<ol_join_status> joinStatus() const noexcept {
        ol_join_status s {};
        s.structSize = sizeof(s);
        if (!slot(offsetof(ol_net_api, getJoinStatus), &ol_net_api::getJoinStatus)) return ErrorCode::Unsupported;
        ol_result r = api_->getJoinStatus(self_, &s);
        return Expected<ol_join_status>::fromResult(r, s);
    }

    [[nodiscard]] Expected<ol_server_policy> serverPolicy() const noexcept {
        ol_server_policy p {};
        p.structSize = sizeof(p);
        if (!slot(offsetof(ol_net_api, getServerPolicy), &ol_net_api::getServerPolicy)) return ErrorCode::Unsupported;
        ol_result r = api_->getServerPolicy(self_, &p);
        return Expected<ol_server_policy>::fromResult(r, p);
    }

    [[nodiscard]] Expected<std::vector<ol_policy_script>> policyScripts() const {
        if (!slot(offsetof(ol_net_api, enumPolicyScripts), &ol_net_api::enumPolicyScripts))
            return ErrorCode::Unsupported;
        uint32_t count = 0;
        ol_result r = api_->enumPolicyScripts(self_, nullptr, 0, &count);
        if (OL_FAILED(r) && r != OL_ERR_BUFFER_TOO_SMALL) return errorCodeFromResult(r);
        std::vector<ol_policy_script> out(count);
        for (auto& s : out) s.structSize = sizeof(ol_policy_script);
        if (count == 0) return out;
        r = api_->enumPolicyScripts(self_, out.data(), count, &count);
        if (OL_FAILED(r)) return errorCodeFromResult(r);
        out.resize(count);
        return out;
    }

    Result checkScript(const char* name, const char* sha256Hex) const noexcept {
        if (!slot(offsetof(ol_net_api, checkScript), &ol_net_api::checkScript)) return Result(OL_ERR_UNSUPPORTED);
        return Result(api_->checkScript(self_, name, sha256Hex));
    }

    /* -- v1.1 ---------------------------------------------------------------- */

    /* The raw type 16 body of the policy in effect. */
    [[nodiscard]] Expected<std::vector<uint8_t>> serverPolicyBody() const {
        if (!slot(offsetof(ol_net_api, getServerPolicyBody), &ol_net_api::getServerPolicyBody))
            return ErrorCode::Unsupported;
        size_t needed = 0;
        ol_result r = api_->getServerPolicyBody(self_, nullptr, 0, &needed);
        if (OL_FAILED(r) && r != OL_ERR_BUFFER_TOO_SMALL) return errorCodeFromResult(r);
        std::vector<uint8_t> body(needed);
        if (needed == 0) return body;
        r = api_->getServerPolicyBody(self_, body.data(), body.size(), &needed);
        if (OL_FAILED(r)) return errorCodeFromResult(r);
        body.resize(needed);
        return body;
    }

    [[nodiscard]] Expected<LuaPolicy> luaPolicy() const noexcept {
        if (!slot(offsetof(ol_net_api, getLuaPolicy), &ol_net_api::getLuaPolicy)) return ErrorCode::Unsupported;
        ol_lua_policy p {};
        p.structSize = sizeof(p);
        ol_result r = api_->getLuaPolicy(self_, &p);
        if (OL_FAILED(r)) return errorCodeFromResult(r);
        return LuaPolicy(p);
    }

    /* OK, or Denied (the core recorded a detail line naming the rule). signature:
     * the script's detached 64-byte signature, or empty. */
    Result checkLuaScript(const char* name, const char* sha256Hex,
                          std::span<const uint8_t> signature = {}) const noexcept {
        if (!slot(offsetof(ol_net_api, checkLuaScript), &ol_net_api::checkLuaScript))
            return Result(OL_ERR_UNSUPPORTED);
        if (!signature.empty() && signature.size() != 64) return Result(OL_ERR_INVALID_ARG);
        return Result(api_->checkLuaScript(self_, name, sha256Hex, signature.empty() ? nullptr : signature.data()));
    }

    /* The wss:// URL of a named server endpoint of this join. */
    [[nodiscard]] Expected<std::string> endpoint(const char* name) const {
        if (!slot(offsetof(ol_net_api, getEndpoint), &ol_net_api::getEndpoint)) return ErrorCode::Unsupported;
        size_t needed = 0;
        ol_result r = api_->getEndpoint(self_, name, nullptr, 0, &needed);
        if (OL_FAILED(r) && r != OL_ERR_BUFFER_TOO_SMALL) return errorCodeFromResult(r);
        std::string buf(needed, '\0');
        r = api_->getEndpoint(self_, name, buf.data(), buf.size() + 1, &needed);
        if (OL_FAILED(r)) return errorCodeFromResult(r);
        buf.resize(needed);
        return buf;
    }

private:
    [[nodiscard]] bool has(size_t offset) const noexcept {
        return api_ != nullptr && (size_t)api_->structSize >= offset + sizeof(void (*)(void));
    }
    /* The table is long enough for the member, and only then is it read. */
    template <typename Fn>
    [[nodiscard]] bool slot(size_t offset, Fn ol_net_api::*member) const noexcept {
        return has(offset) && api_->*member != nullptr;
    }

    ol_plugin self_ {};
    const ol_net_api* api_ = nullptr;
};

} // namespace openloader

#endif
