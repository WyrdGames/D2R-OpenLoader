#include "guard_settings.hpp"

#include <openloader_internal/hook_service.h>

#include <utility>

namespace openloader::boot {

namespace {

// Reads one [[guards.sites]] entry. Returns false (with problems added) when the entry must be skipped.
bool readGuardEntry(const toml::table& entry, guards::GuardPolicy defaultPolicy, guards::GuardDesc& desc,
                    std::vector<std::string>& problems) {
    desc.policy = defaultPolicy;
    const toml::node* siteNode = entry.get("site");
    if (siteNode == nullptr) {
        problems.push_back("guards.sites[] requires a 'site' field");
        return false;
    }
    const auto name = siteNode->value<std::string>();
    if (!name || !internal::isValidEntryName(*name)) {
        problems.push_back("guards.sites[].site must be a valid entry name");
        return false;
    }
    desc.site = *name;
    const std::string where = "guards.sites[" + desc.site + "].";

    bool ok = true;
    if (const toml::node* node = entry.get("kind")) {
        const auto text = node->value<std::string>();
        if (!text || !guards::parseGuardKind(*text, desc.kind)) {
            problems.push_back(where + "kind must be one of null_arg, range_arg, null_return, fail_return");
            ok = false;
        }
    }
    if (const toml::node* node = entry.get("check_index")) {
        const auto val = node->value<int64_t>();
        if (val && *val >= 0 && *val <= 3) {
            desc.checkIndex = static_cast<uint32_t>(*val);
        } else {
            problems.push_back(where + "check_index must be an integer from 0 to 3");
            ok = false;
        }
    }
    if (const toml::node* node = entry.get("threshold")) {
        const auto val = node->value<int64_t>();
        if (val && *val >= 0) {
            desc.threshold = static_cast<uint64_t>(*val);
        } else {
            problems.push_back(where + "threshold must be a non-negative integer");
            ok = false;
        }
    }
    if (const toml::node* node = entry.get("safe_return")) {
        if (const auto val = node->value<int64_t>()) {
            desc.safeReturn = static_cast<uint64_t>(*val);
        } else {
            problems.push_back(where + "safe_return must be an integer");
            ok = false;
        }
    }
    if (const toml::node* node = entry.get("policy")) {
        const auto text = node->value<std::string>();
        guards::GuardPolicy policy = desc.policy;
        if (text && guards::parseGuardPolicy(*text, policy)) {
            desc.policy = policy;
        } else {
            problems.push_back(where + "policy must be one of log, abort, ignore");
            ok = false;
        }
    }
    if (const toml::node* node = entry.get("return_bits")) {
        const auto val = node->value<int64_t>();
        if (val && (*val == 32 || *val == 64)) {
            desc.returnBits = static_cast<uint32_t>(*val);
        } else {
            problems.push_back(where + "return_bits must be 32 or 64");
            ok = false;
        }
    }
    if (!ok) {
        problems.push_back("guards.sites[" + desc.site + "] skipped: entry has invalid fields");
    }
    return ok;
}

} // namespace

void parseGuardsTable(const toml::table& table, guards::GuardSettings& out, std::vector<std::string>& problems) {
    if (const toml::node* node = table.get("enable")) {
        if (const auto value = node->value<bool>()) {
            out.enable = *value;
        } else {
            problems.push_back("guards.enable must be true or false");
        }
    }
    if (const toml::node* node = table.get("default_policy")) {
        const auto text = node->value<std::string>();
        guards::GuardPolicy policy = out.defaultPolicy;
        if (text && guards::parseGuardPolicy(*text, policy)) {
            out.defaultPolicy = policy;
        } else {
            problems.push_back("guards.default_policy must be one of log, abort, ignore");
        }
    }
    const toml::node* sitesNode = table.get("sites");
    if (sitesNode == nullptr) {
        return;
    }
    const toml::array* sites = sitesNode->as_array();
    if (sites == nullptr) {
        problems.push_back("guards.sites must be an array of tables");
        return;
    }
    for (const toml::node& element : *sites) {
        const toml::table* entry = element.as_table();
        if (entry == nullptr) {
            problems.push_back("guards.sites entries must be tables");
            continue;
        }
        guards::GuardDesc desc;
        if (!readGuardEntry(*entry, out.defaultPolicy, desc, problems)) {
            continue;
        }
        if (out.guards.size() >= guards::kMaxGuardSlots) {
            problems.push_back("guards.sites is limited to " + std::to_string(guards::kMaxGuardSlots) + " entries");
            break;
        }
        out.guards.push_back(std::move(desc));
    }
}

} // namespace openloader::boot
