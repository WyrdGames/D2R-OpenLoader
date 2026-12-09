#include <openloader/runtime/detail/common.h>

#include <cstring>

namespace openloader::runtime {

using namespace detail;
using D2RL::Localization::Result;

namespace localization {

namespace {

bool IsNamespaceChar(char c) noexcept {
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
}

bool IsHex(char c) noexcept {
	return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

char Lower(char c) noexcept {
	return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool StartsWithI(std::string_view text, std::string_view prefix) noexcept {
	if (text.size() < prefix.size()) {
		return false;
	}
	for (size_t i = 0; i < prefix.size(); ++i) {
		if (Lower(text[i]) != Lower(prefix[i])) {
			return false;
		}
	}
	return true;
}

bool EndsWithI(std::string_view text, std::string_view suffix) noexcept {
	return text.size() >= suffix.size() && StartsWithI(text.substr(text.size() - suffix.size()), suffix);
}

}

std::string PluginNamespace(std::string_view pluginId) {
	if (pluginId.empty() || pluginId.size() > 256) {
		return {};
	}
	for (const char c : pluginId) {
		if (!IsNamespaceChar(c)) {
			return {};
		}
	}
	if (pluginId == "d2r" || pluginId == "d2rloader") {
		return {};
	}
	return std::string(pluginId);
}

std::string QualifyKey(std::string_view key, std::string_view pluginNamespace) {
	if (key.find('\0') != std::string_view::npos) {
		return {};
	}
	const size_t colon = key.find(':');
	if (colon == std::string_view::npos) {
		if (pluginNamespace.empty()) {
			return {};
		}
		std::string qualified(pluginNamespace);
		qualified += ':';
		qualified += key;
		return qualified;
	}
	const std::string_view ns   = key.substr(0, colon);
	const std::string_view rest = key.substr(colon + 1);
	if (ns.empty() || rest.empty() || rest.find(':') != std::string_view::npos) {
		return {};
	}
	for (size_t i = 0; i < ns.size(); ++i) {
		if (ns[i] == '%') {
			if (i + 2 >= ns.size() || !IsHex(ns[i + 1]) || !IsHex(ns[i + 2])) {
				return {};
			}
			i += 2;
		} else if (!IsNamespaceChar(ns[i])) {
			return {};
		}
	}
	return std::string(key);
}

std::string_view ControllerSuffix(uint32_t platform) noexcept {
	switch (platform) {
	case 0:
	case 8: return "_xbox";
	case 2: return "_ps4";
	case 3: return "_ps5";
	case 4:
	case 5:
	case 6:
	case 7: return "_switch";
	default: return {};
	}
}

bool IsStringsResource(std::string_view path) noexcept {
	return StartsWithI(path, "data/local/lng/strings/") && EndsWithI(path, ".json")
	    && !StartsWithI(path, "data/local/lng/strings/metadata/");
}

}

namespace {

// Shared by both lookups.
Result CopyString(const char* text, char* output, uint32_t outputSize, uint32_t* requiredSize) noexcept {
	if (text == nullptr) {
		return Result::NotFound;
	}
	const size_t length = strnlen(text, LocalizationServiceProvider::MaxStringBytes);
	if (length == LocalizationServiceProvider::MaxStringBytes) {
		return Result::Unavailable;
	}
	if (requiredSize != nullptr) {
		*requiredSize = static_cast<uint32_t>(length + 1);
	}
	if (output != nullptr && length < outputSize) {
		std::memcpy(output, text, length + 1);
		return Result::Success;
	}
	return Result::BufferTooSmall;
}

Result __cdecl GetStringById(const D2RL::PluginContext* context, uint32_t stringId, char* output, uint32_t outputSize,
                             uint32_t* requiredSize) noexcept {
	if (stringId >= 0x10000 || context == nullptr) {
		return Result::InvalidArgument;
	}
	try {
		OwnerUse use = AcquireOwner(context, AcquirePolicy::Active);
		if (!use) {
			return Result::OwnerInactive;
		}
		return CopyString(Services()->Hooks().StringById(stringId), output, outputSize, requiredSize);
	} catch (...) {
		return Result::Unavailable;
	}
}

Result __cdecl GetStringByKey(const D2RL::PluginContext* context, const char* key, char* output, uint32_t outputSize,
                              uint32_t* requiredSize) noexcept {
	if (context == nullptr || key == nullptr) {
		return Result::InvalidArgument;
	}
	try {
		OwnerUse use = AcquireOwner(context, AcquirePolicy::Active);
		if (!use) {
			return Result::OwnerInactive;
		}
		const size_t length = strnlen(key, LocalizationServiceProvider::MaxKeyBytes);
		if (length == 0 || length == LocalizationServiceProvider::MaxKeyBytes) {
			return Result::InvalidArgument;
		}
		const std::string ns        = localization::PluginNamespace(context->pluginId != nullptr ? context->pluginId : "");
		const std::string qualified = localization::QualifyKey(std::string_view(key, length), ns);
		if (qualified.empty()) {
			return Result::NotFound;
		}
		GameHooks&  hooks = Services()->Hooks();
		const char* text  = nullptr;
		if (hooks.UseControllerStrings()) {
			const std::string_view suffix = localization::ControllerSuffix(hooks.ControllerPlatform());
			if (!suffix.empty()) {
				text = hooks.StringByKey(qualified + std::string(suffix));
			}
		}
		if (text == nullptr) {
			text = hooks.StringByKey(qualified);
		}
		return CopyString(text, output, outputSize, requiredSize);
	} catch (...) {
		return Result::Unavailable;
	}
}

const D2RL::LocalizationService g_table {
	.serviceSize    = D2RL::LocalizationServiceSize,
	.serviceVersion = D2RL::LocalizationService::AbiVersion,
	.getStringById  = GetStringById,
	.getStringByKey = GetStringByKey,
};

}

const void* LocalizationServiceProvider::Table() const noexcept {
	return &g_table;
}

}
