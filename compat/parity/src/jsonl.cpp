/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_parity/jsonl.h"

#include <charconv>
#include <cmath>

namespace ol::parity::json {

Value Value::boolean(bool b) {
    Value v;
    v.type_ = Type::Bool;
    v.b_ = b;
    return v;
}

Value Value::integer(int64_t i) {
    Value v;
    v.type_ = Type::Int;
    v.i_ = i;
    return v;
}

Value Value::number(double d) {
    Value v;
    v.type_ = Type::Double;
    v.d_ = d;
    return v;
}

Value Value::string(std::string s) {
    Value v;
    v.type_ = Type::String;
    v.s_ = std::move(s);
    return v;
}

Value Value::array() {
    Value v;
    v.type_ = Type::Array;
    return v;
}

Value Value::object() {
    Value v;
    v.type_ = Type::Object;
    return v;
}

const Value* Value::find(std::string_view key) const {
    if (type_ != Type::Object) return nullptr;
    for (const auto& [k, v] : o_)
        if (k == key) return &v;
    return nullptr;
}

Value& Value::set(std::string key, Value v) {
    if (type_ == Type::Null) type_ = Type::Object;
    for (auto& [k, existing] : o_) {
        if (k == key) {
            existing = std::move(v);
            return existing;
        }
    }
    o_.emplace_back(std::move(key), std::move(v));
    return o_.back().second;
}

Value& Value::push(Value v) {
    if (type_ == Type::Null) type_ = Type::Array;
    a_.push_back(std::move(v));
    return a_.back();
}

namespace {

constexpr int kMaxDepth = 64;

int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

void appendUtf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

class Parser {
public:
    explicit Parser(std::string_view text) : t_(text) {}

    bool run(Value& out, std::string* err) {
        ws();
        bool ok = value(out, 0);
        if (ok) {
            ws();
            if (p_ != t_.size()) ok = fail("trailing characters");
        }
        if (!ok && err) *err = err_ + " at offset " + std::to_string(p_);
        return ok;
    }

private:
    bool fail(const char* why) {
        if (err_.empty()) err_ = why;
        return false;
    }

    void ws() {
        while (p_ < t_.size() && (t_[p_] == ' ' || t_[p_] == '\t' || t_[p_] == '\n' || t_[p_] == '\r')) ++p_;
    }

    bool literal(std::string_view word) {
        if (t_.substr(p_, word.size()) != word) return fail("invalid literal");
        p_ += word.size();
        return true;
    }

    bool value(Value& out, int depth) {
        if (depth > kMaxDepth) return fail("nesting too deep");
        if (p_ >= t_.size()) return fail("unexpected end");
        switch (t_[p_]) {
        case 'n': out = Value(); return literal("null");
        case 't': out = Value::boolean(true); return literal("true");
        case 'f': out = Value::boolean(false); return literal("false");
        case '"': {
            std::string s;
            if (!str(s)) return false;
            out = Value::string(std::move(s));
            return true;
        }
        case '[': return arr(out, depth);
        case '{': return obj(out, depth);
        default: return num(out);
        }
    }

    bool hex4(uint32_t& cp) {
        if (t_.size() - p_ < 4) return fail("short \\u escape");
        cp = 0;
        for (int i = 0; i < 4; ++i) {
            int d = hexDigit(t_[p_++]);
            if (d < 0) return fail("bad \\u escape");
            cp = (cp << 4) | static_cast<uint32_t>(d);
        }
        return true;
    }

