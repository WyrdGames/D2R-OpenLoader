/*
 * tables_strings.cpp - RebuildStringStore: loader, plugin and mod string JSON merged over the game's strings.
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */
#include "tables_internal.h"
#include "openloader/compat/d2rcore_compose.h"

#include <openloader/gamedata/mpq_archive.h>
#include <openloader_internal/plugin_strings.h>

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string_view>

namespace ol::cr::tables {

namespace fs = std::filesystem;

namespace {

// Indexed by game.fn.get_language(): the game's own language order, not the JSON field order.
constexpr const char* kLanguageCodes[13] = {
    "enUS", "deDE", "esES", "frFR", "itIT", "koKR", "plPL",
    "ruRU", "zhCN", "zhTW", "esMX", "jaJP", "ptBR",
};

#define OL_BUILTIN_LOADER_STR(key, val) \
    "{\"Key\":\"" key "\"," \
    "\"enUS\":\"" val "\",\"zhTW\":\"" val "\",\"deDE\":\"" val "\"," \
    "\"esES\":\"" val "\",\"frFR\":\"" val "\",\"itIT\":\"" val "\"," \
    "\"koKR\":\"" val "\",\"plPL\":\"" val "\",\"esMX\":\"" val "\"," \
    "\"jaJP\":\"" val "\",\"ptBR\":\"" val "\",\"ruRU\":\"" val "\"," \
    "\"zhCN\":\"" val "\"}"

constexpr const char kBuiltinLoaderStringsJson[] =
    "["
    OL_BUILTIN_LOADER_STR("D2RLoaderGroundSocketCount", " \\uE07E0[\\uE07E4+%d\\uE07E0]") ","
    OL_BUILTIN_LOADER_STR("D2RLoaderAutomapGameId", "ID") ","
    OL_BUILTIN_LOADER_STR("D2RLoaderAutomapVanilla", "OpenLoader") ","
    OL_BUILTIN_LOADER_STR("D2RLoaderItemTooltipRangeHint", "Hold %s to Show Ranges") ","
    OL_BUILTIN_LOADER_STR("D2RLoaderItemTooltipStaffModPossibility", "Staffmod Possibility") ","
    OL_BUILTIN_LOADER_STR("D2RLoaderItemTooltipPossibleBaseRolls", "Possible Base Rolls") ","
    OL_BUILTIN_LOADER_STR("D2RLoaderControllerPromptItemRanges", "Show Ranges") ","
    OL_BUILTIN_LOADER_STR("D2RLoaderCharacterLoadFailed",
        "This character could not be loaded.\\nPlease check the loader log for details.") ","
    OL_BUILTIN_LOADER_STR("D2RLoaderEnvironmentMismatch",
        "Your loader environment does not match the host.") ","
    OL_BUILTIN_LOADER_STR("D2RLoaderLevelDifferenceMismatch",
        "Your character level is outside the game's allowed level difference.")
    "]";

#undef OL_BUILTIN_LOADER_STR

StringSource builtin_loader_source() {
    return StringSource{
        StringSourceKind::Loader,
        "d2rloader",
        "<builtin>/d2rloader.json",
        kBuiltinLoaderStringsJson,
    };
}
constexpr size_t kMaxResourceBytes = size_t{64} << 20;
constexpr size_t kMaxTotalBytes = size_t{512} << 20;
constexpr int kMaxSkipDepth = 64;

struct JsonRecord {
    std::string key;
    bool has_key = false;
    std::map<std::string, std::string> texts;
};

// Reads the string-file subset of JSON: an array of objects; only string values are kept.
class JsonReader {
public:
    explicit JsonReader(std::string_view s) : s_(s) {
        if (s_.substr(0, 3) == "\xEF\xBB\xBF") p_ = 3;
    }

