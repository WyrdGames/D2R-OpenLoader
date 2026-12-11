#include <openloader/gamedata/mpq_archive.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>

namespace openloader::gamedata {

namespace {

// ---- DEFLATE (RFC 1951) ---------------------------------------------------------

class BitReader {
public:
	BitReader(const uint8_t* data, size_t size) noexcept : data_(data), size_(size) {}

	// False once the input is exhausted.
	bool Bits(int count, uint32_t& value) noexcept {
		value = 0;
		for (int i = 0; i < count; ++i) {
			if (pos_ >= size_) {
				return false;
			}
			value |= static_cast<uint32_t>((data_[pos_] >> bit_) & 1u) << i;
			if (++bit_ == 8) {
				bit_ = 0;
				++pos_;
			}
		}
		return true;
	}

	void AlignToByte() noexcept {
		if (bit_ != 0) {
			bit_ = 0;
			++pos_;
		}
	}

	bool Bytes(size_t count, std::string& out) noexcept {
		if (count > size_ - pos_) {
			return false;
		}
		out.append(reinterpret_cast<const char*>(data_ + pos_), count);
		pos_ += count;
		return true;
	}

private:
	const uint8_t* data_;
	size_t         size_;
	size_t         pos_ = 0;
	int            bit_ = 0;
};

constexpr int MaxBits = 15;

// Canonical Huffman code: the number of codes of each length and the symbols in
// code order.
struct Huffman {
	std::array<uint16_t, MaxBits + 1> count {};
	std::array<uint16_t, 320>         symbol {};

	// False for an over-subscribed set of lengths.
	bool Build(const uint16_t* lengths, int n) noexcept {
		count.fill(0);
		for (int i = 0; i < n; ++i) {
			++count[lengths[i]];
		}
		int left = 1;
		for (int len = 1; len <= MaxBits; ++len) {
			left = (left << 1) - count[len];
			if (left < 0) {
				return false;
			}
		}
		std::array<uint16_t, MaxBits + 1> offs {};
		for (int len = 1; len < MaxBits; ++len) {
			offs[len + 1] = static_cast<uint16_t>(offs[len] + count[len]);
		}
		for (int i = 0; i < n; ++i) {
			if (lengths[i] != 0) {
				symbol[offs[lengths[i]]++] = static_cast<uint16_t>(i);
			}
		}
		return true;
	}

