// SPDX-License-Identifier: LGPL-3.0-or-later
#include "value_bindings.hpp"

#include "fake_game.hpp"

#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string_view>

namespace oracle {

namespace {

std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

// `"text"` on one line with an optional trailing comment; anything else is not a string. A string with an escape is
// not a name or kind this reader knows, so it is refused rather than half decoded.
bool parse_string(std::string_view v, std::string *out) {
    v = trim(v);
    if (v.size() < 2 || v.front() != '"' || v.substr(0, 3) == "\"\"\"") return false;
    const size_t end = v.find('"', 1);
    if (end == std::string_view::npos) return false;
    if (v.substr(1, end - 1).find('\\') != std::string_view::npos) return false;
    const std::string_view rest = trim(v.substr(end + 1));
    if (!rest.empty() && rest.front() != '#') return false;
    out->assign(v.substr(1, end - 1));
    return true;
}

// Decimal or 0x hex, an optional sign and `_` separators, then an optional comment. Values past 63 bits wrap to the
// two's-complement intptr_t, as the original constants are 64-bit patterns.
bool parse_int(std::string_view v, intptr_t *out) {
    const size_t hash = v.find('#');
    if (hash != std::string_view::npos) v = v.substr(0, hash);
    v = trim(v);
    std::string digits;
    for (char c : v)
        if (c != '_') digits += c;
    if (digits.empty()) return false;
    errno = 0;
    char *end = nullptr;
    const bool negative = digits.front() == '-';
    const char *begin = digits.c_str() + (negative || digits.front() == '+' ? 1 : 0);
    const unsigned long long u = std::strtoull(begin, &end, 0);
    if (errno != 0 || end == begin || *end != '\0') return false;
    *out = static_cast<intptr_t>(negative ? 0 - u : u);
    return true;
}

// Where a TOML value ends. A value may continue on later lines: a multiline string (""" or '''), or an array or inline
// table that is still open. Text in any of these is value text, never a key, so lines inside it are not looked at as
// `key = value` or `[table]` lines. Returns false (with *error) when the file ends inside a value or a one-line
// string is not closed on its line; *multiline tells the caller the value spanned lines.
bool skip_value(std::istream &in, std::string_view first, size_t *number, bool *multiline, std::string *error) {
    enum class Mode { Normal, Basic, Literal, MultiBasic, MultiLiteral };
    Mode mode = Mode::Normal;
    int depth = 0;
    *multiline = false;
    std::string line(first);
    const size_t start = *number;
    for (;;) {
        bool comment = false;
        for (size_t i = 0; i < line.size() && !comment; ++i) {
            const char c = line[i];
            switch (mode) {
            case Mode::Normal:
                if (c == '#') comment = true;
                else if (c == '"' || c == '\'') {
                    const bool triple = line.compare(i, 3, std::string(3, c)) == 0;
                    mode = triple ? (c == '"' ? Mode::MultiBasic : Mode::MultiLiteral)
                                  : (c == '"' ? Mode::Basic : Mode::Literal);
                    if (triple) i += 2;
                } else if (c == '[' || c == '{') {
                    ++depth;
                } else if (c == ']' || c == '}') {
                    if (--depth < 0) depth = 0;
                }
                break;
            case Mode::Basic:
            case Mode::MultiBasic:
                if (c == '\\') ++i;
                else if (mode == Mode::Basic && c == '"') mode = Mode::Normal;
                else if (mode == Mode::MultiBasic && line.compare(i, 3, "\"\"\"") == 0) {
                    // up to two further quotes before the closing three belong to the string
                    while (line.compare(i + 1, 3, "\"\"\"") == 0) ++i;
                    i += 2;
                    mode = Mode::Normal;
                }
                break;
            case Mode::Literal:
            case Mode::MultiLiteral:
                if (mode == Mode::Literal && c == '\'') mode = Mode::Normal;
                else if (mode == Mode::MultiLiteral && line.compare(i, 3, "\'\'\'") == 0) {
                    while (line.compare(i + 1, 3, "\'\'\'") == 0) ++i;
                    i += 2;
                    mode = Mode::Normal;
                }
                break;
            }
        }
        if (mode == Mode::Basic || mode == Mode::Literal) {
            *error = "line " + std::to_string(*number) + ": a string is not closed on its line";
            return false;
        }
        if (mode == Mode::Normal && depth == 0) return true;
        if (!std::getline(in, line)) {
            *error = "line " + std::to_string(start) + ": the value is not closed before the end of the file";
            return false;
        }
        ++*number;
        *multiline = true;
    }
}

struct Entry {
    bool open = false;
    std::string name;
    std::string kind;
    bool has_value = false;
    intptr_t value = 0;
    bool bad_value = false;
};

bool starts_with(const std::string &s, const char *prefix) { return s.rfind(prefix, 0) == 0; }

void finish(Entry &e, ol_cr_bindings_t *b, ValueBindingStats *stats) {
    if (!e.open) return;
    const bool is_const = e.kind == "const" && starts_with(e.name, "game.const.");
    const bool is_field = e.kind == "field" && starts_with(e.name, "game.field.");
    if (!(is_const || is_field) || !e.has_value || e.bad_value) {
        ++stats->ignored;
    } else {
        ol_cr_binding_kind_t bound_kind;
        ol_cr_binding_value_t bound{};
        // Synthetic-only default in fake_game.cpp; a real bindings table supplies the game's BitStream offset.
        const bool allow_override = is_field && e.name == "game.field.bit_reader.overflow";
        if (!allow_override && ol_cr_bindings_get(b, e.name.c_str(), &bound_kind, &bound)) {
            ++stats->kept_fake;
        } else if (is_const) {
            ol_cr_bindings_set_const(b, e.name.c_str(), e.value);
            ++stats->consts;
        } else {
            ol_cr_bindings_set_field(b, e.name.c_str(), e.value);
            if (e.name == "game.field.BitStream.buffer" || e.name == "game.field.bit_reader.overflow")
                fake_game_set_real_bitstream(true);
            ++stats->fields;
        }
    }
    e = Entry{};
}

// The key of a `key = value` line when it is a bare key (`name`, `kind`, `value`, ...). A quoted or dotted key is
// reported as not bare: it is never one of the three this reader looks at.
bool split_key(std::string_view line, std::string_view *key, std::string_view *rest, bool *bare) {
    bool quoted = false;
    size_t eq = std::string_view::npos;
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '"' || line[i] == '\'') {
            quoted = true;
            const char q = line[i];
            while (++i < line.size() && line[i] != q) {
            }
        } else if (line[i] == '=') {
            eq = i;
            break;
        }
    }
    if (eq == std::string_view::npos) return false;
    *key = trim(line.substr(0, eq));
    *rest = line.substr(eq + 1);
    *bare = !quoted && key->find('.') == std::string_view::npos;
    return !key->empty();
}

} // namespace