    bool records(std::vector<JsonRecord>& out, std::string& err) {
        ws();
        if (!eat('[')) return fail(err, "expected a JSON array of string records");
        ws();
        if (eat(']')) return end(err);
        for (;;) {
            JsonRecord rec;
            if (!record(rec, err)) return false;
            out.push_back(std::move(rec));
            ws();
            if (eat(',')) { ws(); continue; }
            if (eat(']')) return end(err);
            return fail(err, "expected ',' or ']' after a record");
        }
    }

    bool object_string_field(std::string_view name, std::optional<std::string>& out, std::string& err) {
        ws();
        if (!eat('{')) return fail(err, "expected a JSON object");
        std::unordered_set<std::string> seen;
        ws();
        if (eat('}')) return end(err);
        for (;;) {
            std::string k;
            ws();
            if (!str(k, err)) return false;
            if (!seen.insert(k).second) return fail(err, "duplicate JSON field '" + k + "'");
            ws();
            if (!eat(':')) return fail(err, "expected ':'");
            ws();
            if (k == name) {
                if (peek() != '"') return fail(err, "'" + k + "' must be a string");
                std::string v;
                if (!str(v, err)) return false;
                out = std::move(v);
            } else if (!skip(err)) {
                return false;
            }
            ws();
            if (eat(',')) continue;
            if (eat('}')) return end(err);
            return fail(err, "expected ',' or '}'");
        }
    }

private:
    bool record(JsonRecord& rec, std::string& err) {
        if (!eat('{')) return fail(err, "expected an object for each string record");
        std::unordered_set<std::string> seen;
        ws();
        if (eat('}')) return true;
        for (;;) {
            std::string k;
            ws();
            if (!str(k, err)) return false;
            if (!seen.insert(k).second) return fail(err, "duplicate JSON field '" + k + "'");
            ws();
            if (!eat(':')) return fail(err, "expected ':'");
            ws();
            if (k == "id") {
                if (!skip(err)) return false;
            } else {
                if (peek() != '"') return fail(err, "field '" + k + "' must be text without null characters");
                std::string v;
                if (!str(v, err)) return false;
                if (v.find('\0') != std::string::npos)
                    return fail(err, "field '" + k + "' must be text without null characters");
                if (k == "Key") { rec.key = std::move(v); rec.has_key = true; }
                else rec.texts.emplace(std::move(k), std::move(v));
            }
            ws();
            if (eat(',')) continue;
            if (eat('}')) return true;
            return fail(err, "expected ',' or '}' in a record");
        }
    }

    bool skip(std::string& err) {
        const char c = peek();
        if (c == '"') { std::string t; return str(t, err); }
        if (c == '{' || c == '[') {
            if (depth_ >= kMaxSkipDepth) return fail(err, "JSON nesting is too deep");
            ++depth_;
            const bool ok = skip_container(c, err);
            --depth_;
            return ok;
        }
        if (literal("true") || literal("false") || literal("null") || number()) return true;
        return fail(err, "malformed JSON value");
    }

    bool skip_container(char open, std::string& err) {
        const char close = (open == '{') ? '}' : ']';
        ++p_;
        ws();
        if (eat(close)) return true;
        for (;;) {
            if (open == '{') {
                std::string t;
                if (!str(t, err)) return false;
                ws();
                if (!eat(':')) return fail(err, "expected ':'");
                ws();
            }
            if (!skip(err)) return false;
            ws();
            if (eat(',')) { ws(); continue; }
            if (eat(close)) return true;
            return fail(err, "malformed JSON value");
        }
    }

    bool literal(std::string_view word) {
        if (s_.substr(p_, word.size()) != word) return false;
        p_ += word.size();
        return true;
    }

    // -?(0|[1-9][0-9]*)(\.[0-9]+)?([eE][+-]?[0-9]+)?
    bool number() {
        const size_t start = p_;
        auto digits = [&] {
            const size_t d = p_;
            while (p_ < s_.size() && s_[p_] >= '0' && s_[p_] <= '9') ++p_;
            return p_ > d;
        };
        eat('-');
        if (eat('0')) {
        } else if (!digits()) {
            p_ = start;
            return false;
        }
        if (eat('.') && !digits()) { p_ = start; return false; }
        if (eat('e') || eat('E')) {
            if (!eat('+')) eat('-');
            if (!digits()) { p_ = start; return false; }
        }
        return true;
    }

