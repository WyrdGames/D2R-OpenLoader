#include <openloader_boot/log_lines.hpp>

namespace openloader::boot::lines {

namespace {

bool isBareChar(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' ||
           c == ':' || c == '/' || c == '\\' || c == '+' || c == '-';
}

} // namespace

std::string quoteValue(std::string_view value) {
    bool bare = !value.empty();
    for (const char c : value) {
        bare = bare && isBareChar(c);
    }
    if (bare) {
        return std::string(value);
    }
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(value.size() + 2);
    out.push_back('"');
    for (const char c : value) {
        const auto byte = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out.push_back('\\');
            out.push_back(c);
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\r') {
            out += "\\r";
        } else if (c == '\t') {
            out += "\\t";
        } else if (byte < 0x20 || byte == 0x7F) {
            out += "\\x";
            out.push_back(kHex[byte >> 4]);
            out.push_back(kHex[byte & 0xF]);
        } else {
            out.push_back(c);
        }
    }
    out.push_back('"');
    return out;
}

std::string decimal(uint64_t value) {
    return std::to_string(value);
}

Line& Line::word(std::string_view value) {
    text_.push_back(' ');
    text_ += quoteValue(value);
    return *this;
}

Line& Line::kv(std::string_view key, std::string_view value) {
    text_.push_back(' ');
    text_ += key;
    text_.push_back('=');
    text_ += quoteValue(value);
    return *this;
}

Line& Line::kv(std::string_view key, uint64_t value) {
    return kv(key, std::string_view(std::to_string(value)));
}

Line& Line::kv(std::string_view key, int64_t value) {
    return kv(key, std::string_view(std::to_string(value)));
}

} // namespace openloader::boot::lines
