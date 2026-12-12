#include <openloader/core/config.h>

#include <fstream>
#include <sstream>

#include <toml++/toml.hpp>

namespace openloader::core {

struct ConfigDocument::Tree {
	toml::table root;
};

namespace {

const toml::node* Walk(const toml::table& root, std::string_view path) {
	const toml::node* current = &root;
	size_t            start   = 0;
	while (start <= path.size()) {
		size_t end = path.find('.', start);
		if (end == std::string_view::npos) {
			end = path.size();
		}
		const std::string_view part = path.substr(start, end - start);
		const toml::table*     table = current->as_table();
		if (table == nullptr || part.empty()) {
			return nullptr;
		}
		current = table->get(part);
		if (current == nullptr) {
			return nullptr;
		}
		start = end + 1;
	}
	return current;
}

const toml::node* Find(const toml::table& root, std::string_view table, std::string_view key) {
	const toml::node* parent = table.empty() ? static_cast<const toml::node*>(&root) : Walk(root, table);
	const toml::table* t     = parent != nullptr ? parent->as_table() : nullptr;
	return t != nullptr ? t->get(key) : nullptr;
}

ConfigValue<std::string> ToString(const toml::node* node) {
	ConfigValue<std::string> result;
	if (node == nullptr) {
		return result;
	}
	if (const auto* text = node->as_string()) {
		result.status = ConfigStatus::Ok;
		result.value  = text->get();
	} else {
		result.status = ConfigStatus::WrongType;
	}
	return result;
}

ConfigValue<std::vector<std::string>> ToStringList(const toml::node* node) {
	ConfigValue<std::vector<std::string>> result;
	if (node == nullptr) {
		return result;
	}
	const toml::array* array = node->as_array();
	if (array == nullptr) {
		result.status = ConfigStatus::WrongType;
		return result;
	}
	for (const toml::node& element : *array) {
		const auto* text = element.as_string();
		if (text == nullptr) {
			result.status = ConfigStatus::WrongType;
			result.value.clear();
			return result;
		}
		result.value.push_back(text->get());
	}
	result.status = ConfigStatus::Ok;
	return result;
}

}

const char* DescribeConfigStatus(ConfigStatus status) noexcept {
	switch (status) {
	case ConfigStatus::Ok:
		return "ok";
	case ConfigStatus::Missing:
		return "missing";
	case ConfigStatus::WrongType:
		return "wrong type";
	case ConfigStatus::OutOfRange:
		return "out of range";
	}
	return "unknown";
}

ConfigDocument::ConfigDocument() : tree_(std::make_shared<const Tree>()) {}

ConfigDocument ConfigDocument::Parse(std::string_view text) {
	ConfigDocument document;
	try {
		auto tree  = std::make_shared<Tree>();
		tree->root = toml::parse(text, std::string_view {});
		document.tree_ = std::move(tree);
	} catch (const toml::parse_error& failure) {
		std::ostringstream message;
		message << failure;
		document.error_ = message.str();
	} catch (...) {
		document.error_ = "the configuration could not be parsed";
	}
	return document;
}

ConfigDocument ConfigDocument::ReadFile(const std::filesystem::path& path) {
	std::error_code error;
	const auto      size = std::filesystem::file_size(path, error);
	if (error) {
		ConfigDocument document;
		if (error == std::errc::no_such_file_or_directory || !std::filesystem::exists(path, error)) {
			document.fileMissing_ = true;
		} else {
			document.error_ = "the configuration file could not be read";
		}
		return document;
	}
	if (size > MaxFileBytes) {
		ConfigDocument document;
		document.error_ = "the configuration file is larger than 1 MiB";
		return document;
	}
	std::string   text(static_cast<size_t>(size), '\0');
	std::ifstream in(path, std::ios::binary);
	in.read(text.data(), static_cast<std::streamsize>(text.size()));
	if (!in || static_cast<uintmax_t>(in.gcount()) != size) {
		ConfigDocument document;
		document.error_ = "the configuration file could not be read";
		return document;
	}
	if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF && static_cast<unsigned char>(text[1]) == 0xBB
	    && static_cast<unsigned char>(text[2]) == 0xBF) {
		text.erase(0, 3);
	}
	return Parse(text);
}

