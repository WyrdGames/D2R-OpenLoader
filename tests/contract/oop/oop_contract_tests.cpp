/* SPDX-License-Identifier: MIT
 * Contract tests for the C++20 OOP SDK layer.
 *
 * Build with:
 *   g++ -std=c++20 -Wall -Wextra -Wshadow -Werror -pedantic \
 *       -fsanitize=address,undefined -I sdk/include \
 *       tests/contract/oop/oop_contract_tests.cpp -o oop_contract_tests && ./oop_contract_tests
 */

#include <openloader/oop/openloader.hpp>
#include <openloader/gameplay.h>

#include <cstdio>
#include <cstring>
#include <utility>

/* Always-on check: CHECK() vanishes under -DNDEBUG (RelWithDebInfo), CHECK
 * runs every condition in every configuration and counts failures. */
static int g_checks = 0;
static int g_failures = 0;

static void check(bool ok, const char* expr, const char* file, int line) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", file, line, expr);
    }
}

#define CHECK(expr) check(static_cast<bool>(expr), #expr, __FILE__, __LINE__)

/* == Expected<T> tests ===================================================== */

static void test_expected_value() {
    openloader::Expected<int> e(42);
    CHECK(e.ok());
    CHECK(static_cast<bool>(e));
    CHECK(e.value() == 42);
    CHECK(e.valueOr(0) == 42);
}

static void test_expected_error() {
    openloader::Expected<int> e(openloader::ErrorCode::NotFound);
    CHECK(!e.ok());
    CHECK(!static_cast<bool>(e));
    CHECK(e.error() == openloader::ErrorCode::NotFound);
    CHECK(e.valueOr(99) == 99);
}

static void test_expected_void_ok() {
    openloader::Expected<void> e;
    CHECK(e.ok());
}

static void test_expected_void_error() {
    openloader::Expected<void> e(openloader::ErrorCode::Denied);
    CHECK(!e.ok());
    CHECK(e.error() == openloader::ErrorCode::Denied);
}

static void test_expected_from_result() {
    auto ok = openloader::Expected<uint32_t>::fromResult(OL_OK, 7u);
    CHECK(ok.ok() && ok.value() == 7u);

    auto fail = openloader::Expected<uint32_t>::fromResult(OL_ERR_NOT_FOUND, 0u);
    CHECK(!fail.ok() && fail.error() == openloader::ErrorCode::NotFound);
}

/* == Result tests ========================================================== */

static void test_result_ok() {
    openloader::Result r(OL_OK);
    CHECK(r.ok());
    CHECK(static_cast<bool>(r));
    CHECK(r.raw() == OL_OK);
}

static void test_result_error() {
    openloader::Result r(OL_ERR_WRONG_THREAD);
    CHECK(!r.ok());
    CHECK(r.error() == openloader::ErrorCode::WrongThread);
}

/* == ErrorCode tests ======================================================= */

static void test_error_name() {
    CHECK(openloader::errorName(openloader::ErrorCode::NotFound) == "NotFound");
    CHECK(openloader::errorName(openloader::ErrorCode::Faulted) == "Faulted");
}

static void test_error_code_roundtrip() {
    int32_t codes[] = {
        static_cast<int32_t>(OL_ERR_INVALID_ARG),
        static_cast<int32_t>(OL_ERR_WRONG_THREAD),
        static_cast<int32_t>(OL_ERR_FAULTED),
    };
    for (int32_t code : codes) {
        auto ec = openloader::errorCodeFromResult(code);
        CHECK(static_cast<int32_t>(ec) == code);
    }
}

/* == RAII guard move semantics ============================================= */

static void test_scoped_subscription_move() {
    openloader::ScopedSubscription a;
    CHECK(!a.valid());

    openloader::ScopedSubscription b(std::move(a));
    CHECK(!b.valid());
}

static void test_scoped_hook_move() {
    openloader::ScopedHook a;
    CHECK(!a.valid());

    openloader::ScopedHook b(std::move(a));
    CHECK(!b.valid());
}

static void test_scoped_worker_move() {
    openloader::ScopedWorker a;
    CHECK(!a.valid());

    openloader::ScopedWorker b(std::move(a));
    CHECK(!b.valid());
}

static void test_scoped_command_move() {
    openloader::ScopedCommand a;
    CHECK(!a.valid());

    openloader::ScopedCommand b(std::move(a));
    CHECK(!b.valid());
}

static void test_scoped_service_move() {
    openloader::ScopedService a;
    CHECK(!a.valid());

    openloader::ScopedService b(std::move(a));
    CHECK(!b.valid());
}

static void test_scoped_lease_move() {
    openloader::ScopedLease a;
    CHECK(!a.valid());

    openloader::ScopedLease b(std::move(a));
    CHECK(!b.valid());
}

/* == Header inclusion ====================================================== */

static void test_umbrella_header_compiles() {
    static_assert(OL_API_VERSION_MAJOR == 1u);
    static_assert(OL_API_VERSION_MINOR == 0u);
}

static void test_gameplay_header_through_oop() {
    static_assert(OL_GAMEPLAY_EV_GAME_CREATE == 1u);
    static_assert(sizeof(ol_ev_game_create) > 0);
}

/* == OL_STRUCT_HAS_FIELD =================================================== */

static void test_struct_has_field() {
    ol_core_api api{};
    api.structSize = OL_CORE_API_V1_SIZE;
    CHECK(OL_STRUCT_HAS_FIELD(&api, ol_core_api, runCommand));
    CHECK(OL_STRUCT_HAS_FIELD(&api, ol_core_api, getLastDetail));
}

/* == Plugin manifest ======================================================= */

static void test_manifest_sizes() {
    static_assert(OL_PLUGIN_MANIFEST_V1_SIZE == 64u);
    static_assert(OL_DEPENDENCY_V1_SIZE == 24u);
    static_assert(OL_LOAD_PARAMS_V1_SIZE == 48u);
}

/* == Expected<T> move ====================================================== */

static void test_expected_move() {
    openloader::Expected<int> a(42);
    openloader::Expected<int> b(std::move(a));
    CHECK(b.ok() && b.value() == 42);
}

/* ========================================================================== */

int main() {
    test_expected_value();
    test_expected_error();
    test_expected_void_ok();
    test_expected_void_error();
    test_expected_from_result();
    test_result_ok();
    test_result_error();
    test_error_name();
    test_error_code_roundtrip();
    test_scoped_subscription_move();
    test_scoped_hook_move();
    test_scoped_worker_move();
    test_scoped_command_move();
    test_scoped_service_move();
    test_scoped_lease_move();
    test_umbrella_header_compiles();
    test_gameplay_header_through_oop();
    test_struct_has_field();
    test_manifest_sizes();
    test_expected_move();

    if (g_failures != 0) {
        std::fprintf(stderr, "OOP contract tests: %d of %d checks failed.\n", g_failures, g_checks);
        return 1;
    }
    std::printf("All OOP contract tests passed (%d checks).\n", g_checks);
    return 0;
}
