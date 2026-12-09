#pragma once

#include <openloader/core/services.h>

#include <D2RLPlugin/localization.h>

#include <optional>
#include <string>
#include <string_view>

namespace openloader::runtime {

// LocalizationService v2. Lookups go to GameHooks, which
// holds the parsed string packages.
class LocalizationServiceProvider final : public core::ServiceProvider {
public:
	static constexpr uint32_t MaxKeyBytes    = 0x400;    // keys are 1..1023 bytes
	static constexpr uint32_t MaxStringBytes = 0x100000; // longer text is Unavailable

	[[nodiscard]] D2RL::ServiceId Id() const noexcept override { return D2RL::ServiceId::Localization; }
	[[nodiscard]] uint32_t Version() const noexcept override { return D2RL::LocalizationService::AbiVersion; }
	[[nodiscard]] const void* Table() const noexcept override;
};

namespace localization {

// The string namespace of a plugin id: 1..256 characters of
// [A-Za-z0-9-_.], and not "d2r" or "d2rloader". Empty when invalid.
[[nodiscard]] std::string PluginNamespace(std::string_view pluginId);

// Qualifies a key. "ns:key" is used as is when ns is a valid
// namespace token ([A-Za-z0-9-_.] or %XX) and key is non-empty with no second
// colon. A plain key is prefixed with the plugin namespace. Empty when the key
// cannot be qualified.
[[nodiscard]] std::string QualifyKey(std::string_view key, std::string_view pluginNamespace);

// The controller key suffix for a launch platform: _xbox (0, 8), _ps4 (2),
// _ps5 (3), _switch (4..7). Empty for others.
[[nodiscard]] std::string_view ControllerSuffix(uint32_t platform) noexcept;

// IsLocalizationStringsResource: data/local/lng/strings/*.json,
// not under metadata/, case-insensitive.
[[nodiscard]] bool IsStringsResource(std::string_view path) noexcept;

}

}
