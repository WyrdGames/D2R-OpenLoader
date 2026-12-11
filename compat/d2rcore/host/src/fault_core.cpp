// SPDX-License-Identifier: LGPL-3.0-or-later
#include "openloader/compat/fault_core.hpp"

#include "openloader/compat/d2rcore_seam.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>

namespace openloader::compat {

namespace {

std::atomic<FaultHandler*> g_handler {nullptr};

bool InGameplayThunk() noexcept {
	return FaultCore::InGameplay();
}

void EndProcessThunk(const char* where) noexcept {
	FaultCore::EndProcess(where);
}

}

FaultCore::~FaultCore() {
	Uninstall();
}

bool FaultCore::Install() noexcept {
	if (!handler_) {
		return false;
	}
	FaultHandler* none = nullptr;
	if (!g_handler.compare_exchange_strong(none, handler_, std::memory_order_acq_rel)) {
		return none == handler_ && installed_;
	}
	installed_ = true;
	return true;
}

void FaultCore::Uninstall() noexcept {
	if (!installed_) {
		return;
	}
	FaultHandler* self = handler_;
	g_handler.compare_exchange_strong(self, nullptr, std::memory_order_acq_rel);
	installed_ = false;
}

bool FaultCore::InGameplay() noexcept {
	FaultHandler* handler = g_handler.load(std::memory_order_acquire);
	if (!handler) {
		return false;
	}
	try {
		return handler->in_gameplay();
	} catch (...) {
		return false;
	}
}

void FaultCore::EndProcess(const char* where) noexcept {
	FaultHandler* handler = g_handler.load(std::memory_order_acquire);
	if (handler) {
		try {
			handler->end_process(where, nullptr);
		} catch (...) {
		}
	}
	std::fprintf(stderr, "%s: the fault handler did not end the process; aborting.\n", where ? where : "fault");
	std::abort();
}

bool FaultCore::Bind(ol_cr_bindings* bindings) noexcept {
	if (!bindings) {
		return false;
	}
	return ol_cr_bindings_set_fn(bindings, kInGameplayName, reinterpret_cast<void (*)()>(&InGameplayThunk)) &&
	       ol_cr_bindings_set_fn(bindings, kEndProcessName, reinterpret_cast<void (*)()>(&EndProcessThunk));
}

}
