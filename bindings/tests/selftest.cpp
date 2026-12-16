// PRIVATE. ol_private_bindings self-test: table invariants, inventory cross-check, registry fill, run_binders, COVERAGE.md.
#include "olp/bindings.h"
#include "olp/core_fns.h"

#include "openloader/compat/d2rcore_compose.h"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

int g_failures = 0;
int g_checks = 0;

void check(bool ok, const std::string &what) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
    }
}

const char *const kGroups[] = {
    "handoff", "pluginsdk", "kernel32", "widestats", "saves", "tables", "combat", "items",
    "frontend", "network", "ui", "console", "world", "other", "noname", "host",
};

const char *kind_name(ol_cr_binding_kind_t k) {
    switch (k) {
    case OL_CR_BIND_FN: return "fn";
    case OL_CR_BIND_VAR: return "var";
    case OL_CR_BIND_FIELD: return "field";
    case OL_CR_BIND_CONST: return "const";
    }
    return "?";
}

struct InvRow {
    std::string group, name, kind;
};

std::vector<InvRow> load_inventory(const std::string &path) {
    std::vector<InvRow> rows;
    std::ifstream       f(path);
    std::string         line;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream ss(line);
        InvRow             r;
        std::getline(ss, r.group, '\t');
        std::getline(ss, r.name, '\t');
        std::getline(ss, r.kind, '\t');
        rows.push_back(r);
    }
    return rows;
}

std::set<std::string> split_groups(const char *s) {
    std::set<std::string> out;
    std::stringstream     ss(s ? s : "");
    std::string           g;
    while (std::getline(ss, g, ','))
        if (!g.empty()) out.insert(g);
    return out;
}

bool parse_evidence_ref(const char *ev, const char *name, std::string &group_out) {
    if (!ev || !name) return false;
    std::string_view s(ev), n(name);
    auto colon = s.find(':');
    if (colon == std::string_view::npos || colon == 0) return false;
    if (s.substr(colon + 1) != n) return false;
    for (size_t i = 0; i < colon; ++i) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (!(std::isalnum(c) || c == '_' || c == '-')) return false;
    }
    group_out.assign(s.substr(0, colon));
    return true;
}

bool parse_toml_quoted(std::string_view s, size_t &pos, std::string &out) {
    if (pos >= s.size() || s[pos] != '"') return false;
    ++pos;
    out.clear();
    while (pos < s.size()) {
        char ch = s[pos++];
        if (ch == '"') return true;
        if (ch == '\\') {
            if (pos >= s.size()) return false;
            char e = s[pos++];
            switch (e) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case 'n': out.push_back('\n'); break;
            case 't': out.push_back('\t'); break;
            default: return false;
            }
            continue;
        }
        out.push_back(ch);
    }
    return false;
}

using EvidenceMap = std::map<std::string, std::string>;
using EvidenceCache = std::map<std::string, EvidenceMap>;

const EvidenceMap &load_evidence_group(const std::filesystem::path &dir, const std::string &group,
                                       EvidenceCache &cache) {
    auto it = cache.find(group);
    if (it != cache.end()) return it->second;
    EvidenceMap  &entries = cache[group];
    std::ifstream f(dir / (group + ".evidence.toml"), std::ios::binary);
    if (!f) return entries;
    std::string line;
    bool        in_evidence = false;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::string_view sv(line);
        size_t           p = 0;
        while (p < sv.size() && (sv[p] == ' ' || sv[p] == '\t')) ++p;
        if (p == sv.size() || sv[p] == '#') continue;
        if (sv[p] == '[') {
            in_evidence = sv.substr(p) == "[evidence]";
            continue;
        }
        if (!in_evidence) continue;
        std::string key, val;
        if (!parse_toml_quoted(sv, p, key)) continue;
        while (p < sv.size() && (sv[p] == ' ' || sv[p] == '\t')) ++p;
        if (p >= sv.size() || sv[p] != '=') continue;
        ++p;
        while (p < sv.size() && (sv[p] == ' ' || sv[p] == '\t')) ++p;
        if (!parse_toml_quoted(sv, p, val)) continue;
        entries.emplace(std::move(key), std::move(val));
    }
    return entries;
}

