#include "json.h"

#include <cstdint>

namespace openloader::patching::json {
namespace {

constexpr int MaxDepth = 64;

class Parser {
public:
	explicit Parser(std::string_view text) : text_(text) {}

	bool Document(Value& out, std::string& error) {
		SkipSpace();
		if (!ParseValue(out, 0)) {
			error = error_;
			return false;
		}
		SkipSpace();
		if (pos_ != text_.size()) {
			error = "unexpected text after the JSON value";
			return false;
		}
		return true;
	}

private:
	std::string_view text_;
	size_t           pos_ = 0;
	std::string      error_;

	bool Fail(const char* message) {
		if (error_.empty()) error_ = std::string(message) + " at offset " + std::to_string(pos_);
		return false;
	}

	void SkipSpace() {
		while (pos_ < text_.size() && (text_[pos_] == ' ' || text_[pos_] == '\t' || text_[pos_] == '\n' || text_[pos_] == '\r')) ++pos_;
	}

	bool Literal(std::string_view word) {
		if (text_.substr(pos_, word.size()) != word) return Fail("invalid literal");
		pos_ += word.size();
		return true;
	}

	bool ParseValue(Value& out, int depth) {
		if (depth > MaxDepth) return Fail("nesting is too deep");
		if (pos_ >= text_.size()) return Fail("unexpected end of input");
		switch (text_[pos_]) {
		case '{': return ParseObject(out, depth);
		case '[': return ParseArray(out, depth);
		case '"': out.type = Type::String; return ParseString(out.text);
		case 't': out.type = Type::Bool; out.boolean = true; return Literal("true");
		case 'f': out.type = Type::Bool; out.boolean = false; return Literal("false");
		case 'n': out.type = Type::Null; return Literal("null");
		default: return ParseNumber(out);
		}
	}

	bool ParseObject(Value& out, int depth) {
		out.type = Type::Object;
		++pos_;
		SkipSpace();
		if (pos_ < text_.size() && text_[pos_] == '}') {
			++pos_;
			return true;
		}
		for (;;) {
			SkipSpace();
			if (pos_ >= text_.size() || text_[pos_] != '"') return Fail("expected a member name");
			std::string key;
			if (!ParseString(key)) return false;
			SkipSpace();
			if (pos_ >= text_.size() || text_[pos_] != ':') return Fail("expected ':'");
			++pos_;
			SkipSpace();
			Value value;
			if (!ParseValue(value, depth + 1)) return false;
			out.members.emplace_back(std::move(key), std::move(value));
			SkipSpace();
			if (pos_ < text_.size() && text_[pos_] == ',') {
				++pos_;
				continue;
			}
			if (pos_ < text_.size() && text_[pos_] == '}') {
				++pos_;
				return true;
			}
			return Fail("expected ',' or '}'");
		}
	}

	bool ParseArray(Value& out, int depth) {
		out.type = Type::Array;
		++pos_;
		SkipSpace();
		if (pos_ < text_.size() && text_[pos_] == ']') {
			++pos_;
			return true;
		}
		for (;;) {
			SkipSpace();
			Value value;
			if (!ParseValue(value, depth + 1)) return false;
			out.items.push_back(std::move(value));
			SkipSpace();
			if (pos_ < text_.size() && text_[pos_] == ',') {
				++pos_;
				continue;
			}
			if (pos_ < text_.size() && text_[pos_] == ']') {
				++pos_;
				return true;
			}
			return Fail("expected ',' or ']'");
		}
	}

	bool Hex4(uint32_t& value) {
		if (pos_ + 4 > text_.size()) return Fail("truncated \\u escape");
		value = 0;
		for (int i = 0; i < 4; ++i) {
			const char c = text_[pos_++];
			value <<= 4;
			if (c >= '0' && c <= '9') value |= static_cast<uint32_t>(c - '0');
			else if (c >= 'a' && c <= 'f') value |= static_cast<uint32_t>(c - 'a' + 10);
			else if (c >= 'A' && c <= 'F') value |= static_cast<uint32_t>(c - 'A' + 10);
			else return Fail("invalid \\u escape");
		}
		return true;
	}