bool apply_value_bindings(std::istream &in, ol_cr_bindings_t *bindings, ValueBindingStats *stats, std::string *error) {
    ValueBindingStats local;
    if (!stats) stats = &local;
    Entry entry;
    std::string raw;
    size_t number = 0;
    auto fail = [&](const std::string &why) {
        if (error) *error = why;
        return false;
    };
    while (std::getline(in, raw)) {
        ++number;
        const std::string_view line = trim(raw);
        if (line.empty() || line.front() == '#') continue;
        if (line.front() == '[') {
            // A table header is `[name]` or `[[name]]` with an optional comment; anything else at the start of a line
            // is not a layout this reader knows.
            const size_t close = line.find(line.substr(0, 2) == "[[" ? "]]" : "]");
            const size_t width = line.substr(0, 2) == "[[" ? 2 : 1;
            if (close == std::string_view::npos) return fail("line " + std::to_string(number) + ": unsupported table header");
            const std::string_view after = trim(line.substr(close + width));
            if (!after.empty() && after.front() != '#') return fail("line " + std::to_string(number) + ": unsupported table header");
            finish(entry, bindings, stats);
            entry.open = trim(line.substr(0, close + width)) == "[[binding]]";
            continue;
        }
        std::string_view key, rest;
        bool bare = false;
        if (!split_key(line, &key, &rest, &bare))
            return fail("line " + std::to_string(number) + ": expected `key = value`, found unsupported syntax");
        // The whole value is consumed, over as many lines as it takes, whatever key it belongs to.
        bool multiline = false;
        std::string why;
        if (!skip_value(in, rest, &number, &multiline, &why)) return fail(why);
        if (!entry.open || !bare) continue;
        // Only these three keys are looked at; addresses, hosts and evidence references are never parsed.
        if (key == "name") {
            if (multiline || !parse_string(rest, &entry.name)) entry.name.clear();
        } else if (key == "kind") {
            if (multiline || !parse_string(rest, &entry.kind)) entry.kind.clear();
        } else if (key == "value") {
            entry.has_value = true;
            entry.bad_value = multiline || !parse_int(rest, &entry.value);
        }
    }
    finish(entry, bindings, stats);
    if (in.bad()) return fail("read error after line " + std::to_string(number));
    return true;
}

bool load_value_bindings(const std::string &path, ol_cr_bindings_t *bindings, ValueBindingStats *stats,
                         std::string *error) {
    namespace fs = std::filesystem;
    auto refuse = [&](const std::string &why) {
        if (error) *error = path + ": " + why;
        return false;
    };
    auto in_evidence = [](const fs::path &p) {
        for (const fs::path &part : p)
            if (part == "evidence") return true;
        return false;
    };
    // The path as given and as normalised (`evidence/..` normalises away the component the caller named), then the real file it
    // names: a symlink alias of a file under evidence/ is refused too, and the file that gets opened is the one that was checked.
    if (in_evidence(fs::path(path)) || in_evidence(fs::path(path).lexically_normal()))
        return refuse("bindings values are not read from an evidence directory");
    std::error_code ec;
    const fs::path real = fs::canonical(path, ec);
    if (ec) return refuse("cannot resolve (" + ec.message() + ")");
    if (in_evidence(real)) return refuse("bindings values are not read from an evidence directory (resolves to " +
                                         real.string() + ")");
    std::ifstream in(real);
    if (!in) return refuse("cannot open");
    return apply_value_bindings(in, bindings, stats, error);
}

} // namespace oracle