struct Fixture {
    olp_bindings_t *table = nullptr;
    ~Fixture() { olp_bindings_free(table); }
};

bool is_lower_hex64(const char *s) {
    if (!s || std::strlen(s) != 64) return false;
    for (size_t i = 0; i < 64; ++i) {
        char ch = s[i];
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) return false;
    }
    return true;
}

void test_olpatch_sha256() {
    const std::string base =
        "schema = \"olp-bindings/1\"\n[image]\nkey = \"k\"\ntime_date_stamp = 0x1\n"
        "size_of_image = 0x1000\nimage_base = 0x140000000\n";
    const char *const kValidSha = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

    {
        char            err[256] = {};
        olp_bindings_t *b = olp_bindings_parse(base.data(), base.size(), err, sizeof err);
        const olp_image_info_t *img = olp_bindings_image(b);
        check(b != nullptr && img != nullptr && img->olpatch_sha256 == nullptr,
              std::string("omitted olpatch_sha256 yields nullptr: ") + err);
        olp_bindings_free(b);
    }
    {
        const std::string text = base + "olpatch_sha256 = \"" + kValidSha + "\"\n";
        char              err[256] = {};
        olp_bindings_t   *b = olp_bindings_parse(text.data(), text.size(), err, sizeof err);
        const olp_image_info_t *img = olp_bindings_image(b);
        check(b != nullptr && img != nullptr && img->olpatch_sha256 != nullptr &&
                  std::strcmp(img->olpatch_sha256, kValidSha) == 0,
              std::string("valid 64 lowercase hex olpatch_sha256 parses: ") + err);
        olp_bindings_free(b);
    }

    struct BadCase {
        const char *why;
        std::string value;
    };
    const BadCase bad_cases[] = {
        {"uppercase hex olpatch_sha256", "\"0123456789ABCDEF0123456789abcdef0123456789abcdef0123456789abcdef\""},
        {"single uppercase hex olpatch_sha256", "\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdeF\""},
        {"63-char olpatch_sha256", "\"" + std::string(63, 'a') + "\""},
        {"65-char olpatch_sha256", "\"" + std::string(65, 'a') + "\""},
        {"non-hex olpatch_sha256", "\"" + std::string(63, 'a') + "g\""},
        {"empty string olpatch_sha256", "\"\""},
        {"integer olpatch_sha256", "12345"},
        {"array olpatch_sha256", "[\"" + std::string(kValidSha) + "\"]"},
    };
    for (const BadCase &bc : bad_cases) {
        const std::string text = base + "olpatch_sha256 = " + bc.value + "\n";
        char              err[256] = {};
        olp_bindings_t   *b = olp_bindings_parse(text.data(), text.size(), err, sizeof err);
        check(b == nullptr && err[0] != '\0', std::string("rejects ") + bc.why);
        olp_bindings_free(b);
    }
}

