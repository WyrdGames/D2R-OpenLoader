#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Small strict JSON reader for patch recipes (RFC 8259 values, UTF-8 input).

namespace openloader::patching::json {

enum class Type { Null, Bool, Number, String, Array, Object };

struct Value {
	Type                                       type = Type::Null;
	bool                                       boolean = false;
	std::string                                text;     // string contents, or the number token as written
	std::vector<Value>                         items;    // array
	std::vector<std::pair<std::string, Value>> members;  // object, in document order

	// First member with this key, or null.
	const Value* Find(std::string_view key) const noexcept;
	bool         IsString() const noexcept { return type == Type::String; }
	bool         IsNumber() const noexcept { return type == Type::Number; }
	bool         IsObject() const noexcept { return type == Type::Object; }
	bool         IsArray() const noexcept { return type == Type::Array; }
};

// Returns false and sets `error` on malformed input.
bool Parse(std::string_view text, Value& out, std::string& error);

// A JSON number token that is a non-negative integer without fraction or
// exponent, fitting in 64 bits.
bool NumberToU64(std::string_view token, uint64_t& value) noexcept;

}
