/* SPDX-License-Identifier: LGPL-3.0-or-later
 *
 * <openloader/server_ref/crypto.h> - the hashes and signatures server_ref needs
 * to emit a signed ServerPolicy (type 16) and signed UI pushes (type 18).
 *
 * SHA-256 (FIPS 180-4), SHA-512 (FIPS 180-4) and pure Ed25519 (RFC 8032
 * section 5.1: SHA-512, no pre-hash, no context). Small, portable and not
 * constant-time-hardened beyond the usual branch-free field arithmetic: it is
 * a reference for servers and tests, and a production server may plug in its
 * own signer through SigningKey. The secret key never leaves the server.
 */
#ifndef OPENLOADER_SERVER_REF_CRYPTO_H
#define OPENLOADER_SERVER_REF_CRYPTO_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace openloader::server_ref::crypto {

using Digest256 = std::array<uint8_t, 32>;
using Digest512 = std::array<uint8_t, 64>;
using PublicKey = std::array<uint8_t, 32>;
using SecretSeed = std::array<uint8_t, 32>; /* RFC 8032 secret key (the 32-byte seed) */
using Signature = std::array<uint8_t, 64>;

/* Incremental SHA-256. */
class Sha256 {
public:
    Sha256() noexcept;
    void update(const void* data, size_t size) noexcept;
    Digest256 finish() noexcept;

private:
    void block(const uint8_t* p) noexcept;
    uint32_t state_[8];
    uint64_t total_ = 0;
    uint8_t buffer_[64] {};
    size_t used_ = 0;
};

/* Incremental SHA-512. */
class Sha512 {
public:
    Sha512() noexcept;
    void update(const void* data, size_t size) noexcept;
    Digest512 finish() noexcept;

private:
    void block(const uint8_t* p) noexcept;
    uint64_t state_[8];
    uint64_t total_ = 0;
    uint8_t buffer_[128] {};
    size_t used_ = 0;
};

Digest256 sha256(const void* data, size_t size) noexcept;
Digest512 sha512(const void* data, size_t size) noexcept;

/* Lowercase hex of bytes. */
std::string toHex(const uint8_t* data, size_t size);
/* Parse lowercase or uppercase hex; false on odd length, a bad digit or a size mismatch. */
bool fromHex(const char* hex, uint8_t* out, size_t outSize) noexcept;

/* Ed25519 (RFC 8032 section 5.1). */
PublicKey ed25519PublicKey(const SecretSeed& seed) noexcept;
Signature ed25519Sign(const SecretSeed& seed, const void* message, size_t size) noexcept;
/* Strict: a non-canonical S (S >= L) or an undecodable key fails. */
bool ed25519Verify(const PublicKey& key, const void* message, size_t size, const Signature& sig) noexcept;

/* A server signing key: the seed stays here; the public key and its
 * fingerprint (hex(SHA-256(publicKey)), 64 characters) go on the wire. */
class SigningKey {
public:
    explicit SigningKey(const SecretSeed& seed) noexcept;

    [[nodiscard]] const PublicKey& publicKey() const noexcept { return publicKey_; }
    [[nodiscard]] std::string fingerprint() const;
    [[nodiscard]] Signature sign(const void* message, size_t size) const noexcept;

private:
    SecretSeed seed_;
    PublicKey publicKey_;
};

}

#endif
