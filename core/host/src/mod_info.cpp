#include <openloader/core/mod_info.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <iterator>

namespace openloader::core {

namespace {

constexpr std::uintmax_t kMaxModInfoBytes = 1024 * 1024;
constexpr int            kMaxJsonDepth    = 64;

void AppendUtf8(std::string& out, uint32_t codePoint) {
	if (codePoint <= 0x7Fu) {
		out.push_back(static_cast<char>(codePoint));
	} else if (codePoint <= 0x7FFu) {
		out.push_back(static_cast<char>(0xC0u | (codePoint >> 6)));
		out.push_back(static_cast<char>(0x80u | (codePoint & 0x3Fu)));
	} else if (codePoint <= 0xFFFFu) {
		out.push_back(static_cast<char>(0xE0u | (codePoint >> 12)));
		out.push_back(static_cast<char>(0x80u | ((codePoint >> 6) & 0x3Fu)));
		out.push_back(static_cast<char>(0x80u | (codePoint & 0x3Fu)));
	} else if (codePoint <= 0x10FFFFu) {
		out.push_back(static_cast<char>(0xF0u | (codePoint >> 18)));
		out.push_back(static_cast<char>(0x80u | ((codePoint >> 12) & 0x3Fu)));
		out.push_back(static_cast<char>(0x80u | ((codePoint >> 6) & 0x3Fu)));
		out.push_back(static_cast<char>(0x80u | (codePoint & 0x3Fu)));
	}
}

std::string LowerAscii(std::string_view text) {
	std::string out(text);
	std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
		return static_cast<char>(std::tolower(c));
	});
	return out;
}

class JsonReader {
public:
	explicit JsonReader(std::string_view text) noexcept : text_(text) {
		if (text_.size() >= 3 && static_cast<unsigned char>(text_[0]) == 0xEF &&
		    static_cast<unsigned char>(text_[1]) == 0xBB && static_cast<unsigned char>(text_[2]) == 0xBF) {
			pos_ = 3;
		}
	}

	void SkipWhitespace() noexcept {
		while (pos_ < text_.size()) {
			const char c = text_[pos_];
			if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
				++pos_;
			} else {
				break;
			}
		}
	}

	[[nodiscard]] bool AtEnd() const noexcept { return pos_ >= text_.size(); }
	[[nodiscard]] char Peek() const noexcept { return pos_ < text_.size() ? text_[pos_] : '\0'; }

	bool Consume(char expected) noexcept {
		if (pos_ < text_.size() && text_[pos_] == expected) {
			++pos_;
			return true;
		}
		return false;
	}

	bool ReadHex4(uint32_t& out) noexcept {
		if (pos_ + 4 > text_.size()) {
			return false;
		}
		uint32_t value = 0;
		for (size_t i = 0; i < 4; ++i) {
			const char c = text_[pos_ + i];
			uint32_t   digit = 0;
			if (c >= '0' && c <= '9') {
				digit = static_cast<uint32_t>(c - '0');
			} else if (c >= 'a' && c <= 'f') {
				digit = static_cast<uint32_t>(10 + (c - 'a'));
			} else if (c >= 'A' && c <= 'F') {
				digit = static_cast<uint32_t>(10 + (c - 'A'));
			} else {
				return false;
			}
			value = (value << 4) | digit;
		}
		pos_ += 4;
		out = value;
		return true;
	}

	bool ReadString(std::string& out) {
		if (!Consume('"')) {
			return false;
		}
		out.clear();
		while (pos_ < text_.size()) {
			const char c = text_[pos_++];
			if (c == '"') {
				return true;
			}
			if (static_cast<unsigned char>(c) < 0x20u) {
				return false;
			}
			if (c != '\\') {
				out.push_back(c);
				continue;
			}
			if (pos_ >= text_.size()) {
				return false;
			}
			const char esc = text_[pos_++];
			switch (esc) {
			case '"':  out.push_back('"'); break;
			case '\\': out.push_back('\\'); break;
			case '/':  out.push_back('/'); break;
			case 'b':  out.push_back('\b'); break;
			case 'f':  out.push_back('\f'); break;
			case 'n':  out.push_back('\n'); break;
			case 'r':  out.push_back('\r'); break;
			case 't':  out.push_back('\t'); break;
			case 'u': {
				uint32_t code = 0;
				if (!ReadHex4(code)) {
					return false;
				}
				if (code >= 0xD800u && code <= 0xDBFFu) {
					if (pos_ + 2 > text_.size() || text_[pos_] != '\\' || text_[pos_ + 1] != 'u') {
						return false;
					}
					pos_ += 2;
					uint32_t low = 0;
					if (!ReadHex4(low) || low < 0xDC00u || low > 0xDFFFu) {
						return false;
					}
					code = 0x10000u + (((code - 0xD800u) << 10) | (low - 0xDC00u));
				} else if (code >= 0xDC00u && code <= 0xDFFFu) {
					return false;
				}
				AppendUtf8(out, code);
				break;
			}
			default:
				return false;
			}
		}
		return false;
	}

	bool SkipValue(int depth) {
		if (depth > kMaxJsonDepth) {
			return false;
		}
		SkipWhitespace();
		if (AtEnd()) {
			return false;
		}
		const char c = Peek();
		if (c == '"') {
			std::string ignored;
			return ReadString(ignored);
		}
		if (c == '{') {
			return SkipObject(depth + 1);
		}
		if (c == '[') {
			return SkipArray(depth + 1);
		}
		if (c == 't') {
			return ConsumeLiteral("true");
		}
		if (c == 'f') {
			return ConsumeLiteral("false");
		}
		if (c == 'n') {
			return ConsumeLiteral("null");
		}
		if (c == '-' || (c >= '0' && c <= '9')) {
			return SkipNumber();
		}
		return false;
	}