    bool str(std::string& out) {
        ++p_;
        while (true) {
            if (p_ >= t_.size()) return fail("unterminated string");
            char c = t_[p_++];
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20) return fail("control character in string");
            if (c != '\\') {
                out += c;
                continue;
            }
            if (p_ >= t_.size()) return fail("unterminated escape");
            char e = t_[p_++];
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
                uint32_t cp;
                if (!hex4(cp)) return false;
                if (cp >= 0xD800 && cp < 0xDC00) {
                    uint32_t lo;
                    if (t_.substr(p_, 2) != "\\u") return fail("lone high surrogate");
                    p_ += 2;
                    if (!hex4(lo)) return false;
                    if (lo < 0xDC00 || lo >= 0xE000) return fail("bad low surrogate");
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                } else if (cp >= 0xDC00 && cp < 0xE000) {
                    return fail("lone low surrogate");
                }
                appendUtf8(out, cp);
                break;
            }
            default: return fail("bad escape");
            }
        }
    }

    bool num(Value& out) {
        size_t start = p_;
        if (p_ < t_.size() && t_[p_] == '-') ++p_;
        if (p_ >= t_.size() || t_[p_] < '0' || t_[p_] > '9') return fail("invalid value");
        if (t_[p_] == '0') {
            ++p_;
        } else {
            while (p_ < t_.size() && t_[p_] >= '0' && t_[p_] <= '9') ++p_;
        }
        bool integral = true;
        if (p_ < t_.size() && t_[p_] == '.') {
            integral = false;
            ++p_;
            size_t digits = p_;
            while (p_ < t_.size() && t_[p_] >= '0' && t_[p_] <= '9') ++p_;
            if (p_ == digits) return fail("missing fraction digits");
        }
        if (p_ < t_.size() && (t_[p_] == 'e' || t_[p_] == 'E')) {
            integral = false;
            ++p_;
            if (p_ < t_.size() && (t_[p_] == '+' || t_[p_] == '-')) ++p_;
            size_t digits = p_;
            while (p_ < t_.size() && t_[p_] >= '0' && t_[p_] <= '9') ++p_;
            if (p_ == digits) return fail("missing exponent digits");
        }
        const char* first = t_.data() + start;
        const char* last = t_.data() + p_;
        if (integral) {
            int64_t i = 0;
            auto r = std::from_chars(first, last, i);
            if (r.ec == std::errc() && r.ptr == last) {
                out = Value::integer(i);
                return true;
            }
        }
        double d = 0;
        auto r = std::from_chars(first, last, d);
        if (r.ec != std::errc() || r.ptr != last) return fail("number out of range");
        out = Value::number(d);
        return true;
    }

    bool arr(Value& out, int depth) {
        ++p_;
        out = Value::array();
        ws();
        if (p_ < t_.size() && t_[p_] == ']') {
            ++p_;
            return true;
        }
        while (true) {
            Value item;
            ws();
            if (!value(item, depth + 1)) return false;
            out.push(std::move(item));
            ws();
            if (p_ >= t_.size()) return fail("unterminated array");
            char c = t_[p_++];
            if (c == ']') return true;
            if (c != ',') return fail("expected , or ]");
        }
    }

    bool obj(Value& out, int depth) {
        ++p_;
        out = Value::object();
        ws();
        if (p_ < t_.size() && t_[p_] == '}') {
            ++p_;
            return true;
        }
        while (true) {
            ws();
            if (p_ >= t_.size() || t_[p_] != '"') return fail("expected key");
            std::string key;
            if (!str(key)) return false;
            ws();
            if (p_ >= t_.size() || t_[p_] != ':') return fail("expected :");
            ++p_;
            ws();
            Value item;
            if (!value(item, depth + 1)) return false;
            if (out.find(key)) return fail("duplicate key");
            out.set(std::move(key), std::move(item));
            ws();
            if (p_ >= t_.size()) return fail("unterminated object");
            char c = t_[p_++];
            if (c == '}') return true;
            if (c != ',') return fail("expected , or }");
        }
    }

    std::string_view t_;
    size_t p_{0};
    std::string err_;
};

void escapeUnit(std::string& out, uint32_t unit) {
    static const char kDigits[] = "0123456789abcdef";
    out += "\\u";
    for (int shift = 12; shift >= 0; shift -= 4) out += kDigits[(unit >> shift) & 0xF];
}

// Length of the valid UTF-8 sequence at s[i] and its code point, or 0 when the bytes are not valid UTF-8.
size_t decodeUtf8(const std::string& s, size_t i, uint32_t& cp) {
    auto b = [&](size_t k) { return static_cast<unsigned char>(s[k]); };
    unsigned char c = b(i);
    size_t n;
    uint32_t min;
    if ((c & 0xE0) == 0xC0) { n = 2; cp = c & 0x1F; min = 0x80; }
    else if ((c & 0xF0) == 0xE0) { n = 3; cp = c & 0x0F; min = 0x800; }
    else if ((c & 0xF8) == 0xF0) { n = 4; cp = c & 0x07; min = 0x10000; }
    else return 0;
    if (i + n > s.size()) return 0;
    for (size_t k = 1; k < n; ++k) {
        if ((b(i + k) & 0xC0) != 0x80) return 0;
        cp = (cp << 6) | (b(i + k) & 0x3F);
    }
    if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp < 0xE000)) return 0;
    return n;
}

