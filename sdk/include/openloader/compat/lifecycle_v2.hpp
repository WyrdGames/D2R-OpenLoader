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

// <openloader/compat/lifecycle_v2.hpp> - OpenLoader additive ABI v2 extension for D2RL::LifecycleService.

#ifndef OPENLOADER_SDK_COMPAT_LIFECYCLE_V2_HPP
#define OPENLOADER_SDK_COMPAT_LIFECYCLE_V2_HPP

#if !defined(_WIN32) && !defined(_MSC_VER) && !defined(__cdecl)
#  define __cdecl
#  define OL_LIFECYCLE_V2_UNDEF_CDECL_ 1
#endif

#include <D2RLPlugin/lifecycle_events.h>

#if defined(OL_LIFECYCLE_V2_UNDEF_CDECL_)
#  undef __cdecl
#  undef OL_LIFECYCLE_V2_UNDEF_CDECL_
#endif

#include <openloader/session_policy.h>

#include <cstddef>
#include <cstdint>
#include <type_traits>

#if defined(_WIN32) || defined(_MSC_VER)
#  define OL_LIFECYCLE_V2_CALL_ __cdecl
#else
#  define OL_LIFECYCLE_V2_CALL_
#endif

namespace D2RL {

namespace Lifecycle {

enum class SessionMode : uint32_t {
    SinglePlayer  = OL_SESSION_MODE_SINGLE_PLAYER,
    LanHost       = OL_SESSION_MODE_LAN_HOST,
    ServerManaged = OL_SESSION_MODE_SERVER_MANAGED,
};

inline constexpr uint32_t PolicyAllowConsoleExec = OL_POLICY_ALLOW_CONSOLE_EXEC;
inline constexpr uint32_t PolicyAllowDebugMode   = OL_POLICY_ALLOW_DEBUG_MODE;
inline constexpr uint32_t PolicyAllowDevPlugins  = OL_POLICY_ALLOW_DEV_PLUGINS;

struct SessionPolicy {
    uint32_t    structSize;
    SessionMode sessionMode;
    uint8_t     allowDevTools;
    uint8_t     serverManaged;
    uint8_t     reserved[2];
    uint32_t    policyFlags;
};

inline constexpr uint32_t SessionPolicySize         = static_cast<uint32_t>(sizeof(SessionPolicy));
inline constexpr uint32_t SessionPolicyRequiredSize = SessionPolicySize;

inline auto HasSessionPolicyField(const SessionPolicy* policy, uint32_t fieldEndOffset) noexcept -> bool {
    return policy != nullptr && policy->structSize >= fieldEndOffset;
}

using IsInGameFn              = bool(OL_LIFECYCLE_V2_CALL_*)() noexcept;
using IsDebugModeEnabledFn    = bool(OL_LIFECYCLE_V2_CALL_*)() noexcept;
using ExecuteConsoleCommandFn = bool(OL_LIFECYCLE_V2_CALL_*)(const char* command) noexcept;
using GetSessionPolicyFn      = bool(OL_LIFECYCLE_V2_CALL_*)(SessionPolicy* out) noexcept;

static_assert(sizeof(SessionMode) == sizeof(uint32_t));
static_assert(std::is_standard_layout_v<SessionPolicy>);
static_assert(std::is_trivially_copyable_v<SessionPolicy>);
static_assert(SessionPolicyRequiredSize == OL_SESSION_POLICY_V1_SIZE);
static_assert(sizeof(SessionPolicy) == 16);
static_assert(sizeof(SessionPolicy) == sizeof(ol_session_policy));
static_assert(offsetof(SessionPolicy, structSize) == offsetof(ol_session_policy, structSize));
static_assert(offsetof(SessionPolicy, sessionMode) == offsetof(ol_session_policy, sessionMode));
static_assert(offsetof(SessionPolicy, allowDevTools) == offsetof(ol_session_policy, allowDevTools));
static_assert(offsetof(SessionPolicy, serverManaged) == offsetof(ol_session_policy, serverManaged));
static_assert(offsetof(SessionPolicy, reserved) == offsetof(ol_session_policy, reserved));
static_assert(offsetof(SessionPolicy, policyFlags) == offsetof(ol_session_policy, policyFlags));

} // namespace Lifecycle

struct LifecycleServiceV2 {
    static constexpr ServiceId Id         = ServiceId::Lifecycle;
    static constexpr uint32_t  AbiVersion = 2;