private:
	bool ConsumeLiteral(std::string_view literal) noexcept {
		if (text_.substr(pos_, literal.size()) != literal) {
			return false;
		}
		pos_ += literal.size();
		return true;
	}

	bool SkipNumber() noexcept {
		if (Peek() == '-') {
			++pos_;
		}
		if (AtEnd()) {
			return false;
		}
		if (Peek() == '0') {
			++pos_;
		} else if (Peek() >= '1' && Peek() <= '9') {
			while (!AtEnd() && Peek() >= '0' && Peek() <= '9') {
				++pos_;
			}
		} else {
			return false;
		}
		if (Peek() == '.') {
			++pos_;
			if (AtEnd() || Peek() < '0' || Peek() > '9') {
				return false;
			}
			while (!AtEnd() && Peek() >= '0' && Peek() <= '9') {
				++pos_;
			}
		}
		if (Peek() == 'e' || Peek() == 'E') {
			++pos_;
			if (Peek() == '+' || Peek() == '-') {
				++pos_;
			}
			if (AtEnd() || Peek() < '0' || Peek() > '9') {
				return false;
			}
			while (!AtEnd() && Peek() >= '0' && Peek() <= '9') {
				++pos_;
			}
		}
		return true;
	}

	bool SkipArray(int depth) {
		if (!Consume('[')) {
			return false;
		}
		SkipWhitespace();
		if (Consume(']')) {
			return true;
		}
		for (;;) {
			if (!SkipValue(depth)) {
				return false;
			}
			SkipWhitespace();
			if (Consume(']')) {
				return true;
			}
			if (!Consume(',')) {
				return false;
			}
			SkipWhitespace();
			if (Consume(']')) {
				return true;
			}
		}
	}

	bool SkipObject(int depth) {
		if (!Consume('{')) {
			return false;
		}
		SkipWhitespace();
		if (Consume('}')) {
			return true;
		}
		std::string key;
		for (;;) {
			SkipWhitespace();
			if (!ReadString(key)) {
				return false;
			}
			SkipWhitespace();
			if (!Consume(':')) {
				return false;
			}
			if (!SkipValue(depth)) {
				return false;
			}
			SkipWhitespace();
			if (Consume('}')) {
				return true;
			}
			if (!Consume(',')) {
				return false;
			}
			SkipWhitespace();
			if (Consume('}')) {
				return true;
			}
		}
	}

	std::string_view text_;
	size_t           pos_ = 0;
};

}

ModInfoMetadata ParseModInfoJson(std::string_view json) {
	ModInfoMetadata result;
	JsonReader      reader(json);
	reader.SkipWhitespace();
	if (!reader.Consume('{')) {
		return {};
	}
	reader.SkipWhitespace();
	if (!reader.Consume('}')) {
		std::string key;
		for (;;) {
			reader.SkipWhitespace();
			if (!reader.ReadString(key)) {
				return {};
			}
			reader.SkipWhitespace();
			if (!reader.Consume(':')) {
				return {};
			}
			reader.SkipWhitespace();
			const std::string lowerKey = LowerAscii(key);
			std::string*      target   = nullptr;
			if (lowerKey == "name") {
				target = &result.name;
			} else if (lowerKey == "savepath") {
				target = &result.savepath;
			} else if (lowerKey == "version") {
				target = &result.version;
			} else if (lowerKey == "description") {
				target = &result.description;
			} else if (lowerKey == "author") {
				target = &result.author;
			} else if (lowerKey == "website") {
				target = &result.website;
			}
			if (target != nullptr && reader.Peek() == '"') {
				if (!reader.ReadString(*target)) {
					return {};
				}
			} else {
				if (!reader.SkipValue(1)) {
					return {};
				}
			}
			reader.SkipWhitespace();
			if (reader.Consume('}')) {
				break;
			}
			if (!reader.Consume(',')) {
				return {};
			}
			reader.SkipWhitespace();
			if (reader.Consume('}')) {
				break;
			}
		}
	}
	reader.SkipWhitespace();
	if (!reader.AtEnd()) {
		return {};
	}
	result.found = true;
	return result;
}

ModInfoMetadata LoadModInfo(const std::filesystem::path& gameRoot, std::wstring_view activeMod) {
	if (gameRoot.empty() || activeMod.empty()) {
		return {};
	}
	if (activeMod == L"." || activeMod == L".." || activeMod.find_first_of(L"/\\") != std::wstring_view::npos) {
		return {};
	}
	const std::filesystem::path file =
		gameRoot / L"mods" / std::filesystem::path(activeMod) / (std::wstring(activeMod) + L".mpq") / L"modinfo.json";
	std::error_code error;
	if (!std::filesystem::is_regular_file(file, error) || error) {
		return {};
	}
	const auto size = std::filesystem::file_size(file, error);
	if (error || size > kMaxModInfoBytes) {
		return {};
	}
	std::ifstream input(file, std::ios::binary);
	if (!input) {
		return {};
	}
	const std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
	if (input.bad()) {
		return {};
	}
	return ParseModInfoJson(text);
}

}
