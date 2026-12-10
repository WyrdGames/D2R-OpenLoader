/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_PARITY_JSONL_H
#define OL_PARITY_JSONL_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ol::parity::json {

enum class Type { Null, Bool, Int, Double, String, Array, Object };

// Objects keep insertion order so emitted records are byte-stable.
class Value {
public:
    using Array = std::vector<Value>;
    using Object = std::vector<std::pair<std::string, Value>>;

    Value() = default;
    static Value boolean(bool b);
    static Value integer(int64_t i);
    static Value number(double d);
    static Value string(std::string s);
    static Value array();
    static Value object();

    Type type() const { return type_; }
    bool isNull() const { return type_ == Type::Null; }

    bool asBool() const { return b_; }
    int64_t asInt() const { return i_; }
    double asDouble() const { return d_; }
    const std::string& asString() const { return s_; }
    const Array& items() const { return a_; }
    const Object& members() const { return o_; }

    // Null when absent or when *this is not an object.
    const Value* find(std::string_view key) const;

    // Replaces an existing key in place, else appends; *this must be an object.
    Value& set(std::string key, Value v);
    // *this must be an array.
    Value& push(Value v);

private:
    Type type_{Type::Null};
    bool b_{false};
    int64_t i_{0};
    double d_{0};
    std::string s_;
    Array a_;
    Object o_;
};

// One JSON text; trailing whitespace allowed, anything else after the value is an error.
bool parse(std::string_view text, Value& out, std::string* err);

// Compact, no whitespace, no trailing newline; non-ASCII and control bytes escape as \uXXXX.
std::string emit(const Value& v);

// "0x" followed by lowercase hex without leading zeros ("0x0" for zero).
std::string hex(uint64_t v);
bool parseHex(std::string_view s, uint64_t& out);

// Lowercase hex pairs, no prefix.
std::string hexBytes(const uint8_t* data, size_t len);
bool parseHexBytes(std::string_view s, std::vector<uint8_t>& out);

} // namespace ol::parity::json

#endif
