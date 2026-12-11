// SPDX-License-Identifier: LGPL-3.0-or-later

#ifndef OPENLOADER_COMPAT_FAULT_CORE_HPP
#define OPENLOADER_COMPAT_FAULT_CORE_HPP

#include "combat_host.hpp"

struct ol_cr_bindings;

namespace openloader::compat {

// The host side of the `core.fault.in_gameplay` and `core.fault.end_process` bindings that every export group requires.
// It answers the installed FaultHandler, the one CombatHost takes, and the handler outlives Uninstall's caller.
class FaultCore {
public:
	static constexpr const char* kInGameplayName = "core.fault.in_gameplay";
	static constexpr const char* kEndProcessName = "core.fault.end_process";

	explicit FaultCore(FaultHandler* handler) noexcept : handler_(handler) {}
	~FaultCore();
	FaultCore(const FaultCore&)            = delete;
	FaultCore& operator=(const FaultCore&) = delete;

	// Makes this the handler that the two functions answer; false while another core is installed.
	[[nodiscard]] bool Install() noexcept;
	void               Uninstall() noexcept;

	// The installed handler's answer; false with no handler installed or when the handler throws, so a fault then fails closed.
	[[nodiscard]] static bool InGameplay() noexcept;

	// Ends the process through the installed handler, which writes the local crash dump and sends nothing. With no handler, or
	// when the handler returns, it aborts.
	[[noreturn]] static void EndProcess(const char* where) noexcept;

	// Sets both functions in the registry; false when the registry is null or a set fails.
	[[nodiscard]] static bool Bind(ol_cr_bindings* bindings) noexcept;

private:
	FaultHandler* handler_;
	bool          installed_ = false;
};

}

#endif