	static void AppendUtf8(std::string& out, uint32_t cp) {
		if (cp < 0x80) out += static_cast<char>(cp);
		else if (cp < 0x800) {
			out += static_cast<char>(0xC0 | (cp >> 6));
			out += static_cast<char>(0x80 | (cp & 0x3F));
		}
		else if (cp < 0x10000) {
			out += static_cast<char>(0xE0 | (cp >> 12));
			out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
			out += static_cast<char>(0x80 | (cp & 0x3F));
		}
		else {
			out += static_cast<char>(0xF0 | (cp >> 18));
			out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
			out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
			out += static_cast<char>(0x80 | (cp & 0x3F));
		}
	}

	bool ParseString(std::string& out) {
		++pos_;
		for (;;) {
			if (pos_ >= text_.size()) return Fail("unterminated string");
			const char c = text_[pos_++];
			if (c == '"') return true;
			if (static_cast<unsigned char>(c) < 0x20) return Fail("control character in string");
			if (c != '\\') {
				out += c;
				continue;
			}
			if (pos_ >= text_.size()) return Fail("unterminated escape");
			const char e = text_[pos_++];
			switch (e) {
			case '"': out += '"'; break;
			case '\\': out += '\\'; break;
			case '/': out += '/'; break;
			case 'b': out += '\b'; break;
			case 'f': out += '\f'; break;
			case 'n': out += '\n'; break;
			case 'r': out += '\r'; break;
			case 't': out += '\t'; break;
			case 'u': {
				uint32_t cp = 0;
				if (!Hex4(cp)) return false;
				if (cp >= 0xD800 && cp <= 0xDBFF) {
					uint32_t low = 0;
					if (text_.substr(pos_, 2) != "\\u") return Fail("unpaired surrogate");
					pos_ += 2;
					if (!Hex4(low) || low < 0xDC00 || low > 0xDFFF) return Fail("unpaired surrogate");
					cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
				}
				else if (cp >= 0xDC00 && cp <= 0xDFFF) {
					return Fail("unpaired surrogate");
				}
				AppendUtf8(out, cp);
				break;
			}
			default: return Fail("invalid escape");
			}
		}
	}

	bool ParseNumber(Value& out) {
		const size_t start = pos_;
		auto         digit = [this] { return pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9'; };
		if (pos_ < text_.size() && text_[pos_] == '-') ++pos_;
		if (!digit()) return Fail("invalid value");
		if (text_[pos_] == '0') ++pos_;
		else while (digit()) ++pos_;
		if (pos_ < text_.size() && text_[pos_] == '.') {
			++pos_;
			if (!digit()) return Fail("invalid number");
			while (digit()) ++pos_;
		}
		if (pos_ < text_.size() && (text_[pos_] == 'e' || text_[pos_] == 'E')) {
			++pos_;
			if (pos_ < text_.size() && (text_[pos_] == '+' || text_[pos_] == '-')) ++pos_;
			if (!digit()) return Fail("invalid number");
			while (digit()) ++pos_;
		}
		out.type = Type::Number;
		out.text = std::string(text_.substr(start, pos_ - start));
		return true;
	}
};

}

const Value* Value::Find(std::string_view key) const noexcept {
	for (const auto& member : members) {
		if (member.first == key) return &member.second;
	}
	return nullptr;
}

bool Parse(std::string_view text, Value& out, std::string& error) {
	out = Value{};
	// A UTF-8 byte order mark is tolerated.
	if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
	Parser parser(text);
	return parser.Document(out, error);
}

bool NumberToU64(std::string_view token, uint64_t& value) noexcept {
	if (token.empty()) return false;
	value = 0;
	for (const char c : token) {
		if (c < '0' || c > '9') return false;
		const uint64_t d = static_cast<uint64_t>(c - '0');
		if (value > (UINT64_MAX - d) / 10) return false;
		value = value * 10 + d;
	}
	return true;
}

}
