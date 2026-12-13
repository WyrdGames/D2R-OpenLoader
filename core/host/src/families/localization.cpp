#include <openloader/core/game_symbols.h>
#include <openloader/core/host_session.h>
#include <openloader/core/log.h>
#include <openloader/core/service_family.h>
#include <openloader/gamedata/gamedata.h>
#include <openloader/runtime/runtime_services.h>

#include <openloader_internal/plugin_strings.h>

#include <array>
#include <cstddef>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace openloader::core {

namespace {

constexpr const char* ByIdSymbol          = "compat.fn.get_namespaced_string_by_id";
constexpr const char* ByKeySymbol         = "compat.fn.resolve_namespaced_string_key";
constexpr const char* KeyDataSymbol       = "game.field.str_view.data";
constexpr const char* KeyLengthSymbol     = "game.field.str_view.length";
constexpr const char* MissingTextSymbol   = "game.var.missing_text";
constexpr const char* PluginStringsSymbol = "compat.fn.set_plugin_string_sources";

constexpr size_t KeyViewBytes = 64;

using ByIdFn  = const char* (*)(uint32_t id);
using ByKeyFn = const char* (*)(const void* keyView);

struct CompatStrings {
	ByIdFn                          byId        = nullptr;
	ByKeyFn                         byKey       = nullptr;
	size_t                          keyData     = 0;
	size_t                          keyLength   = 0;
	const char* const*              missingText = nullptr;
	ol_set_plugin_string_sources_fn setPlugins  = nullptr; // null: compat cannot take plugin strings
};

// Compat applies the controller key suffix itself, so UseControllerStrings stays false.
class CompatStringHooks final : public runtime::GameHooks {
public:
	CompatStringHooks(Core& core, const CompatStrings& compat, runtime::ResourceServiceProvider& resources, LogSink& log) noexcept
		: core_(core), compat_(compat), resources_(resources), log_(log) {}

	const char* StringById(uint32_t id) noexcept override { return Found(compat_.byId(id)); }

	const char* StringByKey(std::string_view qualifiedKey) noexcept override {
		alignas(std::max_align_t) std::array<std::byte, KeyViewBytes> view {};
		const char*  data   = qualifiedKey.data();
		const size_t length = qualifiedKey.size();
		std::memcpy(view.data() + compat_.keyData, &data, sizeof(data));
		std::memcpy(view.data() + compat_.keyLength, &length, sizeof(length));
		return Found(compat_.byKey(view.data()));
	}

	bool RefreshStrings() noexcept override { return PushPluginStrings(); }

	void RefreshStringsAfterRemoval() noexcept override {
		if (!PushPluginStrings()) {
			log_.Write(LogLevel::Error, "The string store rejected the plugin strings left after a removal.");
		}
	}

	D2RL::ItemHandle ItemHandleFor(const OwnerKey& owner, const void* item) noexcept override {
		if (item == nullptr) {
			return D2RL::InvalidItemHandle;
		}
		try {
			gamedata::GameDataServices* gs = gamedata::GameDataServices::For(core_);
			if (gs == nullptr) {
				return D2RL::InvalidItemHandle;
			}
			const gamedata::GameData game = gs->Game();
			if (game.units == nullptr) {
				return D2RL::InvalidItemHandle;
			}
			gamedata::ItemIdentity id {};
			if (!game.units->ReadItemIdentity(const_cast<void*>(item), id)) {
				return D2RL::InvalidItemHandle;
			}
			if (id.ownerUnitId == 0) {
				if (void* lp = game.units->LocalPlayer(); lp != nullptr) {
					id.ownerUnitId = game.units->PlayerUnitId(lp);
				}
			}
			return gs->Handles().AcquireItem(owner, id.unitId, id.seed0, id.seed1, id.ownerUnitId);
		} catch (...) {
			return D2RL::InvalidItemHandle;
		}
	}

private:
	// Compat answers a miss with the game's missing-text pointer, or "" while the game has none.
	[[nodiscard]] const char* Found(const char* text) const noexcept {
		const char* missing = *compat_.missingText;
		if (text == nullptr || (missing != nullptr ? text == missing : *text == '\0')) {
			return nullptr;
		}
		return text;
	}

