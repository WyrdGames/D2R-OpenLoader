#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::backup {

enum class BackupError : uint8_t {
	Ok,
	InActiveGame,
	InvalidTarget,
	SourceNotFound,
	SnapshotNotFound,
	IntegrityFailed,
	IoError,
	InvalidManifest,
};

enum class BackupTargetKind : uint8_t {
	Character,
	SharedStash,
};

enum class BackupTrigger : uint8_t {
	Auto,
	Manual,
	PreRestore,
};

inline constexpr uint32_t kMinMaxBackups     = 1;
inline constexpr uint32_t kMaxMaxBackups     = 100;
inline constexpr uint32_t kDefaultMaxBackups = 10;

struct BackupConfig {
	bool     enabled              = false;
	uint32_t maxBackups           = kDefaultMaxBackups;
	bool     includeSharedStashes = true;

	[[nodiscard]] bool operator==(const BackupConfig&) const = default;
};

struct BackupFileEntry {
	std::string filename;
	uint64_t    sizeBytes = 0;
	std::string blake2bHex;
};

struct BackupSnapshotInfo {
	std::string                  id;
	std::string                  targetName;
	BackupTargetKind             kind    = BackupTargetKind::Character;
	BackupTrigger                trigger = BackupTrigger::Manual;
	std::string                  createdUtc;
	uint64_t                     totalBytes = 0;
	std::filesystem::path        snapshotDir;
	std::vector<BackupFileEntry> files;
};

struct BackupProfile {
	std::string           label;
	std::filesystem::path saveDir;
	bool                  isActive = false;
};

struct BackupStatus {
	BackupError error = BackupError::Ok;
	std::string message;

	[[nodiscard]] bool Ok() const noexcept { return error == BackupError::Ok; }
};

struct AutoBackupReport {
	uint32_t charactersBackedUp    = 0;
	uint32_t sharedStashesBackedUp = 0;
	uint32_t skippedUnchanged      = 0;
	uint32_t targetsFailed         = 0;
	uint32_t snapshotsPruned       = 0;
	uint64_t totalBytes            = 0;
};

[[nodiscard]] const char* BackupTriggerName(BackupTrigger trigger) noexcept;
[[nodiscard]] bool        ParseBackupTrigger(std::string_view text, BackupTrigger& out) noexcept;
[[nodiscard]] const char* BackupTargetKindName(BackupTargetKind kind) noexcept;
[[nodiscard]] bool        ParseBackupTargetKind(std::string_view text, BackupTargetKind& out) noexcept;
[[nodiscard]] uint32_t    ComputeD2sChecksum(const uint8_t* data, size_t size) noexcept;
[[nodiscard]] bool        ValidateD2sBuffer(const uint8_t* data, size_t size) noexcept;
[[nodiscard]] bool        ValidateStashStreamBuffer(const uint8_t* data, size_t size, bool allowExtended = true) noexcept;
[[nodiscard]] std::string ComputeBlake2bHex(const uint8_t* data, size_t size);
[[nodiscard]] bool        IsSafeTargetName(std::string_view name) noexcept;

class BackupManager {
public:
	static constexpr std::string_view kBackupsDirName = "_openloader_backups";

	explicit BackupManager(std::filesystem::path saveDir, std::function<bool()> inActiveGameFn = {});

	[[nodiscard]] const std::filesystem::path& SaveDir() const noexcept;
	[[nodiscard]] std::filesystem::path        BackupsRoot() const;
	[[nodiscard]] bool                         InActiveGame() const;

	[[nodiscard]] std::vector<std::string>        ListCharacters() const;
	[[nodiscard]] std::vector<std::string>        ListSharedStashes() const;
	[[nodiscard]] std::vector<BackupSnapshotInfo> ListSnapshots(BackupTargetKind kind, std::string_view targetName) const;

	[[nodiscard]] BackupStatus VerifySnapshot(const std::filesystem::path& snapshotDir,
	                                          BackupSnapshotInfo*          outInfo = nullptr) const;
	[[nodiscard]] BackupStatus CreateBackup(BackupTargetKind kind, std::string_view targetName, BackupTrigger trigger,
	                                        const BackupConfig& config, BackupSnapshotInfo* outInfo = nullptr,
	                                        uint32_t* outPrunedCount = nullptr) const;
	[[nodiscard]] BackupStatus CreateAutoBackupAll(const BackupConfig& config,
	                                               AutoBackupReport*   outReport = nullptr) const;
	[[nodiscard]] BackupStatus RestoreSnapshot(BackupTargetKind kind, std::string_view targetName,
	                                           std::string_view snapshotId, const BackupConfig& config,
	                                           BackupSnapshotInfo* outPreRestore = nullptr) const;
	[[nodiscard]] BackupStatus DeleteSnapshot(BackupTargetKind kind, std::string_view targetName,
	                                          std::string_view snapshotId) const;

	[[nodiscard]] static std::vector<BackupProfile> DiscoverProfiles(const std::filesystem::path& savedGamesRoot,
	                                                                 const std::filesystem::path& activeSaveDir);

private:
	std::filesystem::path saveDir_;
	std::function<bool()> inActiveGameFn_;
};

namespace detail {

using RestoreWriteHook =
	std::function<bool(const std::filesystem::path&, const uint8_t*, size_t, bool isRollback, std::string&)>;

void SetRestoreWriteHookForTesting(RestoreWriteHook hook);

}

}
