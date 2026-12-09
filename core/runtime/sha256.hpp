#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace openloader::runtime {

std::array<uint8_t, 32> sha256Bytes(const uint8_t* data, size_t length);
std::string sha256Hex(const uint8_t* data, size_t length);
bool sha256SelfTest();

}
