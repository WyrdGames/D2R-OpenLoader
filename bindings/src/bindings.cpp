// PRIVATE. PV-BIND binding table: validation, application to ol_cr_bindings_t, and game.fn.run_binders.
#include "olp/bindings.h"

#include "toml_subset.hpp"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

constexpr const char *kSchema = "olp-bindings/1";
constexpr const char *kHostRunBinders = "olp.run_binders";

const char *const kGroups[] = {
    "handoff", "pluginsdk", "kernel32", "widestats", "saves", "tables", "combat", "items",
    "frontend", "network", "ui", "console", "world", "other", "noname", "stash", "host",
};

struct Entry {
    std::string          name;
    ol_cr_binding_kind_t kind{};
    olp_source_t         source{};
    uint64_t             number = 0;
    std::string          host;
    std::string          groups;
    std::string          evidence;
};

struct Stub {
    std::string name, policy, groups, reason;
};

void set_err(char *err, size_t len, const std::string &msg) {
    if (!err || len == 0) return;
    std::snprintf(err, len, "%s", msg.c_str());
}

bool kind_from(const std::string &s, ol_cr_binding_kind_t &k) {
    if (s == "fn") k = OL_CR_BIND_FN;
    else if (s == "var") k = OL_CR_BIND_VAR;
    else if (s == "field") k = OL_CR_BIND_FIELD;
    else if (s == "const") k = OL_CR_BIND_CONST;
    else return false;
    return true;
}

// game.* names carry their kind in the prefix; game.slot.* is read with get_fn.
bool prefix_allows(const std::string &name, ol_cr_binding_kind_t k) {
    auto starts = [&](const char *p) { return name.rfind(p, 0) == 0; };
    if (starts("game.fn.") || starts("game.slot.")) return k == OL_CR_BIND_FN;
    if (starts("game.var.")) return k == OL_CR_BIND_VAR;
    if (starts("game.field.")) return k == OL_CR_BIND_FIELD;
    if (starts("game.const.")) return k == OL_CR_BIND_CONST;
    return starts("core.") || starts("host.");
}

bool is_group(const std::string &g) {
    for (const char *k : kGroups)
        if (g == k) return true;
    return false;
}

bool is_ascii_hex(char ch) {
    return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F');
}

void (*host_symbol(const std::string &name))(void) {
    if (name == kHostRunBinders) return reinterpret_cast<void (*)(void)>(&olp_run_binders);
    return nullptr;
}

} // namespace

struct olp_bindings {
    std::string        key;
    std::string        olpatch_sha256;
    olp_image_info_t   image{};
    std::vector<Entry> entries;
    std::vector<Stub>  stubs;
};

namespace {

using olp::toml::Table;
using olp::toml::Value;

class Checker {
public:
    explicit Checker(const Table &t, const char *what) : t_(t), what_(what) {}

