// SPDX-License-Identifier: MIT
// C++20 twin of coexist.c, plus the core's internal backend registry header
// (host_backends.h) with the client v1.1 wrappers.
#include "coexist.c"

#include <openloader_internal/host_backends.h>

#include <type_traits>
#include <utility>

namespace oi = openloader::internal;

static_assert(static_cast<uint32_t>(oi::kComponentUiExtBackend) == 264u);
static_assert(static_cast<uint32_t>(oi::kComponentWorldViewBackend) == 270u);
static_assert(static_cast<uint32_t>(oi::kComponentUnitsBackend) == 263u, "Wave 1 ids unchanged");
static_assert(static_cast<uint16_t>(oi::kCapUiExtBackend) == 264u);
static_assert(static_cast<uint16_t>(oi::kCapWorldViewBackend) == 270u);
static_assert(std::is_abstract_v<oi::ChatBackendService>);
static_assert(std::is_same_v<decltype(std::declval<const oi::ControllerBackendService&>().backend()),
                             const ol_controller_backend&>);
static_assert(oi::RenderAudioBackendService::kComponentId == oi::kComponentRenderAudioBackend);