void test_negative_parses() {
    const std::string head =
        "schema = \"olp-bindings/1\"\n[image]\nkey = \"k\"\ntime_date_stamp = 0x1\n"
        "size_of_image = 0x1000\nimage_base = 0x140000000\n";
    auto rejects_raw = [&](const std::string &text, const char *why) {
        char            err[256] = {};
        olp_bindings_t *b = olp_bindings_parse(text.data(), text.size(), err, sizeof err);
        check(b == nullptr && err[0] != '\0', std::string("rejects ") + why);
        olp_bindings_free(b);
    };
    auto rejects = [&](const std::string &body, const char *why) {
        rejects_raw(head + body, why);
    };
    const char *ok_fn = "[[binding]]\nname = \"game.fn.a\"\nkind = \"fn\"\nrva = 0x10\ngroups = [\"items\"]\nevidence = \"e\"\n";
    {
        std::string text = head + ok_fn;
        char        err[256] = {};
        olp_bindings_t *b = olp_bindings_parse(text.data(), text.size(), err, sizeof err);
        check(b != nullptr && olp_bindings_count(b) == 1, std::string("accepts minimal table: ") + err);
        olp_bindings_free(b);
    }
    rejects(std::string(ok_fn) + ok_fn, "duplicate name");
    rejects("[[binding]]\nname = \"game.fn.a\"\nkind = \"fn\"\nrva = 0x0\ngroups = [\"items\"]\nevidence = \"e\"\n", "zero rva");
    rejects("[[binding]]\nname = \"game.fn.a\"\nkind = \"fn\"\nrva = 0x1000\ngroups = [\"items\"]\nevidence = \"e\"\n", "rva outside image");
    rejects("[[binding]]\nname = \"game.fn.a\"\nkind = \"fn\"\nrva = 0x10\ngroups = [\"items\"]\n", "missing evidence");
    rejects("[[binding]]\nname = \"game.fn.a\"\nkind = \"var\"\nrva = 0x10\ngroups = [\"items\"]\nevidence = \"e\"\n", "prefix/kind mismatch");
    rejects("[[binding]]\nname = \"game.fn.a\"\nkind = \"fn\"\nrva = 0x10\nvalue = 1\ngroups = [\"items\"]\nevidence = \"e\"\n", "two sources");
    rejects("[[binding]]\nname = \"game.field.a\"\nkind = \"field\"\nrva = 0x10\ngroups = [\"items\"]\nevidence = \"e\"\n", "rva on a field");
    rejects("[[binding]]\nname = \"game.fn.a\"\nkind = \"fn\"\nhost = \"nope\"\ngroups = [\"items\"]\nevidence = \"e\"\n", "unknown host fn");
    rejects("[[binding]]\nname = \"game.fn.a\"\nkind = \"fn\"\nrva = 0x10\ngroups = [\"bogus\"]\nevidence = \"e\"\n", "unknown group");
    rejects("[[binding]]\nname = \"game.fn.a\"\nkind = \"fn\"\nrva = 0x10\nextra = 1\ngroups = [\"items\"]\nevidence = \"e\"\n", "unknown key");
    rejects(std::string(ok_fn) + "[[stub]]\nname = \"game.fn.a\"\npolicy = \"off\"\ngroups = [\"items\"]\nreason = \"r\"\n", "bound and stubbed");
    rejects("[[stub]]\nname = \"core.x\"\npolicy = \"on\"\ngroups = [\"items\"]\nreason = \"r\"\n", "stub policy other than off");
    rejects("[[binding]]\nname = \"host.x\"\nkind = \"field\"\nvalue = 1\ngroups = [\"items\"]\nevidence = \"e\"\n", "host.* entry with groups");
    rejects("[[binding]]\nname = \"game.const.a\"\nkind = \"const\"\nvalue = -1\ngroups = [\"items\"]\nevidence = \"e\"\n", "negative const");
    rejects("[[binding]]\nname = \"game.fn.a\"\nkind = \"fn\"\nrva = -0x10\ngroups = [\"items\"]\nevidence = \"e\"\n", "negative rva");
    rejects_raw("schema = \"olp-bindings/1\"\n[image]\nkey = \"k\"\ntime_date_stamp = -1\nsize_of_image = 0x1000\nimage_base = 0x140000000\n",
                "negative image time_date_stamp");
    rejects_raw("schema = \"olp-bindings/1\"\n[image]\nkey = \"k\"\ntime_date_stamp = 0x1\nsize_of_image = -0x1000\nimage_base = 0x140000000\n",
                "negative image size_of_image");
    rejects_raw("schema = \"olp-bindings/1\"\n[image]\nkey = \"k\"\ntime_date_stamp = 0x1\nsize_of_image = 0x1000\nimage_base = -0x140000000\n",
                "negative image_base");
    rejects("[[binding]]\nname = \"game.field.a\"\nkind = \"field\"\nvalue = -2147483648\ngroups = [\"items\"]\nevidence = \"e\"\n",
            "INT32_MIN field value");
    rejects("[[binding]]\nname = \"game.field.a\"\nkind = \"field\"\nvalue = 2147483648\ngroups = [\"items\"]\nevidence = \"e\"\n",
            "INT32_MAX + 1 field value");
    rejects("[[binding]]\nname = \"game.field.a\"\nkind = \"field\"\nvalue = -9223372036854775809\ngroups = [\"items\"]\nevidence = \"e\"\n",
            "INT64_MIN - 1 overflow");
    rejects("[weird]\n", "unknown table");
}