    bool only(std::initializer_list<const char *> allowed, std::string &err) const {
        for (const auto &kv : t_.values) {
            bool ok = false;
            for (const char *a : allowed) ok = ok || kv.first == a;
            if (!ok) {
                err = where() + "unknown key '" + kv.first + "'";
                return false;
            }
        }
        return true;
    }
    bool has(const char *k) const { return t_.values.count(k) != 0; }
    bool str(const char *k, std::string &out, std::string &err, bool required = true) const {
        auto it = t_.values.find(k);
        if (it == t_.values.end()) {
            if (required) err = where() + "missing '" + k + "'";
            return !required;
        }
        if (it->second.type != Value::Type::String || it->second.str.empty()) {
            err = where() + "'" + k + "' must be a non-empty string";
            return false;
        }
        out = it->second.str;
        return true;
    }
    bool uinteger(const char *k, uint64_t &out, std::string &err) const {
        auto it = t_.values.find(k);
        if (it == t_.values.end() || it->second.type != Value::Type::Integer || it->second.is_negative) {
            err = where() + "'" + k + "' must be a non-negative integer";
            return false;
        }
        out = it->second.integer;
        return true;
    }
    bool sinteger(const char *k, int64_t &out, std::string &err) const {
        auto it = t_.values.find(k);
        if (it == t_.values.end() || it->second.type != Value::Type::Integer) {
            err = where() + "'" + k + "' must be an integer";
            return false;
        }
        if (it->second.is_negative) {
            out = it->second.signed_integer;
            return true;
        }
        if (it->second.integer > static_cast<uint64_t>(INT64_MAX)) {
            err = where() + "'" + k + "' does not fit int64_t";
            return false;
        }
        out = static_cast<int64_t>(it->second.integer);
        return true;
    }
    bool groups(std::string &out, std::string &err) const {
        auto it = t_.values.find("groups");
        if (it == t_.values.end() || it->second.type != Value::Type::StringArray) {
            err = where() + "'groups' must be a string array";
            return false;
        }
        std::set<std::string> seen;
        out.clear();
        for (const auto &g : it->second.array) {
            if (!is_group(g) || !seen.insert(g).second) {
                err = where() + "bad or repeated group '" + g + "'";
                return false;
            }
            if (!out.empty()) out += ",";
            out += g;
        }
        return true;
    }
    std::string where() const { return std::string(what_) + " at line " + std::to_string(t_.line) + ": "; }

private:
    const Table &t_;
    const char  *what_;
};

bool build(const olp::toml::Document &doc, olp_bindings &b, std::string &err) {
    Checker root(doc.root, "top level");
    if (!root.only({"schema"}, err)) return false;
    std::string schema;
    if (!root.str("schema", schema, err)) return false;
    if (schema != kSchema) {
        err = "schema must be '" + std::string(kSchema) + "'";
        return false;
    }
    for (const auto &kv : doc.tables)
        if (kv.first != "image") {
            err = "unknown table [" + kv.first + "]";
            return false;
        }
    for (const auto &kv : doc.arrays)
        if (kv.first != "binding" && kv.first != "stub") {
            err = "unknown array [[" + kv.first + "]]";
            return false;
        }

    auto img = doc.tables.find("image");
    if (img == doc.tables.end()) {
        err = "missing [image]";
        return false;
    }
    Checker ic(img->second, "[image]");
    uint64_t stamp = 0, size = 0, base = 0;
    if (!ic.only({"key", "time_date_stamp", "size_of_image", "image_base", "olpatch_sha256"}, err) ||
        !ic.str("key", b.key, err) || !ic.uinteger("time_date_stamp", stamp, err) ||
        !ic.uinteger("size_of_image", size, err) || !ic.uinteger("image_base", base, err) ||
        !ic.str("olpatch_sha256", b.olpatch_sha256, err, /*required=*/false))
        return false;
    if (!b.olpatch_sha256.empty()) {
        bool valid_hex = b.olpatch_sha256.size() == 64;
        for (char ch : b.olpatch_sha256) valid_hex = valid_hex && is_ascii_hex(ch);
        if (!valid_hex) {
            err = ic.where() + "'olpatch_sha256' must be 64 hex characters";
            return false;
        }
    }
    if (stamp == 0 || stamp > UINT32_MAX || size == 0 || size > UINT32_MAX || base == 0) {
        err = ic.where() + "stamp, size_of_image and image_base must be non-zero 32/32/64-bit values";
        return false;
    }
    b.image = {nullptr, static_cast<uint32_t>(stamp), static_cast<uint32_t>(size), base, nullptr};
    b.image.olpatch_sha256 = b.olpatch_sha256.empty() ? nullptr : b.olpatch_sha256.c_str();

    std::set<std::string> names;
    if (auto arr = doc.arrays.find("binding"); arr != doc.arrays.end()) {
        for (const auto &t : arr->second) {
            Checker c(t, "[[binding]]");
            Entry   e;
            std::string kind;
            if (!c.only({"name", "kind", "rva", "value", "host", "groups", "evidence", "evidence_ref"}, err) ||
                !c.str("name", e.name, err) || !c.str("kind", kind, err) ||
                !c.groups(e.groups, err))
                return false;
            int ev_sources = c.has("evidence") + c.has("evidence_ref");
            if (ev_sources != 1) {
                err = c.where() + "'" + e.name + "' needs exactly one of evidence or evidence_ref";
                return false;
            }
            if (c.has("evidence")) {
                if (!c.str("evidence", e.evidence, err)) return false;
            } else {
                if (!c.str("evidence_ref", e.evidence, err)) return false;
                auto colon = e.evidence.find(':');
                if (colon == std::string::npos || colon == 0 ||
                    e.evidence.compare(colon + 1, std::string::npos, e.name) != 0) {
                    err = c.where() + "'" + e.name + "': evidence_ref must be '<group>:" + e.name + "'";
                    return false;
                }
                for (size_t i = 0; i < colon; ++i) {
                    unsigned char ch = static_cast<unsigned char>(e.evidence[i]);
                    if (!(std::isalnum(ch) || ch == '_' || ch == '-')) {
                        err = c.where() + "'" + e.name + "': invalid group in evidence_ref";
                        return false;
                    }
                }
            }
            if (!kind_from(kind, e.kind)) {
                err = c.where() + "kind must be fn, var, field or const";
                return false;
            }
            if (!prefix_allows(e.name, e.kind)) {
                err = c.where() + "'" + e.name + "' does not match kind '" + kind + "'";
                return false;
            }
            int sources = c.has("rva") + c.has("value") + c.has("host");
            if (sources != 1) {
                err = c.where() + "'" + e.name + "' needs exactly one of rva, value, host";
                return false;
            }
            if (c.has("rva")) {
                e.source = OLP_SOURCE_RVA;
                if (!c.uinteger("rva", e.number, err)) return false;
                if (e.kind != OL_CR_BIND_FN && e.kind != OL_CR_BIND_VAR) {
                    err = c.where() + "'" + e.name + "': rva is only for fn and var";
                    return false;
                }
                if (e.number == 0 || e.number >= size) {
                    err = c.where() + "'" + e.name + "': rva must be non-zero and inside the image";
                    return false;
                }
            } else if (c.has("value")) {
                e.source = OLP_SOURCE_VALUE;
                if (e.kind == OL_CR_BIND_FIELD) {
                    int64_t snum = 0;
                    if (!c.sinteger("value", snum, err)) return false;
                    if (snum < static_cast<int64_t>(INT32_MIN) + 1 || snum > static_cast<int64_t>(INT32_MAX)) {
                        err = c.where() + "'" + e.name + "': field offset must fit (INT32_MIN, INT32_MAX]";
                        return false;
                    }
                    e.number = static_cast<uint64_t>(snum);
                } else if (e.kind == OL_CR_BIND_CONST) {
                    if (!c.uinteger("value", e.number, err)) return false;
                    if (e.number > static_cast<uint64_t>(INTPTR_MAX)) {
                        err = c.where() + "'" + e.name + "': value does not fit intptr_t";
                        return false;
                    }
                } else {
                    err = c.where() + "'" + e.name + "': value is only for field and const";
                    return false;
                }
            } else {
                e.source = OLP_SOURCE_HOST;
                if (!c.str("host", e.host, err)) return false;
                if (e.kind != OL_CR_BIND_FN || !host_symbol(e.host)) {
                    err = c.where() + "'" + e.name + "': unknown host function '" + e.host + "'";
                    return false;
                }
            }
            bool host_only = e.name.rfind("host.", 0) == 0;
            if (host_only != e.groups.empty()) {
                err = c.where() + "'" + e.name + "': host.* entries have no groups, all others need one";
                return false;
            }
            if (!names.insert(e.name).second) {
                err = c.where() + "duplicate binding '" + e.name + "'";
                return false;
            }
            b.entries.push_back(std::move(e));
        }
    }
    if (auto arr = doc.arrays.find("stub"); arr != doc.arrays.end()) {
        for (const auto &t : arr->second) {
            Checker c(t, "[[stub]]");
            Stub    s;
            if (!c.only({"name", "policy", "groups", "reason"}, err) || !c.str("name", s.name, err) ||
                !c.str("policy", s.policy, err) || !c.groups(s.groups, err) || !c.str("reason", s.reason, err))
                return false;
            if (s.policy != "off") {
                err = c.where() + "policy must be 'off'";
                return false;
            }
            if (s.groups.empty()) {
                err = c.where() + "'" + s.name + "' needs a group";
                return false;
            }
            if (!names.insert(s.name).second) {
                err = c.where() + "'" + s.name + "' is bound or stubbed twice";
                return false;
            }
            b.stubs.push_back(std::move(s));
        }
    }
    return true;
}

struct Active {
    std::mutex               mu;
    ol_cr_bindings_t        *reg = nullptr;
    uintptr_t                base = 0;
    std::vector<Entry>       image_relative;
    olp_bind_state_t         state = OLP_STATE_UNAPPLIED;
};

Active &active() {
    static Active a;
    return a;
}

} // namespace

