// SPDX-License-Identifier: LGPL-3.0-or-later

#include "cr_harness.hpp"

#include "openloader/compat/d2rcore_fallback.hpp"
#include "openloader/compat/fault_core.hpp"

#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

#if defined(__unix__)
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>
#endif

using namespace openloader::compat;
namespace fb = ol::cr::fallback;

namespace {

struct Handler final : FaultHandler {
	bool        gameplay = false;
	bool        throws   = false;
	bool        returns  = false;
	int         ended    = 0;
	int         pipeFd   = -1;
	const void* seen     = &ended;
	bool in_gameplay() noexcept override {
		if (throws) {
			try { throw std::runtime_error("in_gameplay"); } catch (...) { return gameplay; }
		}
		return gameplay;
	}
	void end_process(const char* where, const void* pointers) noexcept override {
		++ended;
		seen = pointers;
		if (pipeFd >= 0 && where) (void)!write(pipeFd, where, std::strlen(where));
		if (!returns) _exit(7);
	}
};

std::string g_errors;
void log_error(const char* line) { g_errors += line; g_errors += '\n'; }
void log_warn(const char*) {}

void test_no_handler() {
	CR_CHECK(!FaultCore::InGameplay());
	Handler h;
	FaultCore core(&h);
	CR_CHECK(core.Install());
	h.gameplay = true;
	CR_CHECK(FaultCore::InGameplay());
	core.Uninstall();
	CR_CHECK(!FaultCore::InGameplay());
}

void test_single_install() {
	Handler a, b;
	FaultCore first(&a), second(&b), none(nullptr);
	CR_CHECK(first.Install());
	CR_CHECK(first.Install());
	CR_CHECK(!second.Install());
	CR_CHECK(!none.Install());
	first.Uninstall();
	CR_CHECK(second.Install());
	a.gameplay = true;
	CR_CHECK(!FaultCore::InGameplay());
}

void test_destructor_uninstalls() {
	Handler h;
	h.gameplay = true;
	{
		FaultCore core(&h);
		CR_CHECK(core.Install());
		CR_CHECK(FaultCore::InGameplay());
	}
	CR_CHECK(!FaultCore::InGameplay());
}

void test_bind() {
	CR_CHECK(!FaultCore::Bind(nullptr));
	ol_cr_bindings_t* bindings = ol_cr_bindings_create();
	CR_CHECK(FaultCore::Bind(bindings));
	CR_CHECK(ol_cr_bindings_is_bound(bindings, "core.fault.in_gameplay", OL_CR_BIND_FN));
	CR_CHECK(ol_cr_bindings_is_bound(bindings, "core.fault.end_process", OL_CR_BIND_FN));
	auto* gameplay = reinterpret_cast<bool (*)()>(ol_cr_bindings_get_fn(bindings, "core.fault.in_gameplay"));
	Handler h;
	FaultCore core(&h);
	CR_CHECK(!gameplay());
	CR_CHECK(core.Install());
	h.gameplay = true;
	CR_CHECK(gameplay());
	ol_cr_bindings_destroy(bindings);
}

#if defined(__unix__)
struct Child {
	int  status = 0;
	std::string output;
};

template <class F>
Child run_child(F&& body) {
	int fds[2];
	CR_CHECK(pipe(fds) == 0);
	const pid_t pid = fork();
	CR_CHECK(pid >= 0);
	if (pid == 0) {
		close(fds[0]);
		std::signal(SIGABRT, SIG_DFL);
		body(fds[1]);
		_exit(0);
	}
	close(fds[1]);
	Child child;
	char  buf[256];
	ssize_t n;
	while ((n = read(fds[0], buf, sizeof buf)) > 0) child.output.append(buf, static_cast<size_t>(n));
	close(fds[0]);
	CR_CHECK(waitpid(pid, &child.status, 0) == pid);
	return child;
}

void test_end_process_through_handler() {
	Child c = run_child([](int fd) {
		Handler h;
		h.pipeFd = fd;
		FaultCore core(&h);
		(void)core.Install();
		FaultCore::EndProcess("SomeExport");
	});
	CR_CHECK(WIFEXITED(c.status) && WEXITSTATUS(c.status) == 7);
	CR_CHECK_EQ(c.output, std::string("SomeExport"));
}

void test_end_process_without_handler_aborts() {
	Child c = run_child([](int) { FaultCore::EndProcess("NoHandler"); });
	CR_CHECK(WIFSIGNALED(c.status) && WTERMSIG(c.status) == SIGABRT);
}

void test_end_process_that_returns_aborts() {
	Child c = run_child([](int fd) {
		Handler h;
		h.returns = true;
		h.pipeFd  = fd;
		FaultCore core(&h);
		(void)core.Install();
		FaultCore::EndProcess("Returns");
	});
	CR_CHECK(WIFSIGNALED(c.status) && WTERMSIG(c.status) == SIGABRT);
	CR_CHECK_EQ(c.output, std::string("Returns"));
}

void test_fallback_fault_in_gameplay_ends_process() {
	Child c = run_child([](int fd) {
		Handler h;
		h.gameplay = true;
		h.pipeFd   = fd;
		FaultCore core(&h);
		(void)core.Install();
		ol_cr_bindings_t* bindings = ol_cr_bindings_create();
		(void)FaultCore::Bind(bindings);
		fb::attach(bindings);
		static fb::Site site{1359, "FaultedExport"};
		fb::fault(site, "an exception");
	});
	CR_CHECK(WIFEXITED(c.status) && WEXITSTATUS(c.status) == 7);
	CR_CHECK_EQ(c.output, std::string("FaultedExport"));
}
#endif

void test_fallback_fault_outside_gameplay_switches_off() {
	Handler h;
	FaultCore core(&h);
	CR_CHECK(core.Install());
	ol_cr_bindings_t* bindings = ol_cr_bindings_create();
	CR_CHECK(FaultCore::Bind(bindings));
	CR_CHECK(ol_cr_bindings_set_fn(bindings, "core.log.error", reinterpret_cast<void (*)()>(&log_error)));
	CR_CHECK(ol_cr_bindings_set_fn(bindings, "core.log.warn", reinterpret_cast<void (*)()>(&log_warn)));
	fb::attach(bindings);
	static fb::Site site{1359, "OutsideExport"};
	CR_CHECK(fb::ready(site));
	fb::fault(site, "an exception");
	CR_CHECK(site.switched_off());
	CR_CHECK(!fb::ready(site));
	CR_CHECK_EQ(h.ended, 0);
	CR_CHECK(g_errors.find("OutsideExport") != std::string::npos);
	fb::attach(nullptr);
	ol_cr_bindings_destroy(bindings);
}

void test_throwing_handler_counts_as_outside() {
	Handler h;
	h.throws   = true;
	h.gameplay = true;
	FaultCore core(&h);
	CR_CHECK(core.Install());
	CR_CHECK(FaultCore::InGameplay());
}

}

int main() {
	test_no_handler();
	test_single_install();
	test_destructor_uninstalls();
	test_bind();
	test_throwing_handler_counts_as_outside();
	test_fallback_fault_outside_gameplay_switches_off();
#if defined(__unix__)
	test_end_process_through_handler();
	test_end_process_without_handler_aborts();
	test_end_process_that_returns_aborts();
	test_fallback_fault_in_gameplay_ends_process();
#endif
	std::printf("test_fault_core: %d checks, %d failed\n", cr_test::g_tests_run, cr_test::g_tests_failed);
	return cr_test::g_tests_failed == 0 ? 0 : 1;
}