void test_signed_fields() {
    const std::string text =
        "schema = \"olp-bindings/1\"\n[image]\nkey = \"k\"\ntime_date_stamp = 0x1\n"
        "size_of_image = 0x1000\nimage_base = 0x140000000\n"
        "[[binding]]\nname = \"game.field.neg_dec\"\nkind = \"field\"\nvalue = -24\ngroups = [\"items\"]\nevidence = \"e\"\n"
        "[[binding]]\nname = \"game.field.neg_hex\"\nkind = \"field\"\nvalue = -0x18\ngroups = [\"items\"]\nevidence = \"e\"\n"
        "[[binding]]\nname = \"game.field.pos_plus\"\nkind = \"field\"\nvalue = +24\ngroups = [\"items\"]\nevidence = \"e\"\n"
        "[[binding]]\nname = \"game.field.neg_zero\"\nkind = \"field\"\nvalue = -0\ngroups = [\"items\"]\nevidence = \"e\"\n"
        "[[binding]]\nname = \"game.field.pos_zero\"\nkind = \"field\"\nvalue = 0\ngroups = [\"items\"]\nevidence = \"e\"\n"
        "[[binding]]\nname = \"game.field.min_valid\"\nkind = \"field\"\nvalue = -2147483647\ngroups = [\"items\"]\nevidence = \"e\"\n"
        "[[binding]]\nname = \"game.field.max_valid\"\nkind = \"field\"\nvalue = 2147483647\ngroups = [\"items\"]\nevidence = \"e\"\n";

    char            err[256] = {};
    olp_bindings_t *b = olp_bindings_parse(text.data(), text.size(), err, sizeof err);
    check(b != nullptr && olp_bindings_count(b) == 7, std::string("parses signed field variants: ") + err);
    if (!b) return;

    struct Want {
        const char *name;
        intptr_t    value;
    };
    const Want kWant[] = {
        {"game.field.neg_dec", -24},
        {"game.field.neg_hex", -24},
        {"game.field.pos_plus", 24},
        {"game.field.neg_zero", 0},
        {"game.field.pos_zero", 0},
        {"game.field.min_valid", -2147483647},
        {"game.field.max_valid", 2147483647},
    };

    ol_cr_bindings_t *reg = ol_cr_bindings_create();
    size_t            set = olp_bindings_apply(b, 0x140000000ull, reg, err, sizeof err);
    check(set == 7, std::string("applies signed fields: ") + err);
    for (size_t i = 0; i < 7; ++i) {
        olp_binding_info_t info{};
        check(olp_bindings_at(b, i, &info) && static_cast<int64_t>(info.number) == static_cast<int64_t>(kWant[i].value),
              std::string("parsed two's-complement value for ") + kWant[i].name);
        check(ol_cr_bindings_is_bound(reg, kWant[i].name, OL_CR_BIND_FIELD),
              std::string("is_bound true for ") + kWant[i].name);
        check(ol_cr_bindings_get_field(reg, kWant[i].name) == kWant[i].value,
              std::string("get_field matches for ") + kWant[i].name);
    }
    check(!ol_cr_bindings_is_bound(reg, "game.field.unbound", OL_CR_BIND_FIELD),
          "is_bound false for unbound field");
    check(ol_cr_bindings_get_field(reg, "game.field.unbound") == 0,
          "get_field returns 0 for unbound field");

    ol_cr_bindings_destroy(reg);
    olp_bindings_free(b);
}

