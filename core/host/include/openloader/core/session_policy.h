// SPDX-License-Identifier: MIT
#pragma once

#include <openloader/session_policy.h>

#include <cstdint>

namespace openloader::core {

struct ServerPolicyOverride {
	bool joined               = false;
	bool serverAllowsDevTools = false;
};

[[nodiscard]] inline constexpr ol_session_policy DefaultSessionPolicy() noexcept {
	return ol_session_policy {
		OL_SESSION_POLICY_V1_SIZE,
		static_cast<uint32_t>(OL_SESSION_MODE_SINGLE_PLAYER),
		1u,
		0u,
		{0u, 0u},
		OL_POLICY_ALLOW_ALL_DEV,
	};
}

[[nodiscard]] inline ol_session_policy ResolveSessionPolicy(const ol_session_policy*    attachPolicy,
                                                            const ServerPolicyOverride* serverOverride,
                                                            bool                        localAllowDevTools) noexcept {
	ol_session_policy out = DefaultSessionPolicy();

	if (attachPolicy != nullptr) {
		out.sessionMode   = attachPolicy->sessionMode;
		out.allowDevTools = attachPolicy->allowDevTools ? 1u : 0u;
		out.serverManaged = attachPolicy->serverManaged ? 1u : 0u;
		out.policyFlags   = attachPolicy->policyFlags & OL_POLICY_ALLOW_ALL_DEV;

		const bool invalidMode     = out.sessionMode > static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED);
		const bool mismatchManaged = (out.sessionMode == static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED))
		                             != (out.serverManaged == 1u);
		if (invalidMode || mismatchManaged) {
			out.sessionMode   = static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED);
			out.serverManaged = 1u;
			out.allowDevTools = 0u;
			out.policyFlags   = 0u;
		}
		if (out.allowDevTools == 0u) {
			out.policyFlags = 0u;
		}
	}

	if (serverOverride != nullptr && serverOverride->joined) {
		out.sessionMode   = static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED);
		out.serverManaged = 1u;
		if (!serverOverride->serverAllowsDevTools) {
			out.allowDevTools = 0u;
			out.policyFlags   = 0u;
		}
	}

	if (!localAllowDevTools) {
		out.allowDevTools = 0u;
		out.policyFlags   = 0u;
	}

	out.structSize  = OL_SESSION_POLICY_V1_SIZE;
	out.reserved[0] = 0u;
	out.reserved[1] = 0u;
	out.policyFlags &= OL_POLICY_ALLOW_ALL_DEV;
	if (out.allowDevTools == 0u) {
		out.policyFlags = 0u;
	}
	return out;
}

[[nodiscard]] inline bool PolicyAllowsConsoleExec(const ol_session_policy& p) noexcept {
	return p.allowDevTools != 0u && (p.policyFlags & OL_POLICY_ALLOW_CONSOLE_EXEC) != 0u;
}

[[nodiscard]] inline bool PolicyAllowsDebugMode(const ol_session_policy& p) noexcept {
	return p.allowDevTools != 0u && (p.policyFlags & OL_POLICY_ALLOW_DEBUG_MODE) != 0u;
}

[[nodiscard]] inline bool PolicyAllowsDevPlugins(const ol_session_policy& p) noexcept {
	return p.allowDevTools != 0u && (p.policyFlags & OL_POLICY_ALLOW_DEV_PLUGINS) != 0u;
}

}