	bool Decode(BitReader& in, int& out) const noexcept {
		int code = 0, first = 0, index = 0;
		for (int len = 1; len <= MaxBits; ++len) {
			uint32_t bit = 0;
			if (!in.Bits(1, bit)) {
				return false;
			}
			code |= static_cast<int>(bit);
			const int c = count[len];
			if (code - c < first) {
				out = symbol[index + (code - first)];
				return true;
			}
			index += c;
			first += c;
			first <<= 1;
			code <<= 1;
		}
		return false;
	}
};

constexpr uint16_t LengthBase[29]  = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                      31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr uint8_t  LengthExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr uint16_t DistBase[30]    = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                                      193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
constexpr uint8_t  DistExtra[30]   = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

bool InflateCodes(BitReader& in, const Huffman& lit, const Huffman& dist, std::string& out, size_t limit) noexcept {
	for (;;) {
		int symbol = 0;
		if (!lit.Decode(in, symbol)) {
			return false;
		}
		if (symbol < 256) {
			if (out.size() >= limit) {
				return false;
			}
			out.push_back(static_cast<char>(symbol));
			continue;
		}
		if (symbol == 256) {
			return true;
		}
		symbol -= 257;
		if (symbol >= 29) {
			return false;
		}
		uint32_t extra = 0;
		if (!in.Bits(LengthExtra[symbol], extra)) {
			return false;
		}
		const size_t length = LengthBase[symbol] + extra;
		int          d      = 0;
		if (!dist.Decode(in, d) || d >= 30 || !in.Bits(DistExtra[d], extra)) {
			return false;
		}
		const size_t distance = DistBase[d] + extra;
		if (distance > out.size() || length > limit - out.size()) {
			return false;
		}
		for (size_t i = 0; i < length; ++i) {
			out.push_back(out[out.size() - distance]);
		}
	}
}

bool InflateRaw(BitReader& in, std::string& out, size_t limit) noexcept {
	for (;;) {
		uint32_t last = 0, type = 0;
		if (!in.Bits(1, last) || !in.Bits(2, type)) {
			return false;
		}
		if (type == 0) {
			in.AlignToByte();
			std::string header;
			if (!in.Bytes(4, header)) {
				return false;
			}
			const auto*    h   = reinterpret_cast<const uint8_t*>(header.data());
			const uint32_t len = h[0] | (h[1] << 8), nlen = h[2] | (h[3] << 8);
			if ((len ^ 0xffffu) != nlen || len > limit - out.size() || !in.Bytes(len, out)) {
				return false;
			}
		} else if (type == 1 || type == 2) {
			std::array<uint16_t, 320> lengths {};
			int                       nlen = 288, ndist = 30;
			if (type == 1) {
				for (int i = 0; i < 144; ++i) lengths[i] = 8;
				for (int i = 144; i < 256; ++i) lengths[i] = 9;
				for (int i = 256; i < 280; ++i) lengths[i] = 7;
				for (int i = 280; i < 288; ++i) lengths[i] = 8;
				for (int i = 0; i < 30; ++i) lengths[288 + i] = 5;
			} else {
				uint32_t hlit = 0, hdist = 0, hclen = 0;
				if (!in.Bits(5, hlit) || !in.Bits(5, hdist) || !in.Bits(4, hclen)) {
					return false;
				}
				nlen  = static_cast<int>(hlit) + 257;
				ndist = static_cast<int>(hdist) + 1;
				if (nlen > 286 || ndist > 30) {
					return false;
				}
				static constexpr uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
				std::array<uint16_t, 19> codeLengths {};
				for (uint32_t i = 0; i < hclen + 4; ++i) {
					uint32_t v = 0;
					if (!in.Bits(3, v)) {
						return false;
					}
					codeLengths[order[i]] = static_cast<uint16_t>(v);
				}
				Huffman lencode;
				if (!lencode.Build(codeLengths.data(), 19)) {
					return false;
				}
				std::array<uint16_t, 320> all {};
				for (int index = 0; index < nlen + ndist;) {
					int symbol = 0;
					if (!lencode.Decode(in, symbol)) {
						return false;
					}
					if (symbol < 16) {
						all[index++] = static_cast<uint16_t>(symbol);
						continue;
					}
					uint16_t value = 0;
					uint32_t repeat = 0;
					if (symbol == 16) {
						if (index == 0 || !in.Bits(2, repeat)) {
							return false;
						}
						value  = all[index - 1];
						repeat += 3;
					} else if (symbol == 17) {
						if (!in.Bits(3, repeat)) {
							return false;
						}
						repeat += 3;
					} else {
						if (!in.Bits(7, repeat)) {
							return false;
						}
						repeat += 11;
					}
					if (index + static_cast<int>(repeat) > nlen + ndist) {
						return false;
					}
					while (repeat-- != 0) {
						all[index++] = value;
					}
				}
				if (all[256] == 0) {
					return false;
				}
				for (int i = 0; i < nlen; ++i) lengths[i] = all[i];
				for (int i = 0; i < ndist; ++i) lengths[288 + i] = all[nlen + i];
			}
			Huffman lit, dist;
			if (!lit.Build(lengths.data(), nlen) || !dist.Build(lengths.data() + 288, ndist)) {
				return false;
			}
			if (!InflateCodes(in, lit, dist, out, limit)) {
				return false;
			}
		} else {
			return false;
		}
		if (last != 0) {
			return true;
		}
	}
}

// ---- MPQ ----------------------------------------------------------------------------

constexpr uint32_t FileImplode    = 0x00000100;
constexpr uint32_t FileCompress   = 0x00000200;
constexpr uint32_t FileEncrypted  = 0x00010000;
constexpr uint32_t FileFixKey     = 0x00020000;
constexpr uint32_t FilePatch      = 0x00100000;
constexpr uint32_t FileSingleUnit = 0x01000000;
constexpr uint32_t FileDeleted    = 0x02000000;
constexpr uint32_t FileExists     = 0x80000000;

constexpr uint8_t CompressZlib = 0x02;

const std::array<uint32_t, 0x500>& CryptTable() noexcept {
	static const std::array<uint32_t, 0x500> table = [] {
		std::array<uint32_t, 0x500> t {};
		uint32_t                     seed = 0x00100001;
		for (uint32_t low = 0; low < 0x100; ++low) {
			for (uint32_t high = 0; high < 5; ++high) {
				seed                 = (seed * 125 + 3) % 0x2AAAAB;
				const uint32_t upper = (seed & 0xFFFF) << 16;
				seed                 = (seed * 125 + 3) % 0x2AAAAB;
				t[high * 0x100 + low] = upper | (seed & 0xFFFF);
			}
		}
		return t;
	}();
	return table;
}

uint32_t HashName(std::string_view name, uint32_t kind) noexcept {
	const auto& t = CryptTable();
	uint32_t    a = 0x7FED7FED, b = 0xEEEEEEEE;
	for (const char raw : name) {
		uint32_t c = static_cast<uint8_t>(raw);
		if (c >= 'a' && c <= 'z') {
			c -= 'a' - 'A';
		}
		a = t[(kind << 8) + c] ^ (a + b);
		b = c + a + b + (b << 5) + 3;
	}
	return a;
}

void DecryptWords(uint32_t* words, size_t count, uint32_t key) noexcept {
	const auto& t    = CryptTable();
	uint32_t    seed = 0xEEEEEEEE;
	for (size_t i = 0; i < count; ++i) {
		seed += t[0x400 + (key & 0xFF)];
		const uint32_t plain = words[i] ^ (key + seed);
		key                  = ((~key << 21) + 0x11111111) | (key >> 11);
		seed                 = plain + seed + (seed << 5) + 3;
		words[i]             = plain;
	}
}

void DecryptBytes(uint8_t* data, size_t size, uint32_t key) noexcept {
	const size_t count = size / 4;
	std::vector<uint32_t> words(count);
	std::memcpy(words.data(), data, count * 4);
	DecryptWords(words.data(), count, key);
	std::memcpy(data, words.data(), count * 4);
}

uint32_t U32(const uint8_t* p) noexcept {
	uint32_t v;
	std::memcpy(&v, p, 4);
	return v;
}

uint16_t U16(const uint8_t* p) noexcept {
	uint16_t v;
	std::memcpy(&v, p, 2);
	return v;
}

// Random access to the archive bytes.
class Source {
public:
	virtual ~Source() = default;
	[[nodiscard]] virtual bool Read(uint64_t pos, void* out, size_t count) noexcept = 0;
	uint64_t                   size = 0;
};

class MemorySource final : public Source {
public:
	MemorySource(const uint8_t* data, size_t length) noexcept : data_(data) { size = length; }
	bool Read(uint64_t pos, void* out, size_t count) noexcept override {
		if (pos > size || count > size - pos) {
			return false;
		}
		std::memcpy(out, data_ + pos, count);
		return true;
	}

private:
	const uint8_t* data_;
};

class FileSource final : public Source {
public:
	explicit FileSource(const std::filesystem::path& path) : in_(path, std::ios::binary) {
		if (in_) {
			in_.seekg(0, std::ios::end);
			size = static_cast<uint64_t>(in_.tellg());
		}
	}
	[[nodiscard]] bool Open() const noexcept { return static_cast<bool>(in_); }
	bool Read(uint64_t pos, void* out, size_t count) noexcept override {
		if (pos > size || count > size - pos) {
			return false;
		}
		in_.clear();
		in_.seekg(static_cast<std::streamoff>(pos));
		in_.read(static_cast<char*>(out), static_cast<std::streamsize>(count));
		return in_.gcount() == static_cast<std::streamsize>(count);
	}

private:
	std::ifstream in_;
};

std::vector<uint32_t> ReadTable(Source& src, uint64_t pos, uint32_t entries, uint32_t key, bool& ok) {
	std::vector<uint32_t> words(static_cast<size_t>(entries) * 4);
	if (!src.Read(pos, words.data(), words.size() * 4)) {
		ok = false;
		words.clear();
		return words;
	}
	DecryptWords(words.data(), words.size(), key);
	return words;
}

// One stored unit: raw when it already has the expected size, otherwise a
// compression mask byte followed by the data.
MpqReadResult Unpack(const uint8_t* data, size_t size, size_t expected, bool compressed, std::string& out) noexcept {
	if (!compressed || size == expected) {
		if (size < expected) {
			return MpqReadResult::Corrupt;
		}
		out.append(reinterpret_cast<const char*>(data), expected);
		return MpqReadResult::Ok;
	}
	if (size == 0 || size > expected) {
		return MpqReadResult::Corrupt;
	}
	if (data[0] != CompressZlib) {
		return MpqReadResult::Unsupported;
	}
	std::string unit;
	if (!InflateZlib(data + 1, size - 1, expected, unit)) {
		return MpqReadResult::Corrupt;
	}
	out += unit;
	return MpqReadResult::Ok;
}

}

bool InflateZlib(const uint8_t* data, size_t size, size_t expected, std::string& out) noexcept {
	try {
		out.clear();
		if (size < 2 || (data[0] & 0x0F) != 8 || ((data[0] << 8) | data[1]) % 31 != 0 || (data[1] & 0x20) != 0) {
			return false;
		}
		out.reserve(expected);
		BitReader in(data + 2, size - 2);
		return InflateRaw(in, out, expected) && out.size() == expected;
	} catch (...) {
		out.clear();
		return false;
	}
}

static MpqReadResult ReadFrom(Source& src, std::string_view name, std::string& contents) {
	contents.clear();
	{
		// The header sits at a multiple of 512, possibly behind a user data header.
		uint64_t base = UINT64_MAX;
		uint8_t  h[44] {};
		for (uint64_t off = 0; off + 32 <= src.size && base == UINT64_MAX; off += 0x200) {
			if (!src.Read(off, h, 16)) {
				break;
			}
			if (U32(h) == 0x1A51504D) {
				base = off;
			} else if (U32(h) == 0x1B51504D) {
				const uint64_t header = off + U32(h + 8);
				uint8_t        magic[4] {};
				if (src.Read(header, magic, 4) && U32(magic) == 0x1A51504D) {
					base = header;
				}
			}
		}
		if (base == UINT64_MAX || !src.Read(base, h, 32)) {
			return MpqReadResult::Corrupt;
		}
		const uint32_t headerSize = U32(h + 4);
		const uint16_t version    = U16(h + 12);
		const uint32_t sectorSize = 512u << U16(h + 14);
		uint64_t       hashPos    = U32(h + 16);
		uint64_t       blockPos   = U32(h + 20);
		const uint32_t hashCount  = U32(h + 24);
		const uint32_t blockCount = U32(h + 28);
		uint64_t       hiBlockPos = 0;
		if (version >= 1 && headerSize >= 44 && src.Read(base, h, 44)) {
			hiBlockPos = U32(h + 32) | (uint64_t {U32(h + 36)} << 32);
			hashPos |= uint64_t {U16(h + 40)} << 32;
			blockPos |= uint64_t {U16(h + 42)} << 32;
		}
		if (hashCount == 0 || U16(h + 14) > 16) {
			return MpqReadResult::Corrupt;
		}
		bool       ok     = true;
		const auto hashes = ReadTable(src, base + hashPos, hashCount, HashName("(hash table)", 3), ok);
		const auto blocks = ReadTable(src, base + blockPos, blockCount, HashName("(block table)", 3), ok);
		if (!ok) {
			return MpqReadResult::Corrupt;
		}

		const uint32_t nameA = HashName(name, 1), nameB = HashName(name, 2);
		int64_t        block = -1;
		for (uint32_t n = 0, i = HashName(name, 0) % hashCount; n < hashCount; ++n, i = (i + 1) % hashCount) {
			const uint32_t index = hashes[size_t {i} * 4 + 3];
			if (index == 0xFFFFFFFF) {
				break;
			}
			if (hashes[size_t {i} * 4] == nameA && hashes[size_t {i} * 4 + 1] == nameB && index < blockCount) {
				const uint16_t locale = static_cast<uint16_t>(hashes[size_t {i} * 4 + 2] & 0xFFFF);
				if (block < 0 || locale == 0) {
					block = index;
				}
				if (locale == 0) {
					break;
				}
			}
		}
		if (block < 0) {
			return MpqReadResult::NotFound;
		}
		const uint32_t* entry    = blocks.data() + block * 4;
		uint64_t        filePos  = entry[0];
		const uint32_t  packed   = entry[1];
		const uint32_t  fileSize = entry[2];
		const uint32_t  flags    = entry[3];
		if (hiBlockPos != 0) {
			uint8_t hi[2] {};
			if (!src.Read(base + hiBlockPos + uint64_t(block) * 2, hi, 2)) {
				return MpqReadResult::Corrupt;
			}
			filePos |= uint64_t {U16(hi)} << 32;
		}
		if ((flags & FileExists) == 0 || (flags & FileDeleted) != 0) {
			return MpqReadResult::NotFound;
		}
		if ((flags & (FileImplode | FilePatch)) != 0) {
			return MpqReadResult::Unsupported;
		}
		std::vector<uint8_t> raw(packed);
		if (!src.Read(base + filePos, raw.data(), raw.size())) {
			return MpqReadResult::Corrupt;
		}
		uint32_t             key = 0;
		if ((flags & FileEncrypted) != 0) {
			const size_t     slash = name.find_last_of("\\/");
			const std::string_view plain = slash == std::string_view::npos ? name : name.substr(slash + 1);
			key                          = HashName(plain, 3);
			if ((flags & FileFixKey) != 0) {
				key = (key + static_cast<uint32_t>(filePos)) ^ fileSize;
			}
		}
		const bool compressed = (flags & FileCompress) != 0;
		contents.reserve(fileSize);
		if (fileSize == 0) {
			return MpqReadResult::Ok;
		}
		if ((flags & FileSingleUnit) != 0) {
			if ((flags & FileEncrypted) != 0) {
				DecryptBytes(raw.data(), raw.size(), key);
			}
			const auto r = Unpack(raw.data(), raw.size(), fileSize, compressed, contents);
			if (r != MpqReadResult::Ok) {
				contents.clear();
			}
			return r;
		}
		const uint32_t sectors = static_cast<uint32_t>((uint64_t {fileSize} + sectorSize - 1) / sectorSize);
		std::vector<uint32_t> offsets(size_t {sectors} + 1);
		if (compressed) {
			if (offsets.size() * 4 > raw.size()) {
				return MpqReadResult::Corrupt;
			}
			std::memcpy(offsets.data(), raw.data(), offsets.size() * 4);
			if ((flags & FileEncrypted) != 0) {
				DecryptWords(offsets.data(), offsets.size(), key - 1);
			}
		} else {
			for (uint32_t i = 0; i <= sectors; ++i) {
				offsets[i] = static_cast<uint32_t>(std::min<uint64_t>(uint64_t {i} * sectorSize, fileSize));
			}
		}
		for (uint32_t i = 0; i < sectors; ++i) {
			const uint32_t from = offsets[i], to = offsets[i + 1];
			if (from > to || to > raw.size()) {
				contents.clear();
				return MpqReadResult::Corrupt;
			}
			if ((flags & FileEncrypted) != 0) {
				DecryptBytes(raw.data() + from, to - from, key + i);
			}
			const size_t expected = std::min<size_t>(sectorSize, fileSize - size_t {i} * sectorSize);
			const auto   r        = Unpack(raw.data() + from, to - from, expected, compressed, contents);
			if (r != MpqReadResult::Ok) {
				contents.clear();
				return r;
			}
		}
		return MpqReadResult::Ok;
	}
}

MpqReadResult ReadMpqFile(const uint8_t* archive, size_t size, std::string_view name, std::string& contents) noexcept {
	try {
		MemorySource src(archive, size);
		return ReadFrom(src, name, contents);
	} catch (...) {
		contents.clear();
		return MpqReadResult::Corrupt;
	}
}

MpqReadResult ReadMpqFile(const std::filesystem::path& archive, std::string_view name, std::string& contents) noexcept {
	contents.clear();
	try {
		FileSource src(archive);
		if (!src.Open()) {
			return MpqReadResult::NotFound;
		}
		return ReadFrom(src, name, contents);
	} catch (...) {
		contents.clear();
		return MpqReadResult::Corrupt;
	}
}

}