bool ConfigDocument::Has(std::string_view path) const {
	return Walk(tree_->root, path) != nullptr;
}

ConfigValue<bool> ConfigDocument::GetBool(std::string_view path) const {
	ConfigValue<bool> result;
	const toml::node* node = Walk(tree_->root, path);
	if (node == nullptr) {
		return result;
	}
	if (const auto* value = node->as_boolean()) {
		result.status = ConfigStatus::Ok;
		result.value  = value->get();
	} else {
		result.status = ConfigStatus::WrongType;
	}
	return result;
}

ConfigValue<int64_t> ConfigDocument::GetInt(std::string_view path, int64_t min, int64_t max) const {
	ConfigValue<int64_t> result;
	const toml::node*    node = Walk(tree_->root, path);
	if (node == nullptr) {
		return result;
	}
	const auto* value = node->as_integer();
	if (value == nullptr) {
		result.status = ConfigStatus::WrongType;
		return result;
	}
	const int64_t number = value->get();
	if (number < min || number > max) {
		result.status = ConfigStatus::OutOfRange;
		return result;
	}
	result.status = ConfigStatus::Ok;
	result.value  = number;
	return result;
}

ConfigValue<double> ConfigDocument::GetDouble(std::string_view path) const {
	ConfigValue<double> result;
	const toml::node*   node = Walk(tree_->root, path);
	if (node == nullptr) {
		return result;
	}
	if (const auto* value = node->as_floating_point()) {
		result.status = ConfigStatus::Ok;
		result.value  = value->get();
	} else if (const auto* integer = node->as_integer()) {
		result.status = ConfigStatus::Ok;
		result.value  = static_cast<double>(integer->get());
	} else {
		result.status = ConfigStatus::WrongType;
	}
	return result;
}

ConfigValue<std::string> ConfigDocument::GetString(std::string_view path) const {
	return ToString(Walk(tree_->root, path));
}

ConfigValue<std::string> ConfigDocument::GetString(std::string_view table, std::string_view key) const {
	return ToString(Find(tree_->root, table, key));
}

ConfigValue<std::vector<std::string>> ConfigDocument::GetStringList(std::string_view path) const {
	return ToStringList(Walk(tree_->root, path));
}

ConfigValue<std::vector<std::string>> ConfigDocument::GetStringList(std::string_view table, std::string_view key) const {
	return ToStringList(Find(tree_->root, table, key));
}

ConfigValue<std::vector<std::string>> ConfigDocument::Keys(std::string_view path) const {
	ConfigValue<std::vector<std::string>> result;
	const toml::node* node = path.empty() ? static_cast<const toml::node*>(&tree_->root) : Walk(tree_->root, path);
	if (node == nullptr) {
		return result;
	}
	const toml::table* table = node->as_table();
	if (table == nullptr) {
		result.status = ConfigStatus::WrongType;
		return result;
	}
	for (const auto& [key, value] : *table) {
		(void)value;
		result.value.emplace_back(key.str());
	}
	result.status = ConfigStatus::Ok;
	return result;
}

ConfigDocument ConfigDocument::Subtable(std::string_view key) const {
	ConfigDocument result;
	result.fileMissing_      = true;
	const toml::node*  node  = tree_->root.get(key);
	const toml::table* table = node != nullptr ? node->as_table() : nullptr;
	if (table == nullptr) {
		return result;
	}
	auto tree           = std::make_shared<Tree>();
	tree->root          = *table;
	result.tree_        = std::move(tree);
	result.fileMissing_ = false;
	return result;
}

}