    uint32_t                                        serviceSize;
    uint32_t                                        serviceVersion;
    Lifecycle::RegisterDataTablesLoadedListenerFn   registerDataTablesLoadedListener;
    Lifecycle::UnregisterDataTablesLoadedListenerFn unregisterDataTablesLoadedListener;
    Lifecycle::RegisterGameplayEventListenerFn      registerGameplayEventListener;
    Lifecycle::UnregisterGameplayEventListenerFn    unregisterGameplayEventListener;
    Lifecycle::RegisterMonsterDeathListenerFn       registerMonsterDeathListener;
    Lifecycle::UnregisterMonsterDeathListenerFn     unregisterMonsterDeathListener;
    Lifecycle::IsInGameFn                           isInGame;
    Lifecycle::IsDebugModeEnabledFn                 isDebugModeEnabled;
    Lifecycle::ExecuteConsoleCommandFn              executeConsoleCommand;
    Lifecycle::GetSessionPolicyFn                   getSessionPolicy;
};

inline constexpr uint32_t LifecycleServiceV2Size         = static_cast<uint32_t>(sizeof(LifecycleServiceV2));
inline constexpr uint32_t LifecycleServiceV2RequiredSize = LifecycleServiceV2Size;

inline auto HasLifecycleServiceV2Field(const LifecycleServiceV2* service, uint32_t fieldEndOffset) noexcept -> bool {
    return service != nullptr && service->serviceVersion >= LifecycleServiceV2::AbiVersion && service->serviceSize >= fieldEndOffset;
}

static_assert(std::is_standard_layout_v<LifecycleServiceV2>);
static_assert(std::is_trivially_copyable_v<LifecycleServiceV2>);
static_assert(offsetof(LifecycleServiceV2, serviceSize) == offsetof(LifecycleService, serviceSize));
static_assert(offsetof(LifecycleServiceV2, serviceVersion) == offsetof(LifecycleService, serviceVersion));
static_assert(offsetof(LifecycleServiceV2, registerDataTablesLoadedListener) == offsetof(LifecycleService, registerDataTablesLoadedListener));
static_assert(offsetof(LifecycleServiceV2, unregisterDataTablesLoadedListener) == offsetof(LifecycleService, unregisterDataTablesLoadedListener));
static_assert(offsetof(LifecycleServiceV2, registerGameplayEventListener) == offsetof(LifecycleService, registerGameplayEventListener));
static_assert(offsetof(LifecycleServiceV2, unregisterGameplayEventListener) == offsetof(LifecycleService, unregisterGameplayEventListener));
static_assert(offsetof(LifecycleServiceV2, registerMonsterDeathListener) == offsetof(LifecycleService, registerMonsterDeathListener));
static_assert(offsetof(LifecycleServiceV2, unregisterMonsterDeathListener) == offsetof(LifecycleService, unregisterMonsterDeathListener));
static_assert(offsetof(LifecycleServiceV2, isInGame) == sizeof(LifecycleService));
#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
static_assert(offsetof(LifecycleServiceV2, isInGame) == 56);
static_assert(offsetof(LifecycleServiceV2, isDebugModeEnabled) == 64);
static_assert(offsetof(LifecycleServiceV2, executeConsoleCommand) == 72);
static_assert(offsetof(LifecycleServiceV2, getSessionPolicy) == 80);
static_assert(LifecycleServiceV2RequiredSize == 88);
static_assert(sizeof(LifecycleServiceV2) == 88);
#endif

} // namespace D2RL

#undef OL_LIFECYCLE_V2_CALL_

#endif /* OPENLOADER_SDK_COMPAT_LIFECYCLE_V2_HPP */
