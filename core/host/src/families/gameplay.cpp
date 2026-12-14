#ifdef _WIN32
#include <excpt.h>
#endif

#include <openloader/core/game_symbols.h>
#include <openloader/core/log.h>
#include <openloader/core/service_family.h>
#include <openloader/runtime/runtime_services.h>

#include <openloader_internal/thread_queue.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>

namespace openloader::core {

namespace {

using LocalIndexFn    = uint32_t (*)();
using PlayerByIndexFn = void* (*)(uint32_t index);
using UnitRoomFn      = void* (*)(void* unit);
using RoomLevelIdFn   = int32_t (*)(void* room);
using ReadBaseStatFn  = int32_t (*)(void* unit, uint32_t stat, uint32_t layer);

constexpr size_t QuestDifficulties = 3;

struct GameplayNative {
	const void*     clientSession     = nullptr;
	size_t          activeGameField   = 0;
	LocalIndexFn    localPlayerIndex  = nullptr;
	PlayerByIndexFn playerByIndex     = nullptr;
	size_t          unitKindField     = 0;
	int32_t         kindPlayer        = 0;
	size_t          unitIdField       = 0;
	size_t          unitModeField     = 0;
	size_t          unitActIndexField = 0;
	size_t          unitDataField     = 0;
	UnitRoomFn      unitRoom          = nullptr;
	RoomLevelIdFn   roomLevelId       = nullptr;
	ReadBaseStatFn  readBaseStat      = nullptr; // null: the character level stays unknown
	uint32_t        statLevel         = 0;
	size_t          questRecordsField = 0;
};

template <class T>
T At(const void* base, size_t offset) noexcept {
	T value {};
	std::memcpy(&value, static_cast<const uint8_t*>(base) + offset, sizeof(T));
	return value;
}

// Reads the client's game, local player and quest words; unguarded, so callers wrap it.
void ReadUnguarded(const GameplayNative& n, runtime::GameplaySnapshot& snapshot) noexcept {
	const uintptr_t activeGame = At<uintptr_t>(n.clientSession, n.activeGameField);
	if (activeGame == 0) {
		return;
	}
	snapshot.game      = activeGame;
	snapshot.hasQuests = {false, false, false};
	void* unit        = n.playerByIndex(n.localPlayerIndex());
	if (unit == nullptr || At<int32_t>(unit, n.unitKindField) != n.kindPlayer) {
		return;
	}
	snapshot.hasPlayer = true;
	snapshot.playerId  = At<uint32_t>(unit, n.unitIdField);
	snapshot.mode      = At<uint32_t>(unit, n.unitModeField);
	snapshot.act       = static_cast<int32_t>(At<uint8_t>(unit, n.unitActIndexField));
	if (void* room = n.unitRoom(unit); room != nullptr) {
		const int32_t level = n.roomLevelId(room);
		snapshot.level      = level > 0 ? level : -1;
	}
	if (n.readBaseStat != nullptr) {
		const int32_t characterLevel = n.readBaseStat(unit, n.statLevel, 0);
		snapshot.characterLevel      = characterLevel > 0 ? characterLevel : -1;
	}
	const void* playerData = At<const void*>(unit, n.unitDataField);
	if (playerData == nullptr) {
		return;
	}
	for (size_t d = 0; d < QuestDifficulties; ++d) {
		const void* record = At<const void*>(playerData, n.questRecordsField + d * sizeof(void*));
		if (record == nullptr) {
			continue;
		}
		const void* words = At<const void*>(record, 0);
		if (words == nullptr) {
			continue;
		}
		std::memcpy(snapshot.quests[d].data(), words, snapshot.quests[d].size() * sizeof(uint16_t));
		snapshot.hasQuests[d] = true;
	}
}

// A unit or record freed under the read faults; the poll then skips this frame.
bool ReadGuarded(const GameplayNative& n, runtime::GameplaySnapshot& snapshot) noexcept {
#ifdef _WIN32
	__try {
		ReadUnguarded(n, snapshot);
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
#else
	ReadUnguarded(n, snapshot);
	return true;
#endif
}

class SymbolGameplayHooks final : public runtime::GameplayHooks {
public:
	SymbolGameplayHooks(const GameplayNative& native, internal::ThreadQueues& threads) noexcept : native_(native), threads_(threads) {}

	runtime::GameplaySnapshot ReadGameplay() noexcept override {
		runtime::GameplaySnapshot snapshot {};
		if (!threads_.isUiThread() || !ReadGuarded(native_, snapshot)) {
			return runtime::GameplaySnapshot {.valid = false};
		}
		return snapshot;
	}

private:
	GameplayNative          native_;
	internal::ThreadQueues& threads_;
};

class GameplayFamily final : public ServiceFamily {
public:
	GameplayFamily(runtime::RuntimeServices& services, const GameplayNative& native, internal::ThreadQueues& threads) noexcept
		: services_(services), hooks_(native, threads) {
		services_.SetGameplayHooks(&hooks_);
	}

	~GameplayFamily() override { services_.SetGameplayHooks(nullptr); }

private:
	runtime::RuntimeServices& services_;
	SymbolGameplayHooks       hooks_;
};

// Remembers the first name that does not resolve.
class FirstMissing {
public:
	void Need(bool bound, const char* name) noexcept {
		if (!bound && missing_ == nullptr) {
			missing_ = name;
		}
	}

	size_t Field(const std::optional<uintptr_t>& offset, const char* name) noexcept {
		Need(offset.has_value(), name);
		return offset.value_or(0);
	}

	uint64_t Const(const std::optional<uint64_t>& value, const char* name) noexcept {
		Need(value.has_value(), name);
		return value.value_or(0);
	}

	[[nodiscard]] const char* Missing() const noexcept { return missing_; }

private:
	const char* missing_ = nullptr;
};

// Each name is passed as a literal so the binding extractor sees every symbol this family reads.
const char* Resolve(const GameSymbols& s, GameplayNative& n) noexcept {
	FirstMissing m;
	n.clientSession = s.Var("game.var.client_session");
	m.Need(n.clientSession != nullptr, "game.var.client_session");
	n.activeGameField  = m.Field(s.Field("game.field.client_session_active_game"), "game.field.client_session_active_game");
	n.localPlayerIndex = s.Fn<LocalIndexFn>("game.fn.client_local_player_index");
	m.Need(n.localPlayerIndex != nullptr, "game.fn.client_local_player_index");
	n.playerByIndex = s.Fn<PlayerByIndexFn>("game.fn.client_player_by_index");
	m.Need(n.playerByIndex != nullptr, "game.fn.client_player_by_index");
	n.unitKindField = m.Field(s.Field("game.field.unit.kind"), "game.field.unit.kind");
	n.kindPlayer    = static_cast<int32_t>(m.Const(s.Const("game.const.unit_kind_player"), "game.const.unit_kind_player"));
	n.unitIdField   = m.Field(s.Field("game.field.unit.id"), "game.field.unit.id");
	n.unitModeField = m.Field(s.Field("game.field.unit.mode"), "game.field.unit.mode");
	n.unitActIndexField = m.Field(s.Field("game.field.unit.act_index"), "game.field.unit.act_index");
	n.unitDataField     = m.Field(s.Field("game.field.unit.data"), "game.field.unit.data");
	n.unitRoom          = s.Fn<UnitRoomFn>("game.fn.unit_room");
	m.Need(n.unitRoom != nullptr, "game.fn.unit_room");
	n.roomLevelId = s.Fn<RoomLevelIdFn>("game.fn.room_level_id");
	m.Need(n.roomLevelId != nullptr, "game.fn.room_level_id");
	n.statLevel         = static_cast<uint32_t>(m.Const(s.Const("game.const.stat_level"), "game.const.stat_level"));
	n.questRecordsField = m.Field(s.Field("game.field.player_data.quest_records"), "game.field.player_data.quest_records");
	n.readBaseStat      = s.Fn<ReadBaseStatFn>("compat.fn.read_wide_unit_base_stat");
	return m.Missing();
}

}

std::unique_ptr<ServiceFamily> CreateGameplayFamily(ServiceFamilyContext& context) {
	runtime::RuntimeServices* services = runtime::ActiveRuntimeServices();
	if (services == nullptr || context.symbols == nullptr) {
		return nullptr;
	}
	GameplayNative native;
	if (const char* missing = Resolve(*context.symbols, native)) {
		context.log.Write(LogLevel::Warn,
		                  std::string("Gameplay events follow the host session only: the game symbol ") + missing + " is not bound.");
		return nullptr;
	}
	if (native.readBaseStat == nullptr) {
		context.log.Write(LogLevel::Warn,
		                  "PlayerLevelChanged is not raised: the game symbol compat.fn.read_wide_unit_base_stat is not bound.");
	}
	return std::make_unique<GameplayFamily>(*services, native, context.threads);
}

}
