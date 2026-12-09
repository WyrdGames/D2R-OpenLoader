/* SPDX-License-Identifier: LGPL-3.0-or-later
 * Hashing and signature checks for the client v1.1 policy extension and type 18
 * (docs/design/lua-ui-push.md): SHA-256 (FIPS 180-4) and pure Ed25519 verification
 * (RFC 8032 section 5.1, through Monocypher's crypto_ed25519_check).
 *
 * The client only verifies. It never holds a secret key and never contacts a key
 * server: trust comes from fingerprints pinned in the local configuration. */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace openloader::olnet {

inline constexpr size_t kSha256Size = 32;
inline constexpr size_t kEd25519KeySize = 32;
inline constexpr size_t kEd25519SignatureSize = 64;

/* Incremental SHA-256. */
class Sha256 {
public:
    Sha256() noexcept { reset(); }
    void reset() noexcept;
    void update(const void* data, size_t size) noexcept;
    void finish(uint8_t out[kSha256Size]) noexcept;

private:
    void block(const uint8_t* p) noexcept;
    uint32_t h_[8] {};
    uint8_t buf_[64] {};
    uint64_t total_ = 0;
    size_t used_ = 0;
};

void sha256(const void* data, size_t size, uint8_t out[kSha256Size]) noexcept;

/* Pure Ed25519 verification: true only for a valid signature of message by key. */
[[nodiscard]] bool ed25519Verify(const uint8_t signature[kEd25519SignatureSize],
                                 const uint8_t publicKey[kEd25519KeySize], const void* message,
                                 size_t size) noexcept;

/* Lowercase hex of size bytes into out (2 * size characters, then a NUL). */
void toHex(const uint8_t* data, size_t size, char* out) noexcept;
[[nodiscard]] std::string toHex(const uint8_t* data, size_t size);

/* Parses exactly 2 * size hex digits (either case). False on any other input. */
[[nodiscard]] bool fromHex(std::string_view hex, uint8_t* out, size_t size) noexcept;

/* Constant-time equality of two byte ranges of the same size. */
[[nodiscard]] bool bytesEqual(const uint8_t* a, const uint8_t* b, size_t size) noexcept;

[[nodiscard]] bool allZero(const uint8_t* data, size_t size) noexcept;

}
