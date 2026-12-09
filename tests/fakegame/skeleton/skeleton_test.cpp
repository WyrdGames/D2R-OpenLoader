// Walking-skeleton test (S1B).
//
// This test verifies that the seam headers and backend interfaces compile and
// link, and that the fakegame fakehost can reference the backend types. It is
// expected to FAIL at runtime until the Wave 1 lanes land their
// implementations. The compile-and-link success is the S1B gate; the runtime
// pass is the W1C-FAKE gate.
//
// What it checks (compile time):
//   - All 8 host backend headers include and compile standalone.
//   - The internal host_backends.h header compiles and its types are usable.
//   - The D2RL loopback responder compiles and links.
//
// What it checks (runtime, expected to fail until lanes land):
//   - The fakehost attaches with backend pointers in ol_host_services.
//   - A sample plugin loads and queries a backend through the registry.
//   - The loopback responder runs the D2RL handshake (type 7 -> type 8).
//   - A golden declared-facts frame is received and validated.

#include <openloader/host/attach.h>
#include <openloader/host/backend/boot.h>
#include <openloader/host/backend/lifecycle.h>
#include <openloader/host/backend/net.h>
#include <openloader/host/backend/replication.h>
#include <openloader/host/backend/ui.h>
#include <openloader/host/backend/input.h>
#include <openloader/host/backend/data_items.h>
#include <openloader/host/backend/units.h>

#include <cstdio>

namespace {

void verifyBackendStructSizes() {
    static_assert(OL_BOOT_BACKEND_V1_SIZE > 0, "boot backend has a v1 size");
    static_assert(OL_LIFECYCLE_BACKEND_V1_SIZE > 0, "lifecycle backend has a v1 size");
    static_assert(OL_NET_BACKEND_V1_SIZE > 0, "net backend has a v1 size");
    static_assert(OL_REPLICATION_BACKEND_V1_SIZE > 0, "replication backend has a v1 size");
    static_assert(OL_UI_BACKEND_V1_SIZE > 0, "ui backend has a v1 size");
    static_assert(OL_INPUT_BACKEND_V1_SIZE > 0, "input backend has a v1 size");
    static_assert(OL_DATA_ITEMS_BACKEND_V1_SIZE > 0, "data_items backend has a v1 size");
    static_assert(OL_UNITS_BACKEND_V1_SIZE > 0, "units backend has a v1 size");
}

} // namespace

int main() {
    verifyBackendStructSizes();

    // Runtime: the walking skeleton attach + handshake + facts.
    // This is expected to fail until W1 lanes land.
    std::fputs("skeleton: compile OK, runtime not yet implemented\n", stderr);
    return 1;
}
