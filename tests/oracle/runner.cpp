// SPDX-License-Identifier: LGPL-3.0-or-later
#include "runner.hpp"

#include "binding_hook.hpp"
#include "json.hpp"

#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <set>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

namespace oracle {

namespace {

struct Shared {
    volatile int64_t cur;
    volatile int64_t reported;
    volatile uint64_t fault_addr;
    volatile int fault_sig;
    RawPointers raw;
    hook::Sink sink;
};

Shared *g_sh = nullptr;
constexpr size_t kAltStack = 256 * 1024;

void on_fault(int sig, siginfo_t *info, void *) {
    const uint64_t addr = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(info->si_addr));
    // A read or write through an unbound variable names the binding, then retries against the slot's zeros: the call
    // carries on and is judged needs_game, instead of the worker dying and the batch running again from its start.
    if (const char *name = hook::var_for_address(addr)) {
        hook::note(name);
        if (hook::unguard(addr)) return;
    }
    g_sh->fault_addr = addr;
    g_sh->fault_sig = sig;
    // Not ours to retry: the access faults again under the default action and ends the worker.
    struct sigaction dfl {};
    dfl.sa_handler = SIG_DFL;
    sigemptyset(&dfl.sa_mask);
    sigaction(sig, &dfl, nullptr);
}

void on_retire(int) { _exit(0); }

void set_handler(int sig, void (*fn)(int)) {
    struct sigaction sa {};
    sa.sa_handler = fn;
    sigemptyset(&sa.sa_mask);
    sigaction(sig, &sa, nullptr);
}

void install_fault_handlers() {
    static char *alt = new char[kAltStack];
    stack_t ss{};
    ss.ss_sp = alt;
    ss.ss_size = kAltStack;
    sigaltstack(&ss, nullptr);
    struct sigaction sa {};
    sa.sa_sigaction = &on_fault;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, nullptr);
    sigaction(SIGBUS, &sa, nullptr);
}

bool write_all(int fd, const std::string &s) {
    size_t off = 0;
    while (off < s.size()) {
        ssize_t w = write(fd, s.data() + off, s.size() - off);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return false;
        off += static_cast<size_t>(w);
    }
    return true;
}

bool near(uint64_t fault, uint64_t base) { return fault + 0x1000 >= base && fault < base + 0x100000; }

std::string missed() { return std::string(g_sh->sink.names, g_sh->sink.len); }

// A call that looked up an unbound game binding needs the game, whatever else happened in it.
Outcome needs_game(const Call &c, const std::string &then) {
    std::string detail = "needs_game: " + missed();
    if (!then.empty()) detail += " (then " + then + ")";
    if (!c.unwind.empty()) detail += "; recorded call unwound (" + c.unwind + ")";
    return {kNeedsGame, with_context(c, std::move(detail))};
}

// Notes the group's registration miss on the call; only an agreement becomes needs_game_registration, since the cached 0 may be what agreed.
Outcome annotate_registration_miss(const Call &c, const Engine &engine, Outcome o) {
    const std::string *miss = engine.registration_miss(c.ord);
    if (!miss) return o;
    o.registration_miss = *miss;
    if (o.status != kMatch && o.status != kFakeAgrees) return o;
    std::string detail = "needs_game_registration: " + *miss + " (then " + std::string(o.status);
    if (!o.detail.empty()) detail += ": " + o.detail;
    o.status = kNeedsGameRegistration;
    o.detail = detail + ")";
    return o;
}

Outcome crash_outcome(const Call &c, const Engine &engine, int status, unsigned timeout_s) {
    if (auto pre = engine.preflight(c)) return *pre;
    auto out = [&](std::string_view st, std::string detail) {
        if (g_sh->sink.len) return annotate_registration_miss(c, engine, needs_game(c, detail));
        if (!c.unwind.empty()) detail += "; recorded call unwound (" + c.unwind + ")";
        return annotate_registration_miss(c, engine, Outcome{st, with_context(c, std::move(detail))});
    };
    if (WIFEXITED(status))
        return out(kCrash, "exit " + std::to_string(WEXITSTATUS(status)) + " (see replay.stderr.log)");
    int sig = WTERMSIG(status);
    if (sig == SIGALRM) return out(kCrash, "timeout after " + std::to_string(timeout_s) + "s");
    if ((sig == SIGSEGV || sig == SIGBUS) && g_sh->fault_sig == sig) {
        uint64_t fault = g_sh->fault_addr;
        if (engine.opaque_handle(fault))
            return out(kUnreplayable, "dereferenced an opaque game handle returned by a passthrough slot");
        for (int k = 0; k < kArgSlots; ++k)
            if ((g_sh->raw.mask >> k & 1u) && near(fault, g_sh->raw.value[static_cast<size_t>(k)]))
                return out(kUnreplayable, "ptr arg" + std::to_string(k) + " faulted (no prototype)");
        for (const auto &[k, d] : c.in)
            for (size_t off = 0; off + 8 <= d.bytes.size(); off += 8) {
                uint64_t w;
                std::memcpy(&w, d.bytes.data() + off, 8);
                if (pointer_like(w) && near(fault, w))
                    return out(kUnreplayable, "ptr read from dumped arg" + std::to_string(k) + " memory faulted");
            }
        return out(kCrash, std::string(strsignal(sig)) + " at " + hex(fault));
    }
    return out(kCrash, strsignal(sig));
}

struct Chain {
    const Trace &trace;
    Engine &engine;
    const RunOptions &opt;
    int results_fd;

