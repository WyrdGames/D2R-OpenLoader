#pragma once

// Named ol_* C-ABI twins of the host core DLL's public exports [LH-17].
//
// Every public export (core_exports.h ordinals 1..15 and
// reimplementation_exports.h ordinals 2000..2007) has a corresponding
// ol_* named function here. The ordinal surface itself is a host's or
// clean-room compat layer's job: this file is the named interface.
//
// At link time the compose step registers a CoreExportBridge whose
// function pointers map to the services the host supplied. Without a
// bridge (or when a slot is nullptr) each twin returns its documented
// safe default: empty string, false, 0, or no-op.

#include <cstddef>
#include <cstdint>

namespace openloader::internal::compat {

struct CoreExportBridge {
    const char* (*version)() noexcept = nullptr;
    bool (*hasActiveMod)() noexcept = nullptr;
    bool (*isDebugModeEnabled)() noexcept = nullptr;
    bool (*registerCommand)(const void* registration) noexcept = nullptr;
    bool (*registerCVar)(const void* registration) noexcept = nullptr;
    void (*writeConsoleMessage)(const char* text, int32_t kind) noexcept = nullptr;
    uint32_t (*getModBuildVersion)() noexcept = nullptr;
    bool (*initModIntegration)(const void* modName, char* err, size_t errSize) noexcept = nullptr;
    bool (*updateModIntegration)(const void* modName, char* err, size_t errSize) noexcept = nullptr;
    bool (*compileModBins)(const void* modName, void* result, char* err, size_t errSize) noexcept = nullptr;
    bool (*packModMpq)(const void* request, void* result) noexcept = nullptr;
    bool (*isInGame)() noexcept = nullptr;
    bool (*executeConsoleCommand)(const char* command) noexcept = nullptr;
    bool (*prepareHostEnvironment)(char* err, size_t errSize) noexcept = nullptr;

    int32_t (*getLevelIdFromUnit)(const void* unit) noexcept = nullptr;
    int32_t (*getLevelIdFromRoomContext)(const void* room) noexcept = nullptr;
    int32_t (*getItemHandednessForUnit)(void* unit, void* item, uint8_t policy) noexcept = nullptr;
    bool (*canEquipItemPair)(void* unit, void* a, void* b, int32_t loc, uint32_t flags) noexcept = nullptr;
    uint32_t (*generateUnitCastId)(void* game) noexcept = nullptr;
    void (*setUnitCastId)(void* unit, uint32_t castId) noexcept = nullptr;
    bool (*tryGetMonumodConstant)(uint8_t ver, uint32_t row, int32_t* out) noexcept = nullptr;
    void (*castAmplifyDamage)(void* game, void* unit) noexcept = nullptr;
};

void setCoreExportBridge(const CoreExportBridge* bridge) noexcept;
[[nodiscard]] const CoreExportBridge* coreExportBridge() noexcept;

inline constexpr uint32_t kCoreExportTwinCount = 22;

struct TwinInfo {
    const char* olName;
    const char* coreName;
    uint16_t ordinal;
};

const TwinInfo* coreExportTwinTable() noexcept;

} // namespace openloader::internal::compat

#ifdef _WIN32
#define OL_TWIN_EXPORT extern "C" __declspec(dllexport)
#else
#define OL_TWIN_EXPORT extern "C" __attribute__((visibility("default")))
#endif

OL_TWIN_EXPORT const char* ol_version() noexcept;
OL_TWIN_EXPORT bool ol_has_active_mod() noexcept;
OL_TWIN_EXPORT bool ol_is_debug_mode_enabled() noexcept;
OL_TWIN_EXPORT bool ol_register_command(const void* registration) noexcept;
OL_TWIN_EXPORT bool ol_register_cvar(const void* registration) noexcept;
OL_TWIN_EXPORT void ol_write_console_message(const char* text, int32_t kind) noexcept;
OL_TWIN_EXPORT uint32_t ol_get_mod_build_version() noexcept;
OL_TWIN_EXPORT bool ol_init_mod_integration(const void* modName, char* err, size_t errSize) noexcept;
OL_TWIN_EXPORT bool ol_update_mod_integration(const void* modName, char* err, size_t errSize) noexcept;
OL_TWIN_EXPORT bool ol_compile_mod_bins(const void* modName, void* result, char* err, size_t errSize) noexcept;
OL_TWIN_EXPORT bool ol_pack_mod_mpq(const void* request, void* result) noexcept;
OL_TWIN_EXPORT bool ol_is_in_game() noexcept;
OL_TWIN_EXPORT bool ol_execute_console_command(const char* command) noexcept;
OL_TWIN_EXPORT bool ol_prepare_host_environment(char* err, size_t errSize) noexcept;

OL_TWIN_EXPORT int32_t ol_get_level_id_from_unit(const void* unit) noexcept;
OL_TWIN_EXPORT int32_t ol_get_level_id_from_room_context(const void* room) noexcept;
OL_TWIN_EXPORT int32_t ol_get_item_handedness_for_unit(void* unit, void* item, uint8_t policy) noexcept;
OL_TWIN_EXPORT bool ol_can_equip_item_pair(void* unit, void* a, void* b, int32_t loc, uint32_t flags) noexcept;
OL_TWIN_EXPORT uint32_t ol_generate_unit_cast_id(void* game) noexcept;
OL_TWIN_EXPORT void ol_set_unit_cast_id(void* unit, uint32_t castId) noexcept;
OL_TWIN_EXPORT bool ol_try_get_monumod_constant(uint8_t ver, uint32_t row, int32_t* out) noexcept;
OL_TWIN_EXPORT void ol_cast_amplify_damage(void* game, void* unit) noexcept;
