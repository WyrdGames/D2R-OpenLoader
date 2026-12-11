#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace openloader::gamedata {

enum class MpqReadResult : uint32_t {
	Ok,
	NotFound,    // the archive has no such file (or the archive itself is missing)
	Unsupported, // a compression other than zlib, imploded data, or a patch file
	Corrupt,     // tables, sectors or sizes do not add up
};

// Reads one file from an MPQ archive (the classic hash and block tables of format
// versions 0 to 3, raw or zlib sectors, single-unit files, encrypted files). The
// name is looked up as given; names are case-insensitive, and the separator is
// part of the hash, so callers that do not know the archive's spelling try both.
[[nodiscard]] MpqReadResult ReadMpqFile(const std::filesystem::path& archive, std::string_view name,
                                        std::string& contents) noexcept;

// Same, from an archive already in memory.
[[nodiscard]] MpqReadResult ReadMpqFile(const uint8_t* archive, size_t size, std::string_view name,
                                        std::string& contents) noexcept;

// Decodes a zlib stream (RFC 1950 header, DEFLATE body) into exactly 'expected'
// bytes. False on malformed input or a different length.
[[nodiscard]] bool InflateZlib(const uint8_t* data, size_t size, size_t expected, std::string& out) noexcept;

}
