#pragma once

#include <openloader/core/core.h>
#include <openloader/runtime/runtime_services.h>

#include <condition_variable>
#include <cstdarg>
#include <cstdint>
#include <string>
#include <string_view>

namespace openloader::runtime::detail {

using core::AcquirePolicy;
using core::OwnerKey;
using core::OwnerState;
using core::OwnerUse;

// The services of the core that registered them, or null.
RuntimeServices* Services() noexcept;

// AcquirePluginOwnerUse. Active admits states 0 and 2; the
// teardown policy also admits 3 and 4. An empty use means no owner.
OwnerUse AcquireOwner(const D2RL::PluginContext* context, AcquirePolicy policy) noexcept;
// AcquirePublishedPluginOwnerUse bound to the generation recorded
// for a registration. Empty when the owner is gone, reused or not published.
OwnerUse AcquirePublishedOwner(const OwnerKey& key) noexcept;

std::string Format(const char* format, ...);
void Log(core::LogLevel level, std::string_view message) noexcept;

// The plugin id the loader gave the owner, or "unknown".
const char* PluginIdOf(const D2RL::PluginContext* context) noexcept;

// Runs a plugin callback under a structured exception guard. False when the
// callback raised one. The thunk receives arg. When it did, *fault (if given)
// holds that exception; hand the same capture to ReportRuntimeFault.
using Thunk = void (*)(void* arg);
bool InvokeGuarded(Thunk thunk, void* arg, api::FaultCapture* fault = nullptr) noexcept;

template <typename F>
bool Guarded(F&& body, api::FaultCapture* fault = nullptr) noexcept {
	using Body = std::remove_reference_t<F>;
	return InvokeGuarded([](void* arg) { (*static_cast<Body*>(arg))(); }, const_cast<std::remove_const_t<Body>*>(&body), fault);
}

// ReportPluginRuntimeFault: logs, then hands the owner to the core fault path
// (quiesce outside gameplay, fatal path during gameplay). `fault` is the capture
// of the guard that caught this fault, kept alive until this returns; without
// one the crash dump carries no exception record.
void ReportRuntimeFault(const D2RL::PluginContext* context, std::string_view detail,
                        const api::FaultCapture* fault = nullptr) noexcept;

// A registration that callbacks can be in flight on. Unregister waits for the
// count to reach zero unless the waiting thread is inside that callback.
struct InFlight {
	uint32_t                count = 0;
	std::condition_variable idle;
};

}