void test_table(const olp_bindings_t *b, const std::vector<InvRow> &inv, const std::filesystem::path &evidence_dir) {
    const olp_image_info_t *img = olp_bindings_image(b);
    check(img && std::strcmp(img->key, "d2r-91923-clean") == 0, "image key is d2r-91923-clean");
    check(img && img->time_date_stamp == 0x69a774a9u && img->size_of_image == 0x03e27000u &&
              img->image_base == 0x140000000ull,
          "image identity matches image metadata");
    if (img && img->olpatch_sha256 != nullptr) {
        check(is_lower_hex64(img->olpatch_sha256), "image olpatch_sha256 is 64 lowercase hex");
    }

    std::map<std::string, std::string>           inv_kind;
    std::map<std::string, std::set<std::string>> inv_groups;
    for (const auto &r : inv) {
        auto [it, fresh] = inv_kind.emplace(r.name, r.kind);
        check(fresh || it->second == r.kind, "inventory kind is consistent for " + r.name);
        inv_groups[r.name].insert(r.group);
    }

    std::error_code       ec;
    const bool            have_ev_dir = !evidence_dir.empty() && std::filesystem::is_directory(evidence_dir, ec);
    EvidenceCache         ev_cache;
    std::set<std::string> names;
    for (size_t i = 0; i < olp_bindings_count(b); ++i) {
        olp_binding_info_t e{};
        check(olp_bindings_at(b, i, &e), "entry readable");
        check(names.insert(e.name).second, std::string("no duplicate key ") + e.name);
        if (e.source == OLP_SOURCE_RVA)
            check(e.number != 0 && e.number < img->size_of_image, std::string("non-zero in-image rva ") + e.name);
        if (e.source == OLP_SOURCE_HOST) check(e.host != nullptr, std::string("host symbol for ") + e.name);
        bool        ev_ok = e.evidence && *e.evidence;
        std::string ev_group;
        if (ev_ok && have_ev_dir && parse_evidence_ref(e.evidence, e.name, ev_group)) {
            const auto &tbl = load_evidence_group(evidence_dir, ev_group, ev_cache);
            auto        ev_it = tbl.find(e.name);
            ev_ok = ev_it != tbl.end() && !ev_it->second.empty();
        }
        check(ev_ok, std::string("evidence for ") + e.name);
        bool host_only = std::strncmp(e.name, "host.", 5) == 0;
        bool replay_only = std::strncmp(e.name, "game.const.export_thunk.", 24) == 0;
        auto it = inv_kind.find(e.name);
        if (host_only || replay_only) {
            check(it == inv_kind.end(), std::string("host- or replay-only entry is not a compat name ") + e.name);
        } else {
            check(it != inv_kind.end(), std::string("bound name is queried by some group ") + e.name);
            if (it != inv_kind.end()) {
                check(it->second == kind_name(e.kind), std::string("kind matches inventory for ") + e.name);
                check(split_groups(e.groups) == inv_groups[e.name], std::string("groups match inventory for ") + e.name);
            }
        }
    }
    for (size_t i = 0; i < olp_bindings_stub_count(b); ++i) {
        olp_stub_info_t s{};
        check(olp_bindings_stub_at(b, i, &s), "stub readable");
        check(names.insert(s.name).second, std::string("no duplicate key ") + s.name);
        check(inv_kind.count(s.name) == 1, std::string("stub name is queried by some group ") + s.name);
        check(split_groups(s.groups) == inv_groups[s.name], std::string("stub groups match inventory for ") + s.name);
    }
}

