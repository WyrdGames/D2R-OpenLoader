#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace openloader::runtime {

struct CounterHook {
    std::string siteName;
    uint8_t* target = nullptr;
    void* stubPage = nullptr;
    size_t stolenLength = 0;
    std::vector<uint8_t> originalBytes;
    bool active = false;
};

bool installCounterHook(
    const std::string& siteName,
    uint8_t* target,
    size_t maxInspectLength,
    volatile uint64_t* counterAddress,
    CounterHook& outHook,
    std::string& outError);

bool removeCounterHook(CounterHook& hook, std::string& outError);

}
