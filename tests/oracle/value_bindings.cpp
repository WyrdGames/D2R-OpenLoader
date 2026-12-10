// SPDX-License-Identifier: LGPL-3.0-or-later
#include "value_bindings.hpp"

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

// `"text"` with an optional trailing comment; anything else is not a string.
bool parse_string(std::string_view v, std::string *out) {
    v = trim(v);
    if (v.size() < 2 || v.front() != '"') return false;
    const size_t end = v.find('"', 1);
    if (end == std::string_view::npos) return false;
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
        if (ol_cr_bindings_get(b, e.name.c_str(), &bound_kind, &bound)) {
            ++stats->kept_fake;
        } else if (is_const) {
            ol_cr_bindings_set_const(b, e.name.c_str(), e.value);
            ++stats->consts;
        } else {
            ol_cr_bindings_set_field(b, e.name.c_str(), e.value);
            ++stats->fields;
        }
    }
    e = Entry{};
}

} // namespace

bool apply_value_bindings(std::istream &in, ol_cr_bindings_t *bindings, ValueBindingStats *stats, std::string *error) {
    ValueBindingStats local;
    if (!stats) stats = &local;
    Entry entry;
    std::string raw;
    size_t number = 0;
    while (std::getline(in, raw)) {
        ++number;
        const std::string_view line = trim(raw);
        if (line.empty() || line.front() == '#') continue;
        if (line.front() == '[') {
            finish(entry, bindings, stats);
            entry.open = line == "[[binding]]";
            continue;
        }
        if (!entry.open) continue;
        const size_t eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        const std::string_view key = trim(line.substr(0, eq));
        const std::string_view rest = line.substr(eq + 1);
        // Only these three keys are looked at; addresses, hosts and evidence references are never parsed.
        if (key == "name") {
            if (!parse_string(rest, &entry.name)) entry.name.clear();
        } else if (key == "kind") {
            if (!parse_string(rest, &entry.kind)) entry.kind.clear();
        } else if (key == "value") {
            entry.has_value = true;
            entry.bad_value = !parse_int(rest, &entry.value);
        }
    }
    finish(entry, bindings, stats);
    if (in.bad()) {
        if (error) *error = "read error after line " + std::to_string(number);
        return false;
    }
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
    // The path as given, then the real file it names: a symlink alias of a file under evidence/ is refused too, and the
    // file that gets opened is the one that was checked.
    if (in_evidence(fs::path(path).lexically_normal()))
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
