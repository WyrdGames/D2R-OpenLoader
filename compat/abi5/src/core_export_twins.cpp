#include <openloader_compat/abi5/core_export_twins.h>

#include <atomic>

namespace openloader::internal::compat {

namespace {
std::atomic<const CoreExportBridge*> g_bridge{nullptr};

const CoreExportBridge kEmpty{};

const TwinInfo kTwins[] = {
    {"ol_version", "Version", 1},
    {"ol_has_active_mod", "HasActiveMod", 2},
    {"ol_is_debug_mode_enabled", "IsDebugModeEnabled", 3},
    {"ol_register_command", "RegisterCommand", 4},
    {"ol_register_cvar", "RegisterCVar", 5},
    {"ol_write_console_message", "WriteConsoleMessage", 6},
    {"ol_get_mod_build_version", "GetModBuildVersion", 7},
    {"ol_init_mod_integration", "InitModIntegration", 8},
    {"ol_update_mod_integration", "UpdateModIntegration", 9},
    {"ol_compile_mod_bins", "CompileModBins", 11},
    {"ol_pack_mod_mpq", "PackModMpq", 12},
    {"ol_is_in_game", "IsInGame", 13},
    {"ol_execute_console_command", "ExecuteConsoleCommand", 14},
    {"ol_prepare_host_environment", "PrepareHostEnvironment", 15},
    {"ol_get_level_id_from_unit", "GetLevelIdFromUnit", 2000},
    {"ol_get_level_id_from_room_context", "GetLevelIdFromRoomContext", 2001},
    {"ol_get_item_handedness_for_unit", "GetItemHandednessForUnit", 2002},
    {"ol_can_equip_item_pair", "CanEquipItemPair", 2003},
    {"ol_generate_unit_cast_id", "GenerateUnitCastId", 2004},
    {"ol_set_unit_cast_id", "SetUnitCastId", 2005},
    {"ol_try_get_monumod_constant", "TryGetMonumodConstant", 2006},
    {"ol_cast_amplify_damage", "CastAmplifyDamage", 2007},
};

static_assert(sizeof(kTwins) / sizeof(kTwins[0]) == kCoreExportTwinCount);
} // namespace

void setCoreExportBridge(const CoreExportBridge* bridge) noexcept {
    g_bridge.store(bridge, std::memory_order_release);
}

const CoreExportBridge* coreExportBridge() noexcept {
    const auto* b = g_bridge.load(std::memory_order_acquire);
    return b != nullptr ? b : &kEmpty;
}

const TwinInfo* coreExportTwinTable() noexcept { return kTwins; }

} // namespace openloader::internal::compat

// Each twin calls through the bridge when set, else the safe default.

const char* ol_version() noexcept {
    const auto* b = openloader::internal::compat::coreExportBridge();
    return b->version ? b->version() : "";
}

bool ol_has_active_mod() noexcept {
    const auto* b = openloader::internal::compat::coreExportBridge();
    return b->hasActiveMod ? b->hasActiveMod() : false;
}

bool ol_is_debug_mode_enabled() noexcept {
    const auto* b = openloader::internal::compat::coreExportBridge();
    return b->isDebugModeEnabled ? b->isDebugModeEnabled() : false;
}

bool ol_register_command(const void* registration) noexcept {
    const auto* b = openloader::internal::compat::coreExportBridge();
    return b->registerCommand ? b->registerCommand(registration) : false;
}

bool ol_register_cvar(const void* registration) noexcept {
    const auto* b = openloader::internal::compat::coreExportBridge();
    return b->registerCVar ? b->registerCVar(registration) : false;
}

void ol_write_console_message(const char* text, int32_t kind) noexcept {
    const auto* b = openloader::internal::compat::coreExportBridge();
    if (b->writeConsoleMessage) b->writeConsoleMessage(text, kind);
}

uint32_t ol_get_mod_build_version() noexcept {
    const auto* b = openloader::internal::compat::coreExportBridge();
    return b->getModBuildVersion ? b->getModBuildVersion() : 0;
}

bool ol_init_mod_integration(const void* modName, char* err, size_t errSize) noexcept {
    const auto* b = openloader::internal::compat::coreExportBridge();
    return b->initModIntegration ? b->initModIntegration(modName, err, errSize) : false;
}

bool ol_update_mod_integration(const void* modName, char* err, size_t errSize) noexcept {
    const auto* b = openloader::internal::compat::coreExportBridge();
    return b->updateModIntegration ? b->updateModIntegration(modName, err, errSize) : false;
}

bool ol_compile_mod_bins(const void* modName, void* result, char* err, size_t errSize) noexcept {
    const auto* b = openloader::internal::compat::coreExportBridge();
    return b->compileModBins ? b->compileModBins(modName, result, err, errSize) : false;
}

bool ol_pack_mod_mpq(const void* request, void* result) noexcept {
    const auto* b = openloader::internal::compat::coreExportBridge();
    return b->packModMpq ? b->packModMpq(request, result) : false;
}

bool ol_is_in_game() noexcept {
    const auto* b = openloader::internal::compat::coreExportBridge();
    return b->isInGame ? b->isInGame() : false;
}

bool ol_execute_console_command(const char* command) noexcept {
    const auto* b = openloader::internal::compat::coreExportBridge();
    return b->executeConsoleCommand ? b->executeConsoleCommand(command) : false;
}

bool ol_prepare_host_environment(char* err, size_t errSize) noexcept {
    const auto* b = openloader::internal::compat::coreExportBridge();
    return b->prepareHostEnvironment ? b->prepareHostEnvironment(err, errSize) : false;
}

int32_t ol_get_level_id_from_unit(const void* unit) noexcept {
    const auto* b = openloader::internal::compat::coreExportBridge();
    return b->getLevelIdFromUnit ? b->getLevelIdFromUnit(unit) : 0;
}

int32_t ol_get_level_id_from_room_context(const void* room) noexcept {
    const auto* b = openloader::internal::compat::coreExportBridge();
    return b->getLevelIdFromRoomContext ? b->getLevelIdFromRoomContext(room) : 0;
}

int32_t ol_get_item_handedness_for_unit(void* unit, void* item, uint8_t policy) noexcept {
    const auto* b = openloader::internal::compat::coreExportBridge();
    return b->getItemHandednessForUnit ? b->getItemHandednessForUnit(unit, item, policy) : 0;
}

bool ol_can_equip_item_pair(void* unit, void* a, void* b, int32_t loc, uint32_t flags) noexcept {
    const auto* bridge = openloader::internal::compat::coreExportBridge();
    return bridge->canEquipItemPair ? bridge->canEquipItemPair(unit, a, b, loc, flags) : false;
}

uint32_t ol_generate_unit_cast_id(void* game) noexcept {
    const auto* b = openloader::internal::compat::coreExportBridge();
    return b->generateUnitCastId ? b->generateUnitCastId(game) : 0;
}

void ol_set_unit_cast_id(void* unit, uint32_t castId) noexcept {
    const auto* b = openloader::internal::compat::coreExportBridge();
    if (b->setUnitCastId) b->setUnitCastId(unit, castId);
}

bool ol_try_get_monumod_constant(uint8_t ver, uint32_t row, int32_t* out) noexcept {
    const auto* b = openloader::internal::compat::coreExportBridge();
    return b->tryGetMonumodConstant ? b->tryGetMonumodConstant(ver, row, out) : false;
}

void ol_cast_amplify_damage(void* game, void* unit) noexcept {
    const auto* b = openloader::internal::compat::coreExportBridge();
    if (b->castAmplifyDamage) b->castAmplifyDamage(game, unit);
}
