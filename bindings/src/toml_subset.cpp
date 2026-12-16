// PRIVATE. Strict parser for the TOML subset in toml_subset.hpp.
#include "toml_subset.hpp"

#include <cctype>

namespace olp::toml {
namespace {

struct Cursor {
    std::string_view s;
    size_t           i = 0;

    bool  done() const { return i >= s.size(); }
    char  peek() const { return done() ? '\0' : s[i]; }
    void  skip_ws() {
        while (!done() && (s[i] == ' ' || s[i] == '\t')) ++i;
    }
};

bool is_bare_key_char(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-';
}

bool parse_key(Cursor &c, std::string &key) {
    size_t start = c.i;
    while (!c.done() && is_bare_key_char(c.peek())) ++c.i;
    key.assign(c.s.substr(start, c.i - start));
    return !key.empty();
}

bool parse_string(Cursor &c, std::string &out, std::string &why) {
    if (c.peek() != '"') {
        why = "expected '\"'";
        return false;
    }
    ++c.i;
    out.clear();
    while (!c.done()) {
        char ch = c.s[c.i++];
        if (ch == '"') return true;
        if (ch == '\\') {
            if (c.done()) break;
            char e = c.s[c.i++];
            switch (e) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case 'n': out.push_back('\n'); break;
            case 't': out.push_back('\t'); break;
            default: why = "unsupported escape"; return false;
            }
            continue;
        }
        out.push_back(ch);
    }
    why = "unterminated string";
    return false;
}

bool parse_integer(Cursor &c, Value &out, std::string &why) {
    int  base = 10;
    bool neg = false;
    if (c.peek() == '-') {
        neg = true;
        ++c.i;
    } else if (c.peek() == '+') {
        ++c.i;
    }
    if (c.s.substr(c.i, 2) == "0x" || c.s.substr(c.i, 2) == "0X") {
        base = 16;
        c.i += 2;
    }
    uint64_t mag = 0;
    bool     any = false;
    bool     last_us = true;
    while (!c.done()) {
        char ch = c.peek();
        if (ch == '_') {
            if (last_us) {
                why = "misplaced '_' in integer";
                return false;
            }
            last_us = true;
            ++c.i;
            continue;
        }
        int d;
        if (ch >= '0' && ch <= '9') d = ch - '0';
        else if (base == 16 && ch >= 'a' && ch <= 'f') d = ch - 'a' + 10;
        else if (base == 16 && ch >= 'A' && ch <= 'F') d = ch - 'A' + 10;
        else break;
        if (mag > (UINT64_MAX - static_cast<uint64_t>(d)) / static_cast<uint64_t>(base)) {
            why = "integer overflow";
            return false;
        }
        mag = mag * static_cast<uint64_t>(base) + static_cast<uint64_t>(d);
        any = true;
        last_us = false;
        ++c.i;
    }
    if (!any || last_us) {
        why = "malformed integer";
        return false;
    }
    constexpr uint64_t kInt64Max = static_cast<uint64_t>(INT64_MAX);
    if (neg) {
        if (mag > kInt64Max + 1ULL) {
            why = "signed integer overflow";
            return false;
        }
        if (mag == 0) {
            out.is_negative = false;
            out.integer = 0;
            out.signed_integer = 0;
        } else if (mag == kInt64Max + 1ULL) {
            out.is_negative = true;
            out.signed_integer = INT64_MIN;
            out.integer = 0;
        } else {
            out.is_negative = true;
            out.signed_integer = -static_cast<int64_t>(mag);
            out.integer = 0;
        }
    } else {
        out.is_negative = false;
        out.integer = mag;
        out.signed_integer = (mag <= kInt64Max) ? static_cast<int64_t>(mag) : 0;
    }
    return true;
}

bool parse_value(Cursor &c, Value &v, std::string &why) {
    if (c.peek() == '"') {
        v.type = Value::Type::String;
        return parse_string(c, v.str, why);
    }
    if (c.peek() == '[') {
        v.type = Value::Type::StringArray;
        ++c.i;
        c.skip_ws();
        if (c.peek() == ']') {
            ++c.i;
            return true;
        }
        for (;;) {
            std::string item;
            c.skip_ws();
            if (!parse_string(c, item, why)) return false;
            v.array.push_back(std::move(item));
            c.skip_ws();
            if (c.peek() == ',') {
                ++c.i;
                continue;
            }
            if (c.peek() == ']') {
                ++c.i;
                return true;
            }
            why = "expected ',' or ']' in array";
            return false;
        }
    }
    v.type = Value::Type::Integer;
    return parse_integer(c, v, why);
}

bool rest_is_blank(Cursor &c) {
    c.skip_ws();
    return c.done() || c.peek() == '#';
}

} // namespace

bool parse(std::string_view text, Document &out, std::string &error) {
    out = Document{};
    Table *current = &out.root;
    int    line_no = 0;
    size_t pos = 0;
    auto fail = [&](const std::string &why) {
        error = "line " + std::to_string(line_no) + ": " + why;
        return false;
    };

    while (pos <= text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string_view::npos) eol = text.size();
        std::string_view raw = text.substr(pos, eol - pos);
        if (!raw.empty() && raw.back() == '\r') raw.remove_suffix(1);
        pos = eol + 1;
        ++line_no;

        Cursor c{raw};
        c.skip_ws();
        if (c.done() || c.peek() == '#') {
            if (eol == text.size()) break;
            continue;
        }

        if (c.peek() == '[') {
            bool array = c.s.substr(c.i, 2) == "[[";
            c.i += array ? 2 : 1;
            std::string name;
            if (!parse_key(c, name)) return fail("bad table name");
            if (c.s.substr(c.i, array ? 2 : 1) != (array ? "]]" : "]")) return fail("bad table header");
            c.i += array ? 2 : 1;
            if (!rest_is_blank(c)) return fail("trailing text after table header");
            if (array) {
                if (out.tables.count(name)) return fail("'" + name + "' is already a table");
                auto &vec = out.arrays[name];
                vec.emplace_back();
                current = &vec.back();
            } else {
                if (out.arrays.count(name)) return fail("'" + name + "' is already an array of tables");
                if (out.tables.count(name)) return fail("duplicate table '" + name + "'");
                current = &out.tables[name];
            }
            current->line = line_no;
        } else {
            std::string key;
            if (!parse_key(c, key)) return fail("expected key");
            c.skip_ws();
            if (c.peek() != '=') return fail("expected '=' after '" + key + "'");
            ++c.i;
            c.skip_ws();
            Value v;
            v.line = line_no;
            std::string why;
            if (!parse_value(c, v, why)) return fail(why);
            if (!rest_is_blank(c)) return fail("trailing text after value of '" + key + "'");
            if (current->values.count(key)) return fail("duplicate key '" + key + "'");
            current->values.emplace(std::move(key), std::move(v));
        }
        if (eol == text.size()) break;
    }
    return true;
}

} // namespace olp::toml