void emitString(std::string& out, const std::string& s) {
    out += '"';
    for (size_t i = 0; i < s.size();) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += static_cast<char>(c);
            ++i;
        } else if (c >= 0x20 && c < 0x7F) {
            out += static_cast<char>(c);
            ++i;
        } else if (c < 0x80) {
            escapeUnit(out, c);
            ++i;
        } else {
            uint32_t cp = 0;
            size_t n = decodeUtf8(s, i, cp);
            if (n == 0) {
                escapeUnit(out, c);
                ++i;
                continue;
            }
            if (cp >= 0x10000) {
                cp -= 0x10000;
                escapeUnit(out, 0xD800 + (cp >> 10));
                escapeUnit(out, 0xDC00 + (cp & 0x3FF));
            } else {
                escapeUnit(out, cp);
            }
            i += n;
        }
    }
    out += '"';
}

void emitTo(std::string& out, const Value& v) {
    switch (v.type()) {
    case Type::Null: out += "null"; break;
    case Type::Bool: out += v.asBool() ? "true" : "false"; break;
    case Type::Int: out += std::to_string(v.asInt()); break;
    case Type::Double: {
        double d = v.asDouble();
        if (!std::isfinite(d)) {
            out += "null";
            break;
        }
        char buf[32];
        auto r = std::to_chars(buf, buf + sizeof buf, d);
        out.append(buf, r.ptr);
        break;
    }
    case Type::String: emitString(out, v.asString()); break;
    case Type::Array: {
        out += '[';
        bool first = true;
        for (const auto& item : v.items()) {
            if (!first) out += ',';
            first = false;
            emitTo(out, item);
        }
        out += ']';
        break;
    }
    case Type::Object: {
        out += '{';
        bool first = true;
        for (const auto& [k, item] : v.members()) {
            if (!first) out += ',';
            first = false;
            emitString(out, k);
            out += ':';
            emitTo(out, item);
        }
        out += '}';
        break;
    }
    }
}

} // namespace

bool parse(std::string_view text, Value& out, std::string* err) {
    Value v;
    if (!Parser(text).run(v, err)) {
        out = Value();
        return false;
    }
    out = std::move(v);
    return true;
}

std::string emit(const Value& v) {
    std::string out;
    emitTo(out, v);
    return out;
}

std::string hex(uint64_t v) {
    char buf[24] = {'0', 'x'};
    auto r = std::to_chars(buf + 2, buf + sizeof buf, v, 16);
    return std::string(buf, r.ptr);
}

bool parseHex(std::string_view s, uint64_t& out) {
    if (s.size() < 3 || s.size() > 18 || s[0] != '0' || (s[1] != 'x' && s[1] != 'X')) return false;
    uint64_t v = 0;
    for (size_t i = 2; i < s.size(); ++i) {
        int d = hexDigit(s[i]);
        if (d < 0) return false;
        v = (v << 4) | static_cast<uint64_t>(d);
    }
    out = v;
    return true;
}

std::string hexBytes(const uint8_t* data, size_t len) {
    static const char kDigits[] = "0123456789abcdef";
    std::string out(len * 2, '0');
    for (size_t i = 0; i < len; ++i) {
        out[2 * i] = kDigits[data[i] >> 4];
        out[2 * i + 1] = kDigits[data[i] & 0xF];
    }
    return out;
}

bool parseHexBytes(std::string_view s, std::vector<uint8_t>& out) {
    if (s.size() % 2 != 0) return false;
    std::vector<uint8_t> bytes(s.size() / 2);
    for (size_t i = 0; i < bytes.size(); ++i) {
        int hi = hexDigit(s[2 * i]);
        int lo = hexDigit(s[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        bytes[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    out = std::move(bytes);
    return true;
}

} // namespace ol::parity::json
