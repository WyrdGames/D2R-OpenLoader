/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "settings_value.h"

#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <string_view>
#include <system_error>

namespace openloader::ui_ext {

namespace {

bool parseInt(std::string_view t, int64_t& out) {
    std::string digits;
    bool neg = false;
    int base = 10;
    if (!t.empty() && (t[0] == '+' || t[0] == '-')) {
        neg = t[0] == '-';
        t.remove_prefix(1);
    } else if (t.size() > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X')) {
        base = 16;
        t.remove_prefix(2);
    }
    if (t.empty()) return false;
    // TOML: underscores only between digits.
    for (size_t i = 0; i < t.size(); ++i) {
        const char c = t[i];
        if (c == '_') {
            if (i == 0 || i + 1 == t.size() || t[i - 1] == '_') return false;
            continue;
        }
        digits.push_back(c);
    }
    if (base == 10 && digits.size() > 1 && digits[0] == '0') return false; // no leading zeros
    uint64_t mag = 0;
    const auto r = std::from_chars(digits.data(), digits.data() + digits.size(), mag, base);
    if (r.ec != std::errc {} || r.ptr != digits.data() + digits.size()) return false;
    if (neg) {
        if (mag > static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) + 1u) return false;
        out = mag == static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) + 1u
                  ? std::numeric_limits<int64_t>::min()
                  : -static_cast<int64_t>(mag);
    } else {
        if (mag > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) return false;
        out = static_cast<int64_t>(mag);
    }
    return true;
}

bool parseFloat(std::string_view t, double& out) {
    int64_t i = 0;
    if (parseInt(t, i)) {
        out = static_cast<double>(i);
        return true;
    }
    std::string s;
    for (size_t k = 0; k < t.size(); ++k) {
        if (t[k] == '_') {
            if (k == 0 || k + 1 == t.size()) return false;
            continue;
        }
        s.push_back(t[k]);
    }
    const char* b = s.data();
    if (!s.empty() && s[0] == '+') ++b;
    if (b == s.data() + s.size()) return false;
    // TOML floats need a digit on both sides of '.'.
    const size_t dot = s.find('.');
    if (dot != std::string::npos) {
        if (dot == 0 || dot + 1 >= s.size()) return false;
        const auto isDigit = [](char c) { return c >= '0' && c <= '9'; };
        if (!isDigit(s[dot - 1]) || !isDigit(s[dot + 1])) return false;
    }
    double v = 0;
    const auto r = std::from_chars(b, s.data() + s.size(), v, std::chars_format::general);
    if (r.ec != std::errc {} || r.ptr != s.data() + s.size() || !std::isfinite(v)) return false;
    out = v;
    return true;
}

void appendUtf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

bool parseString(std::string_view t, std::string& out) {
    if (t.size() < 2) return false;
    const char q = t.front();
    if ((q != '"' && q != '\'') || t.back() != q) return false;
    std::string_view body = t.substr(1, t.size() - 2);
    out.clear();
    for (size_t i = 0; i < body.size(); ++i) {
        const auto c = static_cast<unsigned char>(body[i]);
        if ((c < 0x20 && c != '\t') || c == 0x7F) return false;
        if (c == static_cast<unsigned char>(q)) return false; // unescaped quote inside
        if (q == '\'' || c != '\\') {
            out.push_back(static_cast<char>(c));
            continue;
        }
        if (++i >= body.size()) return false;
        switch (body[i]) {
        case 'b': out.push_back('\b'); break;
        case 't': out.push_back('\t'); break;
        case 'n': out.push_back('\n'); break;
        case 'f': out.push_back('\f'); break;
        case 'r': out.push_back('\r'); break;
        case '"': out.push_back('"'); break;
        case '\\': out.push_back('\\'); break;
        case 'u':
        case 'U': {
            const size_t n = body[i] == 'u' ? 4 : 8;
            if (i + n >= body.size()) return false;
            uint32_t cp = 0;
            const auto r = std::from_chars(body.data() + i + 1, body.data() + i + 1 + n, cp, 16);
            if (r.ec != std::errc {} || r.ptr != body.data() + i + 1 + n) return false;
            if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
            appendUtf8(out, cp);
            i += n;
            break;
        }
        default:
            return false;
        }
    }
    return true;
}

} // namespace

