#pragma once

#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace openloader::core {

// [CF-02] Typed reads of a TOML document. A read never converts between types:
// an integer key read as a string is WrongType, not "42".
enum class ConfigStatus : uint8_t {
	Ok,
	Missing,   // no such key
	WrongType, // the key holds another type
	OutOfRange // an integer outside the caller's bounds
};

template <typename T>
struct ConfigValue {
	ConfigStatus status = ConfigStatus::Missing;
	T            value {};

	[[nodiscard]] bool ok() const noexcept { return status == ConfigStatus::Ok; }
	[[nodiscard]] T    valueOr(T fallback) const { return ok() ? value : std::move(fallback); }
};

[[nodiscard]] const char* DescribeConfigStatus(ConfigStatus status) noexcept;

// A parsed document. Cheap to copy (the parsed tree is shared and immutable).
// A path is dotted table names ending in a key. A key that itself contains dots
// (a plugin id) is read through the (table, key) overloads.
class ConfigDocument {
public:
	static constexpr uintmax_t MaxFileBytes = 1024 * 1024;

	// An empty, valid document.
	ConfigDocument();

	// On a syntax error the result is not ok() and error() holds the parser's text.
	[[nodiscard]] static ConfigDocument Parse(std::string_view text);
	// A missing file gives an empty valid document with fileMissing() set; an
	// unreadable, oversized or malformed one is not ok().
	[[nodiscard]] static ConfigDocument ReadFile(const std::filesystem::path& path);

	[[nodiscard]] bool               ok() const noexcept { return error_.empty(); }
	[[nodiscard]] bool               fileMissing() const noexcept { return fileMissing_; }
	[[nodiscard]] const std::string& error() const noexcept { return error_; }

	[[nodiscard]] bool Has(std::string_view path) const;
	[[nodiscard]] ConfigValue<bool>        GetBool(std::string_view path) const;
	[[nodiscard]] ConfigValue<int64_t>     GetInt(std::string_view path, int64_t min = (std::numeric_limits<int64_t>::min)(),
	                                              int64_t max = (std::numeric_limits<int64_t>::max)()) const;
	// An integer value is accepted and widened.
	[[nodiscard]] ConfigValue<double>      GetDouble(std::string_view path) const;
	[[nodiscard]] ConfigValue<std::string> GetString(std::string_view path) const;
	// WrongType when the key is not an array or any element is not a string.
	[[nodiscard]] ConfigValue<std::vector<std::string>> GetStringList(std::string_view path) const;
	[[nodiscard]] ConfigValue<std::string> GetString(std::string_view table, std::string_view key) const;
	[[nodiscard]] ConfigValue<std::vector<std::string>> GetStringList(std::string_view table, std::string_view key) const;
	// The keys of the table at `path` ("" = the root), in document order.
	// Missing when there is no such table, WrongType when it is not a table.
	[[nodiscard]] ConfigValue<std::vector<std::string>> Keys(std::string_view path) const;
	[[nodiscard]] ConfigDocument Subtable(std::string_view key) const;

private:
	struct Tree;
	std::shared_ptr<const Tree> tree_;
	std::string                 error_;
	bool                        fileMissing_ = false;
};

}