extern "C" {

olp_bindings_t *olp_bindings_parse(const char *text, size_t len, char *err, size_t err_len) {
    if (!text) {
        set_err(err, err_len, "null text");
        return nullptr;
    }
    try {
        olp::toml::Document doc;
        std::string         msg;
        if (!olp::toml::parse(std::string_view(text, len), doc, msg)) {
            set_err(err, err_len, msg);
            return nullptr;
        }
        auto *b = new olp_bindings();
        if (!build(doc, *b, msg)) {
            delete b;
            set_err(err, err_len, msg);
            return nullptr;
        }
        b->image.key = b->key.c_str();
        return b;
    } catch (const std::exception &ex) {
        set_err(err, err_len, ex.what());
        return nullptr;
    }
}

olp_bindings_t *olp_bindings_load(const char *path, char *err, size_t err_len) {
    if (!path) {
        set_err(err, err_len, "null path");
        return nullptr;
    }
    std::ifstream f(std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t *>(path))), std::ios::binary);
    if (!f) {
        set_err(err, err_len, std::string("cannot open ") + path);
        return nullptr;
    }
    std::stringstream ss;
    ss << f.rdbuf();
    std::string text = ss.str();
    return olp_bindings_parse(text.data(), text.size(), err, err_len);
}

void olp_bindings_free(olp_bindings_t *b) { delete b; }

