#pragma once

// What an example plugin tells the test about its own load. No SDK types: the
// ABI 4 and ABI 5 suites read it the same way.

#include <cstdint>

namespace ol_compat_test {

inline constexpr uint32_t kMaxQueries = 128;
inline constexpr uint32_t kUnsetResult = 0xFFFFFFFFu;

struct QueryRecord {
    uint32_t serviceId;
    uint32_t version;
    uint32_t pass;    // 1 = first sweep, 2 = repeated sweep
    uint32_t result;  // the SDK's ServiceQueryResult
    const void* table; // what the query wrote into *service
    uint32_t serviceSize;    // first fields of the table when there is one
    uint32_t serviceVersion;
};

struct ExampleReport {
    uint32_t structSize;
    uint32_t loadCalls;
    uint32_t unloadCalls;
    uint32_t unloadQueryResult; // Mutation 19 asked from inside the unload export
    uint32_t queryCount;
    uint32_t typedOk;           // bit per typed query that passed the SDK's field check
    uint32_t typedTried;        // bit per typed query attempted
    uint32_t wrongVersionResult;
    uint32_t nullServiceResult;
    QueryRecord queries[kMaxQueries];
};

// Every example plugin exports this.
inline constexpr const char* kReportExport = "OlCompatExampleReport";

} // namespace ol_compat_test
