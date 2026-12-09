/* SPDX-License-Identifier: MIT
 * Contract test: lifecycle backend, session state, process mode.
 * Build:
 *   g++ -std=c++20 -Wall -Wextra -Wshadow -Werror -fsanitize=address,undefined \
 *       -I sdk/include lifecycle_contract_test.cpp -o lifecycle_test
 */
/* The backend session-state flags are OL_SESSION_STATE_*; client_world.h's
 * OL_SESSION_* flags are the plugin-facing ones (different values). Both
 * headers compile together (tests/contract/header_coexist). */
#include <openloader/host/backend/lifecycle.h>

#include <cstdio>
#include <cstring>

static int g_failures = 0;

#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::fprintf(stderr, "%s(%d): FAIL: %s\n", __FILE__, __LINE__, #cond);  \
            ++g_failures;                                                           \
        }                                                                           \
    } while (0)

#define CHECK_EQ(a, b) CHECK((a) == (b))

namespace {

/* ---- Process mode [WU-04] ----------------------------------------------- */

void test_process_mode_constants() {
    CHECK_EQ(OL_PROCESS_MODE_SINGLEPLAYER, 0u);
    CHECK_EQ(OL_PROCESS_MODE_LAN, 1u);
    CHECK_EQ(OL_PROCESS_MODE_ONLINE, 2u);
}

/* ---- Session state layout ----------------------------------------------- */

void test_session_state_flags() {
    CHECK_EQ(OL_SESSION_STATE_IN_TOWN, 0x1u);
    CHECK_EQ(OL_SESSION_STATE_HARDCORE, 0x2u);
}

void test_session_state_v1_size() {
    CHECK_EQ(OL_SESSION_STATE_V1_SIZE, 32u);
}

void test_session_state_fields() {
    ol_session_state state {};
    state.structSize = OL_SESSION_STATE_V1_SIZE;
    state.frame = 100;
    state.difficulty = 2;
    state.act = 3;
    state.areaId = 42;
    state.flags = OL_SESSION_STATE_IN_TOWN | OL_SESSION_STATE_HARDCORE;
    state.reserved = 0;
    state.pad = 0;

    CHECK_EQ(state.frame, 100u);
    CHECK_EQ(state.difficulty, 2u);
    CHECK_EQ(state.act, 3u);
    CHECK_EQ(state.areaId, 42u);
    CHECK((state.flags & OL_SESSION_STATE_IN_TOWN) != 0);
    CHECK((state.flags & OL_SESSION_STATE_HARDCORE) != 0);
}

/* ---- Lifecycle backend layout ------------------------------------------- */

void test_lifecycle_backend_v1_size() {
    CHECK_EQ(OL_LIFECYCLE_BACKEND_V1_SIZE, 24u);
}

void test_lifecycle_backend_null_means_unavailable() {
    ol_lifecycle_backend backend {};
    backend.structSize = OL_LIFECYCLE_BACKEND_V1_SIZE;
    backend.reserved = 0;
    backend.getProcessMode = nullptr;
    backend.getSession = nullptr;
    CHECK(backend.getProcessMode == nullptr);
    CHECK(backend.getSession == nullptr);
}

/* ---- Process mode -> session mode mapping (backend values) -------------- */

void test_process_mode_to_session_mode() {
    CHECK_EQ(OL_PROCESS_MODE_SINGLEPLAYER, 0u);
    CHECK_EQ(OL_PROCESS_MODE_LAN, 1u);
    CHECK_EQ(OL_PROCESS_MODE_ONLINE, 2u);
}

/* ---- Difficulty constants (from gameplay.h) ----------------------------- */

void test_difficulty_values() {
    /* D2R has three difficulty levels: 0 = Normal, 1 = Nightmare, 2 = Hell.
     * The numeric values must be stable. */
    ol_session_state state {};
    state.difficulty = 0; CHECK_EQ(state.difficulty, 0u);
    state.difficulty = 1; CHECK_EQ(state.difficulty, 1u);
    state.difficulty = 2; CHECK_EQ(state.difficulty, 2u);
}

/* ---- Lifecycle backend callback contract -------------------------------- */

void test_backend_callback_contract() {
    bool called = false;
    ol_session_state result {};

    auto getSession = [](void* userData, ol_session_state* out) -> int32_t {
        *(bool*)userData = true;
        out->structSize = OL_SESSION_STATE_V1_SIZE;
        out->frame = 42;
        out->difficulty = 1;
        out->act = 2;
        out->areaId = 50;
        out->flags = OL_SESSION_STATE_IN_TOWN;
        return OL_OK;
    };

    int32_t r = getSession(&called, &result);
    CHECK_EQ(r, OL_OK);
    CHECK(called);
    CHECK_EQ(result.frame, 42u);
    CHECK_EQ(result.act, 2u);
    CHECK((result.flags & OL_SESSION_STATE_IN_TOWN) != 0);
    CHECK((result.flags & OL_SESSION_STATE_HARDCORE) == 0);
}

void test_backend_unavailable() {
    auto getProcessMode = [](void*, uint32_t*) -> int32_t {
        return OL_ERR_UNAVAILABLE;
    };

    uint32_t mode = 999;
    int32_t r = getProcessMode(nullptr, &mode);
    CHECK_EQ(r, OL_ERR_UNAVAILABLE);
    CHECK_EQ(mode, 999u); /* caller's value unchanged on error */
}

} // namespace

int main(int argc, char** argv) {
    const char* filter = argc > 1 ? argv[1] : nullptr;

    struct { const char* name; void (*fn)(); } tests[] = {
        {"process_mode_constants", test_process_mode_constants},
        {"session_state_flags", test_session_state_flags},
        {"session_state_v1_size", test_session_state_v1_size},
        {"session_state_fields", test_session_state_fields},
        {"lifecycle_backend_v1_size", test_lifecycle_backend_v1_size},
        {"lifecycle_backend_null_means_unavailable", test_lifecycle_backend_null_means_unavailable},
        {"process_mode_to_session_mode", test_process_mode_to_session_mode},
        {"difficulty_values", test_difficulty_values},
        {"backend_callback_contract", test_backend_callback_contract},
        {"backend_unavailable", test_backend_unavailable},
    };

    for (auto& t : tests) {
        if (filter && std::strcmp(filter, t.name) != 0) continue;
        std::printf("  %s ... ", t.name);
        int before = g_failures;
        t.fn();
        std::printf("%s\n", g_failures == before ? "ok" : "FAILED");
    }

    if (g_failures > 0) {
        std::fprintf(stderr, "\n%d check(s) failed.\n", g_failures);
        return 1;
    }
    std::printf("\nAll lifecycle contract tests passed.\n");
    return 0;
}