const olp_image_info_t *olp_bindings_image(const olp_bindings_t *b) { return b ? &b->image : nullptr; }

size_t olp_bindings_count(const olp_bindings_t *b) { return b ? b->entries.size() : 0; }

bool olp_bindings_at(const olp_bindings_t *b, size_t idx, olp_binding_info_t *out) {
    if (!b || !out || idx >= b->entries.size()) return false;
    const Entry &e = b->entries[idx];
    *out = {e.name.c_str(), e.kind, e.source, e.number,
            e.host.empty() ? nullptr : e.host.c_str(), e.groups.c_str(), e.evidence.c_str()};
    return true;
}

size_t olp_bindings_stub_count(const olp_bindings_t *b) { return b ? b->stubs.size() : 0; }

bool olp_bindings_stub_at(const olp_bindings_t *b, size_t idx, olp_stub_info_t *out) {
    if (!b || !out || idx >= b->stubs.size()) return false;
    const Stub &s = b->stubs[idx];
    *out = {s.name.c_str(), s.policy.c_str(), s.groups.c_str(), s.reason.c_str()};
    return true;
}

size_t olp_bindings_apply(const olp_bindings_t *b, uintptr_t image_base, ol_cr_bindings_t *out,
                          char *err, size_t err_len) {
    if (!b || !out || image_base == 0) {
        set_err(err, err_len, "null table, registry or image base");
        return 0;
    }
    try {
        std::vector<Entry> image_relative;
        size_t             set = 0;
        for (const Entry &e : b->entries) {
            ol_cr_binding_value_t v{};
            switch (e.source) {
            case OLP_SOURCE_RVA:
                if (e.kind == OL_CR_BIND_FN)
                    v.fn = reinterpret_cast<void (*)(void)>(image_base + static_cast<uintptr_t>(e.number));
                else
                    v.var = reinterpret_cast<void *>(image_base + static_cast<uintptr_t>(e.number));
                image_relative.push_back(e);
                break;
            case OLP_SOURCE_VALUE:
                if (e.kind == OL_CR_BIND_FIELD) v.field = static_cast<intptr_t>(static_cast<int64_t>(e.number));
                else v.constant = static_cast<intptr_t>(e.number);
                break;
            case OLP_SOURCE_HOST:
                v.fn = host_symbol(e.host);
                break;
            }
            if (!ol_cr_bindings_set(out, e.name.c_str(), e.kind, v)) {
                set_err(err, err_len, "ol_cr_bindings_set failed for " + e.name);
                return 0;
            }
            ++set;
        }
        Active &a = active();
        std::lock_guard<std::mutex> lock(a.mu);
        a.reg = out;
        a.base = image_base;
        a.image_relative = std::move(image_relative);
        a.state = OLP_STATE_APPLIED;
        return set;
    } catch (const std::exception &ex) {
        set_err(err, err_len, ex.what());
        return 0;
    }
}

void olp_run_binders(void *game_base) {
    Active &a = active();
    std::lock_guard<std::mutex> lock(a.mu);
    if (a.state == OLP_STATE_UNAPPLIED || a.state == OLP_STATE_BASE_MISMATCH) return;
    if (reinterpret_cast<uintptr_t>(game_base) == a.base) {
        a.state = OLP_STATE_CONFIRMED;
        return;
    }
    a.state = OLP_STATE_BASE_MISMATCH;
    // Groups cache bindings at registration, so a rebase cannot reach them: null every image address instead.
    try {
        for (const Entry &e : a.image_relative)
            ol_cr_bindings_set(a.reg, e.name.c_str(), e.kind, ol_cr_binding_value_t{});
    } catch (...) {
    }
}

olp_bind_state_t olp_bindings_state(void) {
    Active &a = active();
    std::lock_guard<std::mutex> lock(a.mu);
    return a.state;
}

} // extern "C"