	[[nodiscard]] bool PushPluginStrings() noexcept {
		if (compat_.setPlugins == nullptr) {
			return true;
		}
		try {
			std::lock_guard lock(push_); // the last push must carry the newest set
			const auto      inputs = resources_.CollectStrings();
			std::vector<std::string> namespaces;
			namespaces.reserve(inputs.size());
			std::vector<ol_plugin_string_source> sources;
			sources.reserve(inputs.size());
			for (const auto& input : inputs) {
				namespaces.push_back(runtime::localization::PluginNamespace(input.pluginId));
				sources.push_back({namespaces.back().c_str(), input.path.c_str(),
				                   reinterpret_cast<const char*>(input.bytes->data()), input.bytes->size()});
			}
			return compat_.setPlugins(sources.data(), sources.size()) != 0;
		} catch (...) {
			return false;
		}
	}

	Core&                             core_;
	CompatStrings                     compat_;
	runtime::ResourceServiceProvider& resources_;
	LogSink&                          log_;
	std::mutex                        push_;
};

class LocalizationFamily final : public ServiceFamily {
public:
	LocalizationFamily(ServiceFamilyContext& context, runtime::RuntimeServices& services, const CompatStrings& compat)
		: tables_(context.tables), services_(services), hooks_(context.core, compat, services.resource, context.log) {}

	~LocalizationFamily() override {
		tables_.Disable(D2RL::ServiceId::Localization);
		services_.SetGameHooks(nullptr);
	}

	// The hooks are in place before the first query can reach them.
	[[nodiscard]] bool Start() noexcept {
		services_.SetGameHooks(&hooks_);
		return tables_.Enable(services_.localization);
	}

private:
	ServiceTables&            tables_;
	runtime::RuntimeServices& services_;
	CompatStringHooks         hooks_;
};

// The first name that does not resolve, or null when the lookups are complete.
const char* Resolve(const GameSymbols& symbols, CompatStrings& compat) noexcept {
	compat.byId = symbols.Fn<ByIdFn>(ByIdSymbol);
	if (compat.byId == nullptr) {
		return ByIdSymbol;
	}
	compat.byKey = symbols.Fn<ByKeyFn>(ByKeySymbol);
	if (compat.byKey == nullptr) {
		return ByKeySymbol;
	}
	const auto fits = [](const std::optional<uintptr_t>& offset) { return offset && *offset <= KeyViewBytes - sizeof(uint64_t); };
	const auto data = symbols.Field(KeyDataSymbol);
	if (!fits(data)) {
		return KeyDataSymbol;
	}
	const auto length = symbols.Field(KeyLengthSymbol);
	if (!fits(length)) {
		return KeyLengthSymbol;
	}
	compat.keyData     = *data;
	compat.keyLength   = *length;
	compat.missingText = static_cast<const char* const*>(symbols.Var(MissingTextSymbol));
	if (compat.missingText == nullptr) {
		return MissingTextSymbol;
	}
	compat.setPlugins = symbols.Fn<ol_set_plugin_string_sources_fn>(PluginStringsSymbol);
	return nullptr;
}

}

std::unique_ptr<ServiceFamily> CreateLocalizationFamily(ServiceFamilyContext& context) {
	runtime::RuntimeServices* services = runtime::ActiveRuntimeServices();
	if (services == nullptr || context.symbols == nullptr) {
		context.log.Write(LogLevel::Warn, "Localization service unavailable: the host supplies no game symbols.");
		return nullptr;
	}
	CompatStrings compat;
	if (const char* missing = Resolve(*context.symbols, compat)) {
		context.log.Write(LogLevel::Warn, std::string("Localization service unavailable: the game symbol ") + missing + " is not bound.");
		return nullptr;
	}
	auto family = std::make_unique<LocalizationFamily>(context, *services, compat);
	if (!family->Start()) {
		context.log.Write(LogLevel::Warn, "Localization service unavailable: the provider could not be enabled.");
		return nullptr;
	}
	if (compat.setPlugins == nullptr) {
		context.log.Write(LogLevel::Warn,
		                  std::string("Plugin strings are not in the string store: the game symbol ") + PluginStringsSymbol + " is not bound.");
	}
	return family;
}

}
