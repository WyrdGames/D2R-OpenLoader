// PRIVATE. The TOML subset the binding table uses: tables, arrays of tables, strings, integers, string arrays.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace olp::toml {

struct Value {
    enum class Type { String, Integer, StringArray } type = Type::String;
    std::string              str;
    uint64_t                 integer = 0;
    int64_t                  signed_integer = 0;
    bool                     is_negative = false;
    std::vector<std::string> array;
    int                      line = 0;
};

struct Table {
    std::map<std::string, Value> values;
    int                          line = 0;
};

struct Document {
    Table                                     root;
    std::map<std::string, Table>              tables;
    std::map<std::string, std::vector<Table>> arrays;
};

// Returns false and sets error ("line N: ...") on anything outside the subset.
bool parse(std::string_view text, Document &out, std::string &error);

} // namespace olp::toml