bool ParseSettingValue(uint32_t kind, const char* text, ConfigValue& out) {
    if (text == nullptr) return false;
    const std::string_view t(text);
    out = ConfigValue {};
    switch (kind) {
    case OL_SETTING_BOOL:
        out.type = ConfigType::Bool;
        if (t == "true") { out.b = true; return true; }
        if (t == "false") { out.b = false; return true; }
        return false;
    case OL_SETTING_INT:
        out.type = ConfigType::Int;
        return parseInt(t, out.i);
    case OL_SETTING_COLOR:
        out.type = ConfigType::Int;
        return parseInt(t, out.i) && out.i >= 0 && out.i <= 0xFFFFFFFFll;
    case OL_SETTING_FLOAT:
        out.type = ConfigType::Float;
        return parseFloat(t, out.f);
    case OL_SETTING_CHOICE:
    case OL_SETTING_STRING:
    case OL_SETTING_HOTKEY:
        out.type = ConfigType::String;
        return parseString(t, out.s);
    default:
        return false;
    }
}

ol_result CheckSettingRange(uint32_t kind, double minValue, double maxValue, const std::vector<std::string>& choices,
                            const ConfigValue& v) noexcept {
    const bool ranged = maxValue > minValue;
    if (kind == OL_SETTING_INT && ranged) {
        const double d = static_cast<double>(v.i);
        if (d < minValue || d > maxValue) return OL_ERR_INVALID_ARG;
    }
    if (kind == OL_SETTING_FLOAT && ranged && (v.f < minValue || v.f > maxValue)) return OL_ERR_INVALID_ARG;
    if (kind == OL_SETTING_CHOICE) {
        for (const auto& c : choices) {
            if (c == v.s) return OL_OK;
        }
        return OL_ERR_INVALID_ARG;
    }
    return OL_OK;
}

bool SettingAcceptsType(uint32_t kind, ConfigType type) noexcept {
    switch (kind) {
    case OL_SETTING_BOOL: return type == ConfigType::Bool;
    case OL_SETTING_INT:
    case OL_SETTING_COLOR: return type == ConfigType::Int;
    case OL_SETTING_FLOAT: return type == ConfigType::Float || type == ConfigType::Int;
    case OL_SETTING_CHOICE:
    case OL_SETTING_STRING:
    case OL_SETTING_HOTKEY: return type == ConfigType::String;
    default: return false;
    }
}

bool SameConfigValue(const ConfigValue& a, const ConfigValue& b) noexcept {
    if (a.type != b.type) {
        // An integer already in the table equals the same float.
        if (a.type == ConfigType::Int && b.type == ConfigType::Float) return static_cast<double>(a.i) == b.f;
        if (a.type == ConfigType::Float && b.type == ConfigType::Int) return a.f == static_cast<double>(b.i);
        return false;
    }
    switch (a.type) {
    case ConfigType::Bool: return a.b == b.b;
    case ConfigType::Int: return a.i == b.i;
    case ConfigType::Float: return a.f == b.f;
    case ConfigType::String: return a.s == b.s;
    }
    return false;
}

std::string FormatConfigValue(const ConfigValue& v) {
    switch (v.type) {
    case ConfigType::Bool:
        return v.b ? "true" : "false";
    case ConfigType::Int:
        return std::to_string(v.i);
    case ConfigType::Float: {
        char buf[64];
        const auto r = std::to_chars(buf, buf + sizeof(buf), v.f);
        std::string s(buf, r.ptr);
        if (s.find_first_of(".eE") == std::string::npos) s += ".0";
        return s;
    }
    case ConfigType::String: {
        std::string s = "\"";
        for (const char ch : v.s) {
            const auto c = static_cast<unsigned char>(ch);
            switch (ch) {
            case '"': s += "\\\""; break;
            case '\\': s += "\\\\"; break;
            case '\n': s += "\\n"; break;
            case '\t': s += "\\t"; break;
            case '\r': s += "\\r"; break;
            case '\b': s += "\\b"; break;
            case '\f': s += "\\f"; break;
            default:
                if (c < 0x20 || c == 0x7F) {
                    char esc[8];
                    static const char* hex = "0123456789ABCDEF";
                    esc[0] = '\\'; esc[1] = 'u'; esc[2] = '0'; esc[3] = '0';
                    esc[4] = hex[c >> 4]; esc[5] = hex[c & 0xF]; esc[6] = '\0';
                    s += esc;
                } else {
                    s.push_back(ch);
                }
            }
        }
        s += "\"";
        return s;
    }
    }
    return {};
}

} // namespace openloader::ui_ext