void test_apply_and_register(const olp_bindings_t *b) {
    const uintptr_t base = static_cast<uintptr_t>(olp_bindings_image(b)->image_base);
    check(olp_bindings_state() == OLP_STATE_UNAPPLIED, "state starts unapplied");
    olp_run_binders(reinterpret_cast<void *>(base));
    check(olp_bindings_state() == OLP_STATE_UNAPPLIED, "run_binders before apply is a no-op");

    ol_cr_bindings_t *reg = ol_cr_bindings_create();
    char              err[256] = {};
    size_t            set = olp_bindings_apply(b, base, reg, err, sizeof err);
    check(set == olp_bindings_count(b), std::string("apply sets every entry: ") + err);
    check(ol_cr_bindings_count(reg) == olp_bindings_count(b), "registry holds exactly the bound entries");
    check(olp_bindings_state() == OLP_STATE_APPLIED, "state applied");

    for (size_t i = 0; i < olp_bindings_count(b); ++i) {
        olp_binding_info_t e{};
        olp_bindings_at(b, i, &e);
        switch (e.kind) {
        case OL_CR_BIND_FN: {
            void *p = ol_cr_bindings_get_fn(reg, e.name);
            if (e.source == OLP_SOURCE_RVA)
                check(reinterpret_cast<uintptr_t>(p) == base + e.number, std::string("fn resolves ") + e.name);
            else
                check(p == reinterpret_cast<void *>(&olp_run_binders), std::string("host fn resolves ") + e.name);
            break;
        }
        case OL_CR_BIND_VAR:
            check(reinterpret_cast<uintptr_t>(ol_cr_bindings_get_var(reg, e.name)) == base + e.number,
                  std::string("var resolves ") + e.name);
            break;
        case OL_CR_BIND_FIELD:
            check(ol_cr_bindings_get_field(reg, e.name) == static_cast<intptr_t>(static_cast<int64_t>(e.number)),
                  std::string("field ") + e.name);
            break;
        case OL_CR_BIND_CONST:
            check(ol_cr_bindings_get_const(reg, e.name) == static_cast<intptr_t>(e.number), std::string("const ") + e.name);
            break;
        }
    }
    for (size_t i = 0; i < olp_bindings_stub_count(b); ++i) {
        olp_stub_info_t       s{};
        ol_cr_binding_kind_t  k{};
        ol_cr_binding_value_t v{};
        olp_bindings_stub_at(b, i, &s);
        check(!ol_cr_bindings_get(reg, s.name, &k, &v), std::string("stub stays unbound ") + s.name);
    }

    ol_cr_export_table_t *exports = ol_cr_export_table_create();
    size_t                total = ol_cr_register_all(exports, reg);
    check(total == OL_CR_EXPORT_TOTAL, "ol_cr_register_all registers all " + std::to_string(OL_CR_EXPORT_TOTAL) +
                                           " exports with the real table (got " + std::to_string(total) + ")");
    check(ol_cr_export_table_name_count(exports) == total, "no export name repeats");
    ol_cr_export_table_destroy(exports);

    olp_run_binders(reinterpret_cast<void *>(base));
    check(olp_bindings_state() == OLP_STATE_CONFIRMED, "run_binders confirms the applied base");

    olp_bindings_apply(b, base, reg, err, sizeof err);
    olp_run_binders(reinterpret_cast<void *>(base + 0x10000));
    check(olp_bindings_state() == OLP_STATE_BASE_MISMATCH, "run_binders flags another base");
    for (size_t i = 0; i < olp_bindings_count(b); ++i) {
        olp_binding_info_t e{};
        olp_bindings_at(b, i, &e);
        if (e.source == OLP_SOURCE_RVA) {
            void *p = e.kind == OL_CR_BIND_FN ? ol_cr_bindings_get_fn(reg, e.name) : ol_cr_bindings_get_var(reg, e.name);
            check(p == nullptr, std::string("mismatch nulls ") + e.name);
        }
    }
    check(ol_cr_bindings_get_const(reg, "game.const.expected_build_stamp") == 0x69a774a9,
          "mismatch keeps value bindings");
    ol_cr_bindings_destroy(reg);
}

std::string pct(size_t a, size_t b) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%.1f%%", b ? 100.0 * static_cast<double>(a) / static_cast<double>(b) : 100.0);
    return buf;
}

// The host fails a launch on a null required core.fn, so the spec must name exactly what the compat core queries.
void test_core_fns(const std::vector<InvRow> &inv) {
    std::set<std::string> queried, spec;
    for (const auto &r : inv)
        if (r.name.rfind("core.fn.", 0) == 0) queried.insert(r.group + "\t" + r.name);
    for (const auto &c : olp::kCoreFns) spec.insert(std::string(c.group) + "\t" + c.name);
    for (const auto &q : queried) check(spec.count(q) == 1, "core_fns.h lists inventory core.fn " + q);
    for (const auto &c : spec) check(queried.count(c) == 1, "inventory queries core_fns.h entry " + c);
}

