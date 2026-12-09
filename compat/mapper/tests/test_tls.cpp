/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "test_harness.h"
#include "pe_fixture.h"
#include "ol_mapper/pe_validate.h"
#include "ol_mapper/mapper.h"

using namespace ol::mapper;

static void tv09_tls_callbacks() {
#ifdef _WIN32
    MT_SKIP(tv09_tls_callbacks, "requires dynamic TLS fixture");
#else
    MT_SKIP(tv09_tls_callbacks, "Windows-only");
#endif
}

static void tv10_tls_callback_exception() {
#ifdef _WIN32
    MT_SKIP(tv10_tls_callback_exception, "requires dynamic TLS fixture");
#else
    MT_SKIP(tv10_tls_callback_exception, "Windows-only");
#endif
}

void run_tls_tests() {
    std::printf("TLS Tests:\n");
    MT_RUN(tv09_tls_callbacks);
    MT_RUN(tv10_tls_callback_exception);
}
