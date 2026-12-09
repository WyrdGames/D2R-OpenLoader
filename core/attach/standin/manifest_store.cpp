#define TOML_EXCEPTIONS 0
#define TOML_HEADER_ONLY 1
#include <toml++/toml.hpp>

#include "runtime_standin.hpp"

#include <openloader_boot/fs_utf8.hpp>
#include <openloader_boot/log_lines.hpp>
#include <openloader_internal/attach_contract.h>
#include <sha256.hpp>

#include <algorithm>
#include <array>
#include <set>
#include <utility>

namespace openloader::attach::standin {

using namespace internal;

namespace {

constexpr uint64_t kMaxSectionBytes = 4u << 20;
constexpr std::string_view kTopKeys[] = {"schema_version", "image", "build", "entry"};
constexpr std::string_view kEntryKeys[] = {"name", "side", "kind", "rva", "length", "mask", "sha256", "notes"};

template <size_t N>
bool allowed(std::string_view key, const std::string_view (&keys)[N]) {
    return std::find(std::begin(keys), std::end(keys), key) != std::end(keys);
}

bool isU32(const toml::node* node, uint32_t& out) {
    const auto value = node != nullptr ? node->value<int64_t>() : std::nullopt;
    if (!value || *value < 0 || *value > 0xFFFFFFFFll) {
        return false;
    }
    out = static_cast<uint32_t>(*value);
    return true;
}

bool isSha(std::string_view text) {
    return isSha256Hex(text);
}

std::string stem(const std::string& fileName) {
    const size_t dot = fileName.rfind('.');
    return dot == std::string::npos ? fileName : fileName.substr(0, dot);
}

} // namespace

void ManifestStoreStandin::error(const Section* section, const Site* site, const char* reason, const std::string& detail) {
    boot::lines::Line line("OL-MANIFEST-ENTRY");
    if (site != nullptr) {
        line.kv("name", site->name);
    }
    if (section != nullptr) {
        line.kv("section", section->name);
    }
    line.kv("reason", reason);
    if (!detail.empty()) {
        line.kv("detail", detail);
    }
    services_.log(OL_LOG_ERROR, "manifest", line.c_str());
}

bool ManifestStoreStandin::parseSection(const std::string& text, Section& section) {
    toml::parse_result parsed = toml::parse(text);
    if (!parsed) {
        error(&section, nullptr, "toml-parse", std::string(parsed.error().description()));
        return false;
    }
    const toml::table& root = parsed.table();
    bool ok = true;
    for (const auto& [key, value] : root) {
        (void)value;
        if (!allowed(key.str(), kTopKeys)) {
            error(&section, nullptr, "unknown-top-level-key", std::string(key.str()));
            ok = false;
        }
    }
    if (root["schema_version"].value<int64_t>() != kManifestSchemaVersion) {
        error(&section, nullptr, "schema-version");
        ok = false;
    }
    const toml::table* image = root.get_as<toml::table>("image");
    const auto key = image != nullptr ? (*image)["key"].value<std::string>() : std::nullopt;
    if (!key || !isValidImageKey(*key)) {
        error(&section, nullptr, "image-key");
        return false;
    }
    section.imageKey = *key;
    for (const auto& [name, value] : *image) {
        (void)value;
        if (name.str() != "key" && name.str() != "sha256") {
            error(&section, nullptr, "unknown-image-key", std::string(name.str()));
            ok = false;
        }
    }
    if (const auto sha = (*image)["sha256"].value<std::string>()) {
        if (!isSha(*sha)) {
            error(&section, nullptr, "image-sha256");
            ok = false;
        }
        section.imageSha256 = *sha;
    }
    const toml::array* entries = root.get_as<toml::array>("entry");
    if (entries == nullptr) {
        return ok;
    }
    for (const toml::node& element : *entries) {
        const toml::table* table = element.as_table();
        Site site;
        site.section = section.name;
        if (table == nullptr) {
            error(&section, nullptr, "entry-not-a-table");
            ok = false;
            continue;
        }
        bool entryOk = true;
        for (const auto& [entryKey, value] : *table) {
            (void)value;
            if (!allowed(entryKey.str(), kEntryKeys)) {
                error(&section, nullptr, "unknown-entry-key", std::string(entryKey.str()));
                entryOk = false;
            }
        }
        const auto name = (*table)["name"].value<std::string>();
        const auto side = (*table)["side"].value<std::string>();
        const auto kind = (*table)["kind"].value<std::string>();
        const auto sha = (*table)["sha256"].value<std::string>();
        site.name = name.value_or("");
        if (!name || !isValidEntryName(*name) || !side || !parseSide(*side, site.side) ||
            (kind && !parseKind(*kind, site.kind)) || !isU32(table->get("rva"), site.rva) ||
            !isU32(table->get("length"), site.length) || !sha || !isSha(*sha)) {
            error(&section, &site, "entry-fields");
            ok = false;
            continue;
        }
        site.sha256 = *sha;
        site.mask = (*table)["mask"].value<std::string>().value_or("");
        ok = ok && entryOk;
        section.sites.push_back(std::move(site));
    }
    return ok;
}

bool ManifestStoreStandin::loadSections(const AttachSnapshot& attach, std::vector<Section>& sections) {
    std::vector<std::pair<std::string, std::string>> files; // section name, path
    const std::string base(attach.manifestPath);
    if (boot::isDirectoryUtf8(base)) {
        std::vector<std::string> names;
        if (!boot::listDirectoryUtf8(base, ".toml", names)) {
            error(nullptr, nullptr, "directory-unreadable", base);
            return false;
        }
        for (const std::string& name : names) {
            files.emplace_back(stem(name), base + "/" + name);
        }
    } else {
        const size_t slash = base.find_last_of("/\\");
        files.emplace_back(stem(slash == std::string::npos ? base : base.substr(slash + 1)), base);
    }
    if (files.empty()) {
        error(nullptr, nullptr, "no-section-files", base);
        return false;
    }
    bool ok = true;
    for (const auto& [name, path] : files) {
        Section section;
        section.name = name;
        std::string text;
        if (!isValidSectionName(name)) {
            error(&section, nullptr, "section-name");
            ok = false;
            continue;
        }
        if (boot::readFileUtf8(path, text, kMaxSectionBytes) != boot::FileStatus::Ok) {
            error(&section, nullptr, "section-unreadable", path);
            ok = false;
            continue;
        }
        ok = parseSection(text, section) && ok;
        sections.push_back(std::move(section));
    }
    return ok;
}

bool ManifestStoreStandin::verify(const AttachSnapshot& attach, const std::vector<Section>& sections) {
    bool ok = true;
    std::set<std::string> names;
    std::string pinned;
    for (const Section& section : sections) {
        switch (checkImageIdentity(attach.imageKey, attach.imageHash, section.imageKey, section.imageSha256)) {
            case IdentityVerdict::Match: break;
            case IdentityVerdict::KeyMismatch: error(&section, nullptr, "image-key-mismatch", section.imageKey); ok = false; break;
            case IdentityVerdict::HashMissing: error(&section, nullptr, "image-hash-missing"); ok = false; break;
            case IdentityVerdict::HashMismatch: error(&section, nullptr, "image-hash-mismatch"); ok = false; break;
        }
        if (!section.imageSha256.empty() && !pinned.empty() && pinned != section.imageSha256) {
            error(&section, nullptr, "image-sha256-differs-between-sections");
            ok = false;
        }
        if (!section.imageSha256.empty()) {
            pinned = section.imageSha256;
        }
        for (const Site& site : section.sites) {
            if (!names.insert(site.name).second) {
                error(&section, &site, "duplicate-name");
                ok = false;
                continue;
            }
            std::array<uint8_t, kEntryLengthMax> mask{};
            const int64_t kept = site.length >= 1 && site.length <= kEntryLengthMax ? parseMask(site.mask, site.length, mask) : -1;
            if (!entryShapeOk(site.kind, site.length, kept)) {
                error(&section, &site, "shape");
                ok = false;
                continue;
            }
            if (!entryInBounds(site.rva, site.length, attach.moduleSize)) {
                error(&section, &site, "out-of-bounds");
                ok = false;
                continue;
            }
            std::array<uint8_t, kEntryLengthMax> masked{};
            const auto* bytes = reinterpret_cast<const uint8_t*>(attach.moduleBase + site.rva);
            applyMask(std::span<const uint8_t>(bytes, site.length), std::span<const uint8_t>(mask.data(), site.length),
                      std::span<uint8_t>(masked.data(), site.length));
            const std::string actual = runtime::sha256Hex(masked.data(), site.length);
            if (actual != site.sha256) {
                error(&section, &site, "hash-mismatch", "expected " + site.sha256 + " actual " + actual);
                ok = false;
            }
        }
    }
    hashPinned_ = !pinned.empty() && ok;
    return ok;
}

ManifestState ManifestStoreStandin::finish(bool ok, const char* detail) {
    state_ = ok ? ManifestState::Verified : ManifestState::Refused;
    registry_.setCapability(Capability::Manifest, ok ? Availability::Available : Availability::Refused, detail);
    registry_.setCapability(Capability::Hooks, ok ? Availability::Available : Availability::Refused, detail);
    return state_;
}

ManifestState ManifestStoreStandin::load(const AttachSnapshot& attach) noexcept {
    phase_.open.store(true, std::memory_order_release);
    sites_.clear();
    imageKey_ = std::string(attach.imageKey);
    imageHash_ = std::string(attach.imageHash);
    moduleBase_ = attach.moduleBase;
    try {
        std::vector<Section> sections;
        bool ok = loadSections(attach, sections);
        ok = ok && verify(attach, sections);
        if (ok) {
            for (Section& section : sections) {
                for (Site& site : section.sites) {
                    sites_.push_back(std::move(site));
                }
            }
        }
        return finish(ok, ok ? "manifest verified" : "manifest refused");
    } catch (...) {
        sites_.clear();
        return finish(false, "manifest refused (internal error)");
    }
}

ImageIdentity ManifestStoreStandin::identity() const noexcept {
    ImageIdentity id;
    id.key = imageKey_;
    id.hash = imageHash_;
    id.hashPinned = hashPinned_;
    id.manifest = state_;
    return id;
}

bool ManifestStoreStandin::findSite(std::string_view name, SiteInfo& out) const noexcept {
    if (state_ != ManifestState::Verified) {
        return false;
    }
    const auto found = std::find_if(sites_.begin(), sites_.end(), [&](const Site& site) { return site.name == name; });
    if (found == sites_.end()) {
        return false;
    }
    out.name = found->name;
    out.section = found->section;
    out.side = found->side;
    out.kind = found->kind;
    out.rva = found->rva;
    out.length = found->length;
    out.address = moduleBase_ + found->rva;
    return true;
}

} // namespace openloader::attach::standin
