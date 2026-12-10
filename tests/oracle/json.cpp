// SPDX-License-Identifier: LGPL-3.0-or-later
#include "json.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>

namespace oracle::json {

const Value *Value::get(std::string_view key) const {
    if (kind != Kind::Object) return nullptr;
    auto it = obj.find(key);
    return it == obj.end() ? nullptr : &it->second;
}

namespace {

struct Parser {
    std::string_view s;
    size_t pos = 0;
    std::string err;
    int depth = 0;

    bool fail(const char *what) {
        if (err.empty()) err = std::string(what) + " at offset " + std::to_string(pos);
        return false;
    }

    void ws() {
        while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\n' || s[pos] == '\r')) ++pos;
    }

    bool literal(std::string_view word) {
        if (s.substr(pos, word.size()) != word) return fail("bad literal");
        pos += word.size();
        return true;
    }

    static void put_utf8(std::string &out, uint32_t cp) {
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

    bool hex4(uint32_t &cp) {
        if (pos + 4 > s.size()) return fail("short \\u escape");
        cp = 0;
        for (int k = 0; k < 4; ++k) {
            char c = s[pos++];
            cp <<= 4;
            if (c >= '0' && c <= '9') cp |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') cp |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') cp |= static_cast<uint32_t>(c - 'A' + 10);
            else return fail("bad \\u escape");
        }
        return true;
    }

    bool string(std::string &out) {
        ++pos;
        while (pos < s.size()) {
            char c = s[pos++];
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20) return fail("control character in string");
            if (c != '\\') {
                out += c;
                continue;
            }
            if (pos >= s.size()) break;
            char e = s[pos++];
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
                if (!hex4(cp)) return false;
                if (cp >= 0xD800 && cp < 0xDC00 && s.substr(pos, 2) == "\\u") {
                    pos += 2;
                    uint32_t lo = 0;
                    if (!hex4(lo)) return false;
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                }
                put_utf8(out, cp);
                break;
            }
            default: return fail("bad escape");
            }
        }
        return fail("unterminated string");
    }

    bool number(Value &v) {
        size_t start = pos;
        if (pos < s.size() && s[pos] == '-') ++pos;
        bool integral = true;
        while (pos < s.size()) {
            char c = s[pos];
            if (c >= '0' && c <= '9') { ++pos; continue; }
            if (c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-') { integral = false; ++pos; continue; }
            break;
        }
        std::string tok(s.substr(start, pos - start));
        if (tok.empty() || tok == "-") return fail("bad number");
        v.kind = Value::Kind::Number;
        char *end = nullptr;
        if (integral) {
            errno = 0;
            long long ll = std::strtoll(tok.c_str(), &end, 10);
            if (errno == 0 && *end == '\0') {
                v.num_is_int = true;
                v.i = ll;
                v.num = static_cast<double>(ll);
                return true;
            }
        }
        v.num = std::strtod(tok.c_str(), &end);
        if (*end != '\0') return fail("bad number");
        return true;
    }

    bool value(Value &v) {
        if (++depth > 64) return fail("nesting too deep");
        ws();
        if (pos >= s.size()) return fail("unexpected end");
        bool ok = true;
        switch (s[pos]) {
        case 'n': ok = literal("null"); v.kind = Value::Kind::Null; break;
        case 't': ok = literal("true"); v.kind = Value::Kind::Bool; v.b = true; break;
        case 'f': ok = literal("false"); v.kind = Value::Kind::Bool; v.b = false; break;
        case '"': v.kind = Value::Kind::String; ok = string(v.str); break;
        case '[': {
            v.kind = Value::Kind::Array;
            ++pos;
            ws();
            if (pos < s.size() && s[pos] == ']') { ++pos; break; }
            while (ok) {
                v.arr.emplace_back();
                if (!value(v.arr.back())) return false;
                ws();
                if (pos < s.size() && s[pos] == ',') { ++pos; continue; }
                if (pos < s.size() && s[pos] == ']') { ++pos; break; }
                return fail("expected , or ]");
            }
            break;
        }
        case '{': {
            v.kind = Value::Kind::Object;
            ++pos;
            ws();
            if (pos < s.size() && s[pos] == '}') { ++pos; break; }
            while (ok) {
                ws();
                if (pos >= s.size() || s[pos] != '"') return fail("expected key");
                std::string key;
                if (!string(key)) return false;
                ws();
                if (pos >= s.size() || s[pos] != ':') return fail("expected :");
                ++pos;
                Value child;
                if (!value(child)) return false;
                v.obj[std::move(key)] = std::move(child);
                ws();
                if (pos < s.size() && s[pos] == ',') { ++pos; continue; }
                if (pos < s.size() && s[pos] == '}') { ++pos; break; }
                return fail("expected , or }");
            }
            break;
        }
        default: ok = number(v); break;
        }
        --depth;
        return ok;
    }
};

} // namespace

std::optional<Value> parse(std::string_view text, std::string *error) {
    Parser p;
    p.s = text;
    Value v;
    if (!p.value(v)) {
        if (error) *error = p.err;
        return std::nullopt;
    }
    p.ws();
    if (p.pos != text.size()) {
        if (error) *error = "trailing characters at offset " + std::to_string(p.pos);
        return std::nullopt;
    }
    return v;
}

void append_string(std::string &out, std::string_view text) {
    out += '"';
    for (char c : text) {
        unsigned char u = static_cast<unsigned char>(c);
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (u < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", u);
                out += buf;
            } else {
                out += c;
            }
        }
    }
    out += '"';
}

} // namespace oracle::json
