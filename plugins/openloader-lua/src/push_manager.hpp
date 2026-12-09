/* SPDX-License-Identifier: LGPL-3.0-or-later
 * openloader-lua: what the plugin does with OL_EVENT_UI_PUSH and with a new
 * policy (docs/design/lua-ui-push.md sections 3.6, 3.7 and 5).
 *
 * The client core already admitted every event it raises. The plugin still
 * checks, before pushed code or data enters the sandbox:
 *  - the event says OL_UI_PUSH_SIGNED, and the Lua policy state is TRUSTED;
 *  - its own Ed25519 check of the policy body (verifyPolicyBody): the
 *    extension signature verifies with the body's SIGNING_KEY, whose SHA-256 is
 *    the body's keyFingerprint, and that key is the one getLuaPolicy reports;
 *  - listed (name, sha256 with OL_SCRIPT_UI_SANDBOX) or an honoured UI_PUSH
 *    unlock, and the size limits.
 * A new policy re-runs rules 3 and 4 for every held module and constants group:
 * the push signature stays valid only while the policy key is the key it was
 * verified with. */
#pragma once

#include "ui_sandbox.hpp"

#include <openloader/net.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace openloader::lua {

/* What the plugin reads of the policy through the Open API (net.h v1.1). */
struct PolicyView {
    bool joined = false;
    ol_lua_policy lua {};
    std::vector<ol_policy_script> scripts;
    std::vector<uint8_t> body; /* getServerPolicyBody */
};

/* The plugin's own Ed25519 verification of the policy body (see above). */
[[nodiscard]] bool verifyPolicyBody(const PolicyView& view) noexcept;

[[nodiscard]] bool listedForSandbox(const PolicyView& view, const std::string& name, const uint8_t sha256[32]);

class PushManager {
public:
    using LogSink = std::function<void(const std::string&)>;

    PushManager(SandboxHost& host, LogSink log) : host_(host), log_(std::move(log)) {}

    /* One OL_EVENT_UI_PUSH. True when it was applied. */
    bool onUiPush(const ol_event_ui_push& event, const PolicyView& view);
    /* OL_EVENT_SERVER_POLICY: returns how many held entries were removed. */
    size_t onPolicyChanged(const PolicyView& view);
    /* The join ended: everything pushed goes. */
    void joinEnded();

    [[nodiscard]] UiSandbox* sandbox() noexcept { return sandbox_.get(); }
    [[nodiscard]] size_t heldCount() const noexcept { return held_.size(); }
    [[nodiscard]] uint64_t refused() const noexcept { return refused_; }

private:
    struct Held {
        uint32_t op = 0;
        std::string name;
        uint8_t sha256[32] {};
        uint32_t size = 0;
        uint8_t key[32] {};
    };

    bool admissible(uint32_t op, const std::string& name, const uint8_t sha256[32], uint32_t size,
                    const uint8_t key[32], bool isSigned, const PolicyView& view, uint64_t heldAfter,
                    const char** reason) const;
    void refuse(const char* reason, const std::string& name, uint32_t updateId);
    void forget(uint32_t op, const std::string& name);

    SandboxHost& host_;
    LogSink log_;
    std::unique_ptr<UiSandbox> sandbox_;
    std::vector<Held> held_;
    uint64_t refused_ = 0;
};

}
