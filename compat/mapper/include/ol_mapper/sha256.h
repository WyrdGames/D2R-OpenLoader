/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_MAPPER_SHA256_H
#define OL_MAPPER_SHA256_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ol::mapper {

struct Sha256Context {
    uint32_t state[8];
    uint64_t bitCount;
    uint8_t  buffer[64];
    uint32_t bufferLen;
};

void sha256Init(Sha256Context& ctx);
void sha256Update(Sha256Context& ctx, const void* data, size_t len);
void sha256Final(Sha256Context& ctx, uint8_t digest[32]);

std::string sha256Hex(const void* data, size_t len);
std::string sha256Hex(const std::vector<uint8_t>& data);

} // namespace ol::mapper

#endif