    bool str(std::string& out, std::string& err) {
        if (!eat('"')) return fail(err, "expected a JSON string");
        while (p_ < s_.size()) {
            char c = s_[p_++];
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20) return fail(err, "control character in a JSON string");
            if (c != '\\') { out.push_back(c); continue; }
            if (p_ >= s_.size()) break;
            char e = s_[p_++];
            switch (e) {
            case '"': case '\\': case '/': out.push_back(e); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                uint32_t cp = 0;
                if (!hex4(cp)) return fail(err, "bad \\u escape");
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    uint32_t lo = 0;
                    if (s_.substr(p_, 2) != "\\u") return fail(err, "unpaired surrogate");
                    p_ += 2;
                    if (!hex4(lo) || lo < 0xDC00 || lo > 0xDFFF) return fail(err, "unpaired surrogate");
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    return fail(err, "unpaired surrogate");
                }
                utf8(cp, out);
                break;
            }
            default: return fail(err, "bad escape in a JSON string");
            }
        }
        return fail(err, "unterminated JSON string");
    }

    bool hex4(uint32_t& v) {
        if (p_ + 4 > s_.size()) return false;
        for (int i = 0; i < 4; ++i) {
            char c = s_[p_++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(c - 'A' + 10);
            else return false;
        }
        return true;
    }

    static void utf8(uint32_t cp, std::string& out) {
        if (cp < 0x80) { out.push_back(static_cast<char>(cp)); return; }
        if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        }
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }

    bool end(std::string& err) {
        ws();
        return p_ == s_.size() ? true : fail(err, "trailing data after the JSON value");
    }
    bool fail(std::string& err, std::string msg) {
        err = std::move(msg) + " (offset " + std::to_string(p_) + ")";
        return false;
    }
    void ws() {
        while (p_ < s_.size() && (s_[p_] == ' ' || s_[p_] == '\t' || s_[p_] == '\n' || s_[p_] == '\r')) ++p_;
    }
    bool eat(char c) {
        if (p_ < s_.size() && s_[p_] == c) { ++p_; return true; }
        return false;
    }
    char peek() const { return p_ < s_.size() ? s_[p_] : '\0'; }

    std::string_view s_;
    size_t p_ = 0;
    int depth_ = 0;
};

int rank(StringSourceKind k) { return static_cast<int>(k); }

struct OverrideClaim {
    std::string text;
    StringSourceKind kind;
    std::string path;
};

std::string lower(std::string_view s) {
    std::string r(s);
    for (char& c : r) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return r;
}

// A path, so Windows keeps the UTF-16 value instead of an ANSI code page copy.
fs::path env_path(const char* a, const char* b) {
    for (const char* n : {a, b}) {
#ifdef _WIN32
        const wchar_t* v = _wgetenv(std::wstring(n, n + std::strlen(n)).c_str());
#else
        const char* v = std::getenv(n);
#endif
        if (v && v[0]) return v;
    }
    return {};
}

std::string utf8(const fs::path& p) {
    const std::u8string text = p.generic_u8string();
    return std::string(text.begin(), text.end());
}

bool read_disk(const fs::path& p, std::string& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}

