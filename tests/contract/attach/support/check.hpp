#pragma once

// Minimal test runner for the M-L1 contract executables: a case is a function that throws on failure.

#include <openloader/host/attach.h>

#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>
#include <type_traits>
#include <vector>

namespace contract {

struct TestFailure {
    std::string text;
};

struct Case {
    const char* name;
    void (*run)();
};

template <class T>
void show(std::ostringstream& out, const T& value) {
    if constexpr (std::is_enum_v<T>) {
        out << static_cast<long long>(value);
    } else {
        out << value;
    }
}

inline void fail(const char* file, int line, const std::string& what) {
    std::ostringstream text;
    text << file << ':' << line << ": " << what;
    throw TestFailure{text.str()};
}

#define CHECK(cond)                                            \
    do {                                                       \
        if (!(cond)) contract::fail(__FILE__, __LINE__, #cond); \
    } while (0)

#define CHECK_EQ(actual, expected)                                                                                 \
    do {                                                                                                           \
        const auto a_ = (actual);                                                                                  \
        const auto e_ = (expected);                                                                                \
        if (!(a_ == e_)) {                                                                                         \
            std::ostringstream s_;                                                                                 \
            s_ << #actual << " == " << #expected << " (actual: ";                                                  \
            contract::show(s_, a_);                                                                                \
            s_ << ", expected: ";                                                                                  \
            contract::show(s_, e_);                                                                                \
            s_ << ")";                                                                                             \
            contract::fail(__FILE__, __LINE__, s_.str());                                                          \
        }                                                                                                          \
    } while (0)

// Runs every case; a case that leaves a session attached is detached before the next one. Optional argv[1] selects one case.
inline int runAll(const std::vector<Case>& cases, int argc, char** argv, void (*reset)()) {
    int failed = 0;
    for (const Case& c : cases) {
        if (argc > 1 && std::strcmp(argv[1], c.name) != 0) {
            continue;
        }
        reset();
        try {
            c.run();
            std::printf("PASS %s\n", c.name);
        } catch (const TestFailure& failure) {
            std::printf("FAIL %s: %s\n", c.name, failure.text.c_str());
            ++failed;
        } catch (...) {
            std::printf("FAIL %s: unexpected exception\n", c.name);
            ++failed;
        }
        (void)ol_host_detach();
        std::fflush(stdout);
    }
    std::printf("%s: %d failed of %zu\n", failed == 0 ? "OK" : "FAILED", failed, cases.size());
    return failed == 0 ? 0 : 1;
}

} // namespace contract
