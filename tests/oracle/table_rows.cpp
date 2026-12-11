// SPDX-License-Identifier: LGPL-3.0-or-later
#include "table_rows.hpp"

#include "binding_hook.hpp"
#include "json.hpp"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <vector>

namespace oracle {

namespace {

struct Rows {
    int64_t row_size = 0;
    int64_t count = 0;
    std::vector<char> bytes;
};

using Table = std::map<int64_t, Rows>;

Table g_item_stat_cost;
Table g_char_stats;

// A context the dump lacks is a miss of the running call, never an empty table.
const Rows *rows_of(const Table &table, const char *what, uint8_t context) {
    auto it = table.find(context);
    if (it != table.end()) return &it->second;
    char name[64];
    std::snprintf(name, sizeof name, "%s rows of data context %u", what, unsigned{context});
    hook::note(name);
    return nullptr;
}

void *row_at(const Rows *rows, int64_t id) {
    if (!rows || id < 0 || id >= rows->count) return nullptr;
    return const_cast<char *>(rows->bytes.data()) + static_cast<size_t>(id) * static_cast<size_t>(rows->row_size);
}

void *item_stat_cost_row(uint8_t context, uint32_t id) {
    return row_at(rows_of(g_item_stat_cost, "ItemStatCost", context), id);
}

int32_t item_stat_cost_row_count(uint8_t context) {
    const Rows *rows = rows_of(g_item_stat_cost, "ItemStatCost", context);
    return rows ? static_cast<int32_t>(rows->count) : 0;
}

void *char_stats_row(uint8_t context, int32_t class_id) {
    return row_at(rows_of(g_char_stats, "CharStats", context), class_id);
}

} // namespace

bool bind_table_rows(const std::string &dir, ol_cr_bindings_t *bindings, TableContexts *contexts, std::string *error) {
    namespace fs = std::filesystem;
    const std::string manifest = (fs::path(dir) / "manifest.jsonl").string();
    std::ifstream in(manifest);
    if (!in) {
        *error = manifest + ": cannot open";
        return false;
    }
    g_item_stat_cost.clear();
    g_char_stats.clear();
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        auto rec = json::parse(line, error);
        if (!rec) {
            *error = manifest + ": " + *error;
            return false;
        }
        auto text = [&](const char *key) {
            const json::Value *v = rec->get(key);
            return v && v->is_string() ? v->str : std::string();
        };
        if (text("k") != "table" || text("phase") != "final") continue;
        const std::string name = text("name");
        Table *table = name == "ItemStatCost" ? &g_item_stat_cost : name == "CharStats" ? &g_char_stats : nullptr;
        if (!table) continue;
        auto number = [&](const char *key) -> int64_t {
            const json::Value *v = rec->get(key);
            return v && v->is_int() ? v->i : -1;
        };
        const int64_t context = number("ds");
        Rows rows{number("row_size"), number("count"), {}};
        const std::string file = (fs::path(dir) / text("file")).string();
        std::ifstream data(file, std::ios::binary);
        rows.bytes.assign(std::istreambuf_iterator<char>(data), std::istreambuf_iterator<char>());
        if (context < 0 || context > 0xff || rows.row_size <= 0 || rows.count <= 0 || !data ||
            rows.bytes.size() != static_cast<uint64_t>(rows.row_size) * static_cast<uint64_t>(rows.count)) {
            *error = file + ": not the " + std::to_string(rows.count) + " rows of " + std::to_string(rows.row_size) +
                     " bytes its manifest line declares";
            return false;
        }
        (*table)[context] = std::move(rows);
    }
    if (g_item_stat_cost.empty()) {
        *error = manifest + ": no final ItemStatCost table";
        return false;
    }
    ol_cr_bindings_set_fn(bindings, "game.fn.ItemStatCostRow", reinterpret_cast<void (*)()>(&item_stat_cost_row));
    ol_cr_bindings_set_fn(bindings, "game.fn.ItemStatCostRowCount",
                          reinterpret_cast<void (*)()>(&item_stat_cost_row_count));
    if (!g_char_stats.empty())
        ol_cr_bindings_set_fn(bindings, "game.fn.CharStatsRow", reinterpret_cast<void (*)()>(&char_stats_row));
    *contexts = {g_item_stat_cost.size(), g_char_stats.size()};
    return true;
}

} // namespace oracle