// Reads a mounted game file; the mod's own archive wins over the base game, as for every other game file.
bool read_game_file(const std::string& path, std::string& out, std::string& err) {
    auto f_open = bfn<void*(const char*)>("game.fn.file_open");
    auto f_size = bfn<uint64_t(void*)>("game.fn.file_size");
    auto f_read = bfn<bool(void*, void*, size_t, size_t*)>("game.fn.file_read");
    auto f_close = bfn<void(void*)>("game.fn.file_close");
    if (!f_open || !f_size || !f_read || !f_close) {
        err = "Mod string files cannot be read: the game file functions are not bound.";
        return false;
    }
    void* h = f_open(path.c_str());
    if (!h) { err = "Loader string file could not be read: " + path; return false; }
    const uint64_t n = f_size(h);
    if (n > kMaxResourceBytes) {
        f_close(h);
        err = "Resource exceeds 64 MiB: " + path;
        return false;
    }
    out.assign(static_cast<size_t>(n), '\0');
    size_t got = 0;
    const bool ok = n == 0 || (f_read(h, out.data(), out.size(), &got) && got == out.size());
    f_close(h);
    if (!ok) err = "Loader string file could not be read: " + path;
    return ok;
}

// Lists the mod archive's string files: a folder archive from disk, a packed one from its (listfile).
bool list_mod_strings(const fs::path& archive, std::vector<std::string>& out, std::string& err) {
    std::error_code ec;
    if (fs::is_directory(archive, ec)) {
        for (auto it = fs::recursive_directory_iterator(archive, ec);
             !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            std::string rel = utf8(fs::relative(it->path(), archive, ec));
            if (is_strings_resource(rel)) out.push_back(lower(rel));
        }
        if (ec) { err = "Unable to list resource MPQ: " + utf8(archive); return false; }
    } else if (fs::is_regular_file(archive, ec)) {
        std::string listfile;
        if (openloader::gamedata::ReadMpqFile(archive, "(listfile)", listfile) !=
            openloader::gamedata::MpqReadResult::Ok) {
            err = "Resource discovery requires an MPQ packed with a listfile: " + utf8(archive);
            return false;
        }
        size_t a = 0;
        while (a < listfile.size()) {
            size_t b = listfile.find_first_of("\r\n;", a);
            if (b == std::string::npos) b = listfile.size();
            std::string name = listfile.substr(a, b - a);
            for (char& c : name) if (c == '\\') c = '/';
            if (is_strings_resource(name)) out.push_back(lower(name));
            a = b + 1;
        }
    } else {
        return true;
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return true;
}

bool is_reserved_namespace(const std::string& ns) { return ns == "d2r" || ns == "d2rloader"; }

// Lock order: g_plugin_sources_mtx before StringStore::mtx.
std::mutex g_plugin_sources_mtx;
std::vector<StringSource> g_plugin_sources;

bool copy_plugin_sources(const ol_plugin_string_source* sources, size_t count,
                         std::vector<StringSource>& out, std::string& err) {
    if (count > 0 && !sources) {
        err = "Plugin string sources pointer is null with nonzero count.";
        return false;
    }
    out.clear();
    out.reserve(count);
    size_t total = 0;
    for (size_t i = 0; i < count; ++i) {
        const ol_plugin_string_source& s = sources[i];
        if (!s.path || s.path[0] == '\0') {
            err = "Plugin string source path is null or empty.";
            return false;
        }
        if (s.jsonSize > 0 && !s.json) {
            err = std::string(s.path) + ": plugin string source JSON pointer is null.";
            return false;
        }
        if (s.jsonSize > kMaxResourceBytes) {
            err = "Resource exceeds 64 MiB: " + std::string(s.path);
            return false;
        }
        if (s.jsonSize > kMaxTotalBytes - total) {
            err = "Matching resources exceed 512 MiB";
            return false;
        }
        total += s.jsonSize;
        std::string ns = s.nameSpace ? std::string(s.nameSpace) : std::string();
        if (!ns.empty() &&
            (ns.size() > 256 || !is_valid_namespace(ns.c_str(), ns.size()) ||
             ns.find('%') != std::string::npos || is_reserved_namespace(ns))) {
            err = std::string(s.path) + ": invalid plugin string namespace '" + ns + "'";
            return false;
        }
        out.push_back(StringSource{
            StringSourceKind::Plugin,
            std::move(ns),
            std::string(s.path),
            s.jsonSize ? std::string(s.json, s.jsonSize) : std::string(),
        });
    }
    return true;
}

bool merge_string_sources_impl(StringStore& st, const char* lang, const std::vector<StringSource>& sources,
                               bool defer_native_targets, std::string& err) {
    std::unordered_map<std::string, std::string> defined_in;
    std::unordered_map<std::string, OverrideClaim> overrides;
    std::vector<std::pair<std::string, std::string>> override_targets;
    std::unordered_map<std::string, std::string> package_overrides;
    std::vector<std::pair<std::string, std::optional<std::string>>> definitions;

    for (const StringSource& src : sources) {
        std::vector<JsonRecord> recs;
        JsonReader reader(src.json);
        std::string jerr;
        if (!reader.records(recs, jerr)) { err = src.path + ": " + jerr; return false; }
        for (const JsonRecord& rec : recs) {
            if (!rec.has_key || rec.key.empty()) {
                err = src.path + ": Key must be a nonempty local name or namespace:name";
                return false;
            }
            std::string qerr;
            std::string qk = qualify_key(src.ns.empty() ? "d2r" : src.ns.c_str(), rec.key.c_str(), &qerr);
            if (qk.empty()) { err = src.path + ": '" + rec.key + "': " + qerr; return false; }
            if (rec.texts.empty()) {
                err = src.path + ": string '" + qk + "' has no translations";
                return false;
            }
            const bool qualified = rec.key.find(':') != std::string::npos;
            if (!qualified && src.ns.empty()) continue;
            auto it = rec.texts.find(lang);
            std::optional<std::string> text;
            if (it != rec.texts.end()) text = it->second;
            const std::string target_ns = qk.substr(0, qk.find(':'));
            if (target_ns == src.ns) {
                auto [d, fresh] = defined_in.emplace(qk, src.path);
                if (!fresh) {
                    err = src.path + ": duplicate string '" + qk + "', also defined in " + d->second;
                    return false;
                }
                definitions.emplace_back(qk, std::move(text));
                continue;
            }
            auto [seen, first] = package_overrides.try_emplace(
                std::to_string(rank(src.kind)) + '/' + src.ns + '/' + qk, src.path);
            if (!first) {
                err = src.path + ": duplicate string '" + qk + "', also defined in " + seen->second;
                return false;
            }
            override_targets.emplace_back(qk, src.path);
            if (!text) continue;
            auto [o, fresh] = overrides.try_emplace(qk, OverrideClaim{*text, src.kind, src.path});
            if (fresh) continue;
            if (rank(src.kind) > rank(o->second.kind)) {
                o->second = OverrideClaim{*text, src.kind, src.path};
            } else if (rank(src.kind) == rank(o->second.kind)) {
                err = src.path + ": conflicting override for '" + qk + "', also defined in " + o->second.path;
                return false;
            }
        }
    }

    for (const auto& [qk, path] : override_targets) {
        const bool is_d2r = qk.compare(0, 4, "d2r:") == 0;
        if (defer_native_targets && is_d2r) continue;
        const bool native = is_d2r && st.by_key.count(qk);
        if (!native && !defined_in.count(qk)) {
            err = path + ": override targets unknown string '" + qk + "'";
            return false;
        }
    }
    for (auto& [qk, text] : definitions) {
        StringEntry& se = st.by_key[qk];
        se.has_text = text.has_value();
        se.text = text ? std::move(*text) : std::string();
        if (se.has_id && se.has_text) st.id_text_cache[se.id] = se.text;
        else if (se.has_id) st.id_text_cache.erase(se.id);
    }
    for (auto& [qk, claim] : overrides) {
        auto it = st.by_key.find(qk);
        if (it == st.by_key.end()) continue;
        it->second.text = std::move(claim.text);
        it->second.has_text = true;
        if (it->second.has_id) st.id_text_cache[it->second.id] = it->second.text;
    }
    return true;
}

bool rebuild_store_locked(StringStore& st, const char* lang, const std::vector<StringSource>& sources,
                          bool defer_native_targets, std::string& err) {
    StringStore staged;
    staged.by_key = st.native_by_key;
    staged.id_to_key = st.id_to_key;
    staged.pool_cursor = st.pool_cursor;
    staged.loaded = st.loaded;

    if (!merge_string_sources_impl(staged, lang, sources, defer_native_targets, err))
        return false;

    for (const auto& [id, key] : staged.id_to_key) {
        auto it = staged.by_key.find(key);
        if (it != staged.by_key.end() && !it->second.has_id) {
            it->second.has_id = true;
            it->second.id = id;
        }
    }

    std::unordered_map<uint32_t, std::string> next_cache;
    for (const auto& kv : staged.by_key) {
        const StringEntry& se = kv.second;
        if (se.has_id && se.has_text) next_cache[se.id] = se.text;
    }

    st.by_key = std::move(staged.by_key);
    for (auto it = st.id_text_cache.begin(); it != st.id_text_cache.end(); ) {
        if (!next_cache.count(it->first)) it = st.id_text_cache.erase(it);
        else ++it;
    }
    for (auto& [id, text] : next_cache) {
        auto it = st.id_text_cache.find(id);
        if (it == st.id_text_cache.end()) st.id_text_cache.emplace(id, std::move(text));
        else if (it->second != text) it->second = std::move(text);
    }
    return true;
}

} // namespace

