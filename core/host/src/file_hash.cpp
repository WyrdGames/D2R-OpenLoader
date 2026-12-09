#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>

#include <openloader/core/file_hash.h>

#include <array>
#include <cstdio>
#include <fstream>

#pragma comment(lib, "bcrypt.lib")

namespace openloader::core {

namespace {

class BcryptHash {
public:
	BcryptHash() {
		if (BCryptOpenAlgorithmProvider(&alg_, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) alg_ = nullptr;
		if (alg_ != nullptr && BCryptCreateHash(alg_, &hash_, nullptr, 0, nullptr, 0, 0) != 0) hash_ = nullptr;
	}
	~BcryptHash() {
		if (hash_ != nullptr) BCryptDestroyHash(hash_);
		if (alg_ != nullptr) BCryptCloseAlgorithmProvider(alg_, 0);
	}
	BcryptHash(const BcryptHash&) = delete;
	BcryptHash& operator=(const BcryptHash&) = delete;

	bool Update(const void* data, size_t size) {
		return ok_ = ok_ && hash_ != nullptr
		             && BCryptHashData(hash_, static_cast<PUCHAR>(const_cast<void*>(data)), static_cast<ULONG>(size), 0) == 0;
	}

	bool Finish(std::array<uint8_t, 32>& digest) {
		return ok_ && hash_ != nullptr && BCryptFinishHash(hash_, digest.data(), static_cast<ULONG>(digest.size()), 0) == 0;
	}

private:
	BCRYPT_ALG_HANDLE alg_ = nullptr;
	BCRYPT_HASH_HANDLE hash_ = nullptr;
	bool ok_ = true;
};

std::string HexEncode(const std::array<uint8_t, 32>& digest) {
	static constexpr char hex[] = "0123456789abcdef";
	std::string result(64, '\0');
	for (size_t i = 0; i < 32; ++i) {
		result[i * 2]     = hex[digest[i] >> 4];
		result[i * 2 + 1] = hex[digest[i] & 0x0F];
	}
	return result;
}

} // namespace

std::optional<std::string> Sha256OfFile(const std::filesystem::path& path) {
	std::ifstream in(path, std::ios::binary);
	if (!in) return std::nullopt;

	BcryptHash hash;
	char buffer[8192];
	while (in.read(buffer, sizeof(buffer)) || in.gcount() > 0) {
		if (!hash.Update(buffer, static_cast<size_t>(in.gcount()))) return std::nullopt;
	}

	std::array<uint8_t, 32> digest {};
	if (!hash.Finish(digest)) return std::nullopt;
	return HexEncode(digest);
}

} // namespace openloader::core