bool write_coverage(const olp_bindings_t *b, const std::vector<InvRow> &inv, const std::string &path) {
    std::set<std::string> bound, stubbed;
    size_t                host_only = 0;
    for (size_t i = 0; i < olp_bindings_count(b); ++i) {
        olp_binding_info_t e{};
        olp_bindings_at(b, i, &e);
        if (std::strncmp(e.name, "host.", 5) == 0) ++host_only;
        else bound.insert(e.name);
    }
    for (size_t i = 0; i < olp_bindings_stub_count(b); ++i) {
        olp_stub_info_t s{};
        olp_bindings_stub_at(b, i, &s);
        stubbed.insert(s.name);
    }

    enum Status { Bound, Stubbed, HostImpl, Unknown };
    auto status_of = [&](const InvRow &r) {
        if (bound.count(r.name)) return Bound;
        if (stubbed.count(r.name)) return Stubbed;
        if (r.name.rfind("core.", 0) == 0) return HostImpl;
        return Unknown;
    };

    struct Count {
        size_t total = 0, s[4] = {0, 0, 0, 0};
    };
    std::map<std::string, Count>                    per_group;
    std::map<std::string, std::vector<std::string>> unknown_by_group, host_by_group;
    std::map<std::string, std::map<std::string, Status>> distinct;
    for (const auto &r : inv) {
        Status st = status_of(r);
        auto  &c = per_group[r.group];
        ++c.total;
        ++c.s[st];
        if (st == Unknown) unknown_by_group[r.group].push_back(r.kind + "\t" + r.name);
        if (st == HostImpl) host_by_group[r.group].push_back(r.kind + "\t" + r.name);
        distinct[r.name][r.kind] = st;
    }
    std::map<std::string, Count> per_kind;
    for (const auto &[name, kinds] : distinct)
        for (const auto &[kind, st] : kinds) {
            std::string fam = name.rfind("core.", 0) == 0 ? "core.*" : name.substr(0, name.find('.', 5));
            ++per_kind[fam].total;
            ++per_kind[fam].s[st];
        }

    std::ofstream o(path, std::ios::binary);
    if (!o) return false;
    const std::string key = olp_bindings_image(b)->key;
    o << "# PV-BIND coverage: " << key << "\n\n"
      << "PRIVATE. Generated by `ol_private_bindings_selftest` from `" << key << ".toml` and `inventory.tsv`; do not edit.\n"
      << "No addresses or bytes appear here; values live only in `" << key << ".toml`.\n\n"
      << "Status per queried name: **bound** (evidenced value in the table), **stubbed** (deliberately unbound, "
      << "DC-4 policy `off`; every call site null-checks), **host-impl** (`core.*` interface PV-BACKEND must "
      << "implement), **unknown** (no evidence yet; needs a per-group binding lane). Unbound fields read as offset 0 "
      << "in the compat core, so unknown fields are not safe defaults.\n\n";

    Count all;
    for (const auto &[g, c] : per_group) {
        all.total += c.total;
        for (int i = 0; i < 4; ++i) all.s[i] += c.s[i];
    }
    o << "## Totals\n\n"
      << "| Measure | Count |\n|---|---:|\n"
      << "| group/name queries | " << all.total << " |\n"
      << "| distinct names | " << distinct.size() << " |\n"
      << "| distinct names bound | " << bound.size() << " |\n"
      << "| distinct names stubbed (off) | " << stubbed.size() << " |\n"
      << "| host-only entries (`host.*`, for ol_private_host) | " << host_only << " |\n"
      << "| table entries (bindings + stubs) | " << (olp_bindings_count(b) + olp_bindings_stub_count(b)) << " |\n\n";

    o << "## Per export group (group/name queries)\n\n"
      << "| # | Group | Queried | Bound | Stubbed | Host-impl | Unknown | Resolved |\n|---|---|---:|---:|---:|---:|---:|---:|\n";
    int idx = 1;
    for (const char *g : kGroups) {
        const Count &c = per_group[g];
        char         num[16];
        std::snprintf(num, sizeof num, "G%02d", idx++);
        o << "| " << num << " | " << g << " | " << c.total << " | " << c.s[Bound] << " | " << c.s[Stubbed] << " | "
          << c.s[HostImpl] << " | " << c.s[Unknown] << " | " << pct(c.s[Bound] + c.s[Stubbed], c.total) << " |\n";
    }
    o << "| | **all** | " << all.total << " | " << all.s[Bound] << " | " << all.s[Stubbed] << " | " << all.s[HostImpl]
      << " | " << all.s[Unknown] << " | " << pct(all.s[Bound] + all.s[Stubbed], all.total) << " |\n\n";

    o << "## Per name family (distinct names)\n\n"
      << "| Family | Names | Bound | Stubbed | Host-impl | Unknown |\n|---|---:|---:|---:|---:|---:|\n";
    for (const auto &[fam, c] : per_kind)
        o << "| `" << fam << "` | " << c.total << " | " << c.s[Bound] << " | " << c.s[Stubbed] << " | " << c.s[HostImpl]
          << " | " << c.s[Unknown] << " |\n";

    o << "\n## core.fn host callbacks\n\n"
      << "From `include/olp/core_fns.h`. **required**: a compat call site calls the pointer without a null check, so "
      << "ol_private_host fails the launch at bind when one is null. **optional**: every call site null-checks; the "
      << "host logs a null one by name and goes on.\n\n"
      << "| Name | Group | Required |\n|---|---|---|\n";
    for (const auto &c : olp::kCoreFns)
        o << "| `" << c.name << "` | " << c.group << " | " << (c.required ? "required" : "optional") << " |\n";

    o << "\n## Unresolved names per group (fan-out work list)\n\n"
      << "A name queried by several groups is listed under each; bind it once.\n";
    idx = 1;
    for (const char *g : kGroups) {
        char num[16];
        std::snprintf(num, sizeof num, "G%02d", idx++);
        const auto &u = unknown_by_group[g];
        const auto &h = host_by_group[g];
        o << "\n### " << num << " " << g << ": " << u.size() << " unknown, " << h.size() << " host-impl\n";
        if (u.empty() && h.empty()) {
            o << "\nNothing unresolved.\n";
            continue;
        }
        o << "\n```text\n";
        for (const auto &line : u) o << "unknown\t" << line << "\n";
        for (const auto &line : h) o << "host-impl\t" << line << "\n";
        o << "```\n";
    }
    return static_cast<bool>(o);
}

} // namespace