bool is_strings_resource(std::string_view path) {
    std::string p = lower(path);
    for (char& c : p) if (c == '\\') c = '/';
    size_t a = 0;
    for (;;) {
        const size_t b = std::min(p.find('/', a), p.size());
        const std::string_view seg(p.data() + a, b - a);
        if (seg.empty() || seg == "." || seg == ".." || seg.find('\0') != std::string_view::npos) return false;
        if (b == p.size()) break;
        a = b + 1;
    }
    constexpr std::string_view kRoot = "data/local/lng/strings/";
    return p.size() > kRoot.size() + 5 && p.compare(0, kRoot.size(), kRoot) == 0 &&
           p.compare(p.size() - 5, 5, ".json") == 0 &&
           p.compare(0, kRoot.size() + 9, "data/local/lng/strings/metadata/") != 0;
}

const char* language_code(int lang) {
    return kLanguageCodes[(lang >= 0 && lang <= 12) ? lang : 0];
}

bool read_mod_namespace(std::string_view metadata_json, std::string& ns, std::string& err) {
    std::optional<std::string> v;
    JsonReader r(metadata_json);
    if (!r.object_string_field("namespace", v, err)) {
        err = "d2rloader/metadata.json: " + err;
        return false;
    }
    ns = v.value_or("");
    if (v && (ns.size() > 256 || !is_valid_namespace(ns.c_str(), ns.size()) ||
              ns.find('%') != std::string::npos || is_reserved_namespace(ns))) {
        err = "d2rloader/metadata.json: namespace must contain 1-256 ASCII letters, digits, periods, "
              "underscores, or hyphens; d2r and d2rloader are reserved";
        return false;
    }
    return true;
}

