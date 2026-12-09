// Linux-only test seam for archive_tests.cpp: the real Sha256OfFile uses Windows BCrypt.
// Not SHA-256: a deterministic 64-hex digest (four FNV-1a lanes) that differs whenever the
// file bytes differ, which is all the approval check needs. Never linked into ol_core.

#include <openloader/core/file_hash.h>

#include <cstdint>
#include <cstdio>
#include <fstream>

namespace openloader::core {

std::optional<std::string> Sha256OfFile(const std::filesystem::path& path) {
	std::ifstream in(path, std::ios::binary);
	if (!in) return std::nullopt;
	uint64_t lanes[4] = {0xcbf29ce484222325ull, 0x84222325cbf29ce4ull, 0x9ce484222325cbf2ull, 0x2325cbf29ce48422ull};
	char c = 0;
	uint64_t n = 0;
	while (in.get(c)) {
		for (auto& lane : lanes) {
			lane ^= static_cast<unsigned char>(c) + n;
			lane *= 0x100000001b3ull;
		}
		++n;
	}
	std::string hex;
	char buf[17];
	for (const auto lane : lanes) {
		std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(lane));
		hex += buf;
	}
	return hex;
}

} // namespace openloader::core