    void emit(size_t i, const Outcome &o) {
        if (static_cast<int64_t>(i) <= g_sh->reported) return;
        if (!write_all(results_fd, result_line(trace.calls[i], o))) _exit(5);
        g_sh->reported = static_cast<int64_t>(i);
    }

    size_t work(size_t begin, const std::set<size_t> &skip) {
        install_fault_handlers();
        hook::arm();
        const size_t n = trace.calls.size();
        for (size_t i = begin; i < n; ++i) {
            if (i > begin && (i - begin) % opt.batch == 0) return i;
            if (skip.count(i)) continue;
            if (auto pre = engine.preflight(trace.calls[i])) {
                emit(i, *pre);
                continue;
            }
            g_sh->cur = static_cast<int64_t>(i);
            g_sh->fault_sig = 0;
            g_sh->raw = RawPointers{};
            hook::arm();
            dprintf(STDERR_FILENO, "== seq %llu ord %u\n", static_cast<unsigned long long>(trace.calls[i].seq),
                    trace.calls[i].ord);
            g_sh->sink.len = 0;
            g_sh->sink.in_call = 1;
            alarm(opt.timeout_s);
            Outcome o = engine.step(trace.calls[i], &g_sh->raw);
            alarm(0);
            g_sh->sink.in_call = 0;
            if (g_sh->sink.len) o = needs_game(trace.calls[i], "");
            o = annotate_registration_miss(trace.calls[i], engine, std::move(o));
            emit(i, o);
        }
        return n;
    }

    [[noreturn]] void run(size_t begin) {
        pid_t retire = 0;
        for (;;) {
            if (retire > 0) kill(retire, SIGUSR1);
            set_handler(SIGUSR1, &on_retire);
            std::set<size_t> skip;
            const pid_t me = getpid();
            bool handed_off = false;
            while (!handed_off) {
                g_sh->cur = -1;
                pid_t pid = fork();
                if (pid < 0) _exit(6);
                if (pid == 0) {
                    set_handler(SIGUSR1, SIG_DFL);
                    size_t next = work(begin, skip);
                    if (next >= trace.calls.size()) _exit(0);
                    begin = next;
                    retire = me;
                    handed_off = true;
                    break;
                }
                int status = 0;
                while (waitpid(pid, &status, 0) < 0)
                    if (errno != EINTR) _exit(7);
                if (WIFEXITED(status) && WEXITSTATUS(status) == 0) _exit(0);
                if (g_sh->cur < 0) _exit(8);
                size_t j = static_cast<size_t>(g_sh->cur);
                emit(j, crash_outcome(trace.calls[j], engine, status, opt.timeout_s));
                skip.insert(j);
            }
        }
    }
};

} // namespace

std::string result_line(const Call &c, const Outcome &o) {
    std::string s = "{\"seq\":" + std::to_string(c.seq) + ",\"ord\":" + std::to_string(c.ord) + ",\"phase\":";
    json::append_string(s, c.phase);
    s += ",\"tid\":" + std::to_string(c.tid) + ",\"status\":";
    json::append_string(s, o.status);
    s += ",\"detail\":";
    json::append_string(s, o.detail);
    if (!o.registration_miss.empty()) {
        s += ",\"registration_miss\":";
        json::append_string(s, o.registration_miss);
    }
    s += "}\n";
    return s;
}

bool run_isolated(const Trace &trace, Engine &engine, const RunOptions &opt, std::string *error) {
    int fd = open(opt.results_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0) return *error = opt.results_path + ": " + std::strerror(errno), false;
    int err_fd = open(opt.stderr_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_APPEND | O_CLOEXEC, 0644);
    if (err_fd < 0) {
        close(fd);
        return *error = opt.stderr_path + ": " + std::strerror(errno), false;
    }
    void *mem = mmap(nullptr, sizeof(Shared), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) {
        close(fd);
        close(err_fd);
        return *error = std::string("mmap: ") + std::strerror(errno), false;
    }
    g_sh = new (mem) Shared{};
    g_sh->reported = -1;
    hook::set_sink(&g_sh->sink);
    prctl(PR_SET_CHILD_SUBREAPER, 1);
    // A core dump of a sanitizer-sized worker costs seconds per crash; forks inherit both settings.
    prctl(PR_SET_DUMPABLE, 0);
    struct rlimit no_core {0, 0};
    setrlimit(RLIMIT_CORE, &no_core);
    std::fflush(nullptr);

    bool ok = true;
    if (!trace.calls.empty()) {
        pid_t first = fork();
        if (first < 0) {
            ok = false;
            *error = std::string("fork: ") + std::strerror(errno);
        } else if (first == 0) {
            dup2(err_fd, STDERR_FILENO);
            Chain{trace, engine, opt, fd}.run(0);
        }
        for (;;) {
            int status = 0;
            pid_t pid = waitpid(-1, &status, 0);
            if (pid < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
                ok = false;
                *error = "a replay checkpoint process failed (status " + std::to_string(status) + ")";
            }
        }
    }
    if (ok && g_sh->reported + 1 != static_cast<int64_t>(trace.calls.size())) {
        ok = false;
        *error = "replay stopped after " + std::to_string(g_sh->reported + 1) + " of " +
                 std::to_string(trace.calls.size()) + " calls";
    }
    munmap(mem, sizeof(Shared));
    g_sh = nullptr;
    close(fd);
    close(err_fd);
    return ok;
}

} // namespace oracle