bool merge_string_sources(StringStore& st, const char* lang, const std::vector<StringSource>& sources,
                          std::string& err) {
    return merge_string_sources_impl(st, lang, sources, false, err);
}

bool collect_mod_string_sources(std::vector<StringSource>& out, std::string& err) {
    const fs::path mod = env_path("OPENLOADER_ACTIVE_MOD", "D2RCORE_ACTIVE_MOD");
    if (mod.empty()) return true;
    const fs::path game_dir = env_path("OPENLOADER_GAME_DIR", "D2RCORE_GAME_DIR");
    if (game_dir.empty()) {
        err = "Mod strings are not imported: the game directory is not set (OPENLOADER_GAME_DIR).";
        return false;
    }
    const fs::path mod_dir = game_dir / "mods" / mod;

    std::string ns;
    std::string meta;
    if (read_disk(mod_dir / "d2rloader" / "metadata.json", meta) && !read_mod_namespace(meta, ns, err))
        return false;

    std::vector<std::string> paths;
    if (!list_mod_strings(mod_dir / (fs::path(mod) += ".mpq"), paths, err)) return false;
    size_t total = 0;
    for (const std::string& p : paths) {
        StringSource src{StringSourceKind::Mod, ns, p, {}};
        if (!read_game_file(p, src.json, err)) return false;
        total += src.json.size();
        if (total > kMaxTotalBytes) { err = "Matching resources exceed 512 MiB"; return false; }
        out.push_back(std::move(src));
    }
    return true;
}