int main(int argc, char **argv) {
    std::string toml_path, inv_path, coverage_path, evidence_dir_arg;
    for (int i = 1; i + 1 < argc; i += 2) {
        std::string a = argv[i];
        if (a == "--toml") toml_path = argv[i + 1];
        else if (a == "--inventory") inv_path = argv[i + 1];
        else if (a == "--coverage-out") coverage_path = argv[i + 1];
        else if (a == "--evidence-dir") evidence_dir_arg = argv[i + 1];
    }
    if (toml_path.empty() || inv_path.empty()) {
        std::fprintf(stderr, "usage: %s --toml <file> --inventory <tsv> [--coverage-out <md>] [--evidence-dir <dir>]\n",
                     argv[0]);
        return 2;
    }

    std::filesystem::path evidence_dir =
        evidence_dir_arg.empty() ? std::filesystem::path(toml_path).parent_path() / "evidence"
                                 : std::filesystem::path(evidence_dir_arg);

    test_negative_parses();
    test_olpatch_sha256();

    Fixture f;
    char    err[512] = {};
    f.table = olp_bindings_load(toml_path.c_str(), err, sizeof err);
    check(f.table != nullptr, std::string("load ") + toml_path + ": " + err);
    if (!f.table) return 1;

    std::vector<InvRow> inv = load_inventory(inv_path);
    check(!inv.empty(), "inventory has rows");

    test_table(f.table, inv, evidence_dir);
    test_core_fns(inv);
    test_apply_and_register(f.table);
    test_signed_fields();
    if (!coverage_path.empty()) check(write_coverage(f.table, inv, coverage_path), "write " + coverage_path);

    std::printf("%d checks, %d failures; %zu bindings, %zu stubs\n", g_checks, g_failures,
                olp_bindings_count(f.table), olp_bindings_stub_count(f.table));
    return g_failures == 0 ? 0 : 1;
}
