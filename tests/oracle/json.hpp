// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace oracle::json {

struct Value {
    enum class Kind { Null, Bool, Number, String, Array, Object };
    Kind kind = Kind::Null;
    bool b = false;
    double num = 0.0;
    bool num_is_int = false;
    int64_t i = 0;
    std::string str;
    std::vector<Value> arr;
    std::map<std::string, Value, std::less<>> obj;

    const Value *get(std::string_view key) const;
    bool is_object() const { return kind == Kind::Object; }
    bool is_array() const { return kind == Kind::Array; }
    bool is_string() const { return kind == Kind::String; }
    bool is_int() const { return kind == Kind::Number && num_is_int; }
};

// Parses one JSON document; on failure returns nullopt and sets *error.
std::optional<Value> parse(std::string_view text, std::string *error);

// Appends text as a JSON string literal (with quotes) to out.
void append_string(std::string &out, std::string_view text);

} // namespace oracle::json