// TCS RebuildStringStore (tables-compiler 5.17) for the current language.
uint32_t RebuildStringStore() {
    std::vector<StringSource> mod_sources;
    std::string err;
    if (!collect_mod_string_sources(mod_sources, err)) {
        TablesLog("ERROR", err.c_str());
        return 0;
    }
    const int lang = current_language();
    auto& st = get_store(lang);
    std::lock_guard plk(g_plugin_sources_mtx);
    std::lock_guard lk(st.mtx);
    std::vector<StringSource> sources;
    sources.reserve(1 + g_plugin_sources.size() + mod_sources.size());
    sources.push_back(builtin_loader_source());
    sources.insert(sources.end(), g_plugin_sources.begin(), g_plugin_sources.end());
    sources.insert(sources.end(), mod_sources.begin(), mod_sources.end());
    if (!rebuild_store_locked(st, language_code(lang), sources, false, err)) {
        TablesLog("ERROR", err.c_str());
        return 0;
    }
    return 1;
}

int32_t set_plugin_string_sources(const ol_plugin_string_source* sources, size_t count) {
    std::vector<StringSource> candidate;
    std::string err;
    if (!copy_plugin_sources(sources, count, candidate, err)) {
        TablesLog("ERROR", err.c_str());
        return 0;
    }

    const int lang = current_language();
    auto& st = get_store(lang);

    bool loaded_hint = false;
    {
        std::lock_guard lk(st.mtx);
        loaded_hint = st.loaded;
    }

    std::vector<StringSource> mod_sources;
    if (loaded_hint && !collect_mod_string_sources(mod_sources, err)) {
        TablesLog("ERROR", err.c_str());
        return 0;
    }

    std::lock_guard plk(g_plugin_sources_mtx);
    std::lock_guard lk(st.mtx);
    if (st.loaded) {
        if (!loaded_hint && !collect_mod_string_sources(mod_sources, err)) {
            TablesLog("ERROR", err.c_str());
            return 0;
        }
        std::vector<StringSource> combined;
        combined.reserve(1 + candidate.size() + mod_sources.size());
        combined.push_back(builtin_loader_source());
        combined.insert(combined.end(), candidate.begin(), candidate.end());
        combined.insert(combined.end(), mod_sources.begin(), mod_sources.end());
        if (!rebuild_store_locked(st, language_code(lang), combined, false, err)) {
            TablesLog("ERROR", err.c_str());
            return 0;
        }
    } else {
        std::vector<StringSource> combined;
        combined.reserve(1 + candidate.size());
        combined.push_back(builtin_loader_source());
        combined.insert(combined.end(), candidate.begin(), candidate.end());
        if (!rebuild_store_locked(st, language_code(lang), combined, true, err)) {
            TablesLog("ERROR", err.c_str());
            return 0;
        }
    }
    g_plugin_sources = std::move(candidate);
    return 1;
}

} // namespace ol::cr::tables

extern "C" int32_t ol_cr_set_plugin_string_sources(const struct ol_plugin_string_source* sources,
                                                   size_t count) {
    try {
        return ol::cr::tables::set_plugin_string_sources(sources, count);
    } catch (...) {
        return 0;
    }
}
