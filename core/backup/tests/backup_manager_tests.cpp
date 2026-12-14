#include <openloader/backup/backup_manager.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

using namespace openloader::backup;

namespace {

[[noreturn]] void Fail(const char* file, int line, const std::string& message) {
	std::fprintf(stderr, "%s:%d: %s\n", file, line, message.c_str());
	std::exit(1);
}

#define CHECK(condition)                                           \
	do {                                                           \
		if (!(condition)) {                                        \
			Fail(__FILE__, __LINE__, "check failed: " #condition); \
		}                                                          \
	} while (false)

#define CHECK_EQ(actual, expected)                                                   \
	do {                                                                             \
		const auto check_actual_   = (actual);                                       \
		const auto check_expected_ = (expected);                                     \
		if (!(check_actual_ == check_expected_)) {                                   \
			Fail(__FILE__, __LINE__, "check failed: " #actual " == " #expected);     \
		}                                                                            \
	} while (false)

void WriteLe16(std::vector<uint8_t>& buf, size_t offset, uint16_t value) {
	buf[offset]     = static_cast<uint8_t>(value & 0xFFu);
	buf[offset + 1] = static_cast<uint8_t>((value >> 8) & 0xFFu);
}

void WriteLe32(std::vector<uint8_t>& buf, size_t offset, uint32_t value) {
	buf[offset]     = static_cast<uint8_t>(value & 0xFFu);
	buf[offset + 1] = static_cast<uint8_t>((value >> 8) & 0xFFu);
	buf[offset + 2] = static_cast<uint8_t>((value >> 16) & 0xFFu);
	buf[offset + 3] = static_cast<uint8_t>((value >> 24) & 0xFFu);
}

std::vector<uint8_t> BuildValidD2s(uint32_t version, uint8_t payloadTag, size_t size = 0x200) {
	std::vector<uint8_t> buf(size, payloadTag);
	WriteLe32(buf, 0x00, 0xAA55AA55u);
	WriteLe32(buf, 0x04, version);
	WriteLe32(buf, 0x08, static_cast<uint32_t>(size));
	WriteLe32(buf, 0x0C, 0u);
	const uint32_t checksum = ComputeD2sChecksum(buf.data(), buf.size());
	WriteLe32(buf, 0x0C, checksum);
	return buf;
}

std::vector<uint8_t> BuildValidStash(uint32_t version, uint8_t payloadTag, size_t size = 0x80) {
	std::vector<uint8_t> buf(size, payloadTag);
	WriteLe32(buf, 0x00, 0xAA55AA55u);
	WriteLe32(buf, 0x04, 1u);
	WriteLe32(buf, 0x08, version);
	WriteLe32(buf, 0x0C, 50000u);
	WriteLe16(buf, 0x10, static_cast<uint16_t>(size));
	buf[0x14] = 1u;
	return buf;
}

void WriteBytes(const std::filesystem::path& path, const std::vector<uint8_t>& bytes) {
	std::error_code ec;
	if (path.has_parent_path()) {
		std::filesystem::create_directories(path.parent_path(), ec);
	}
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	CHECK(static_cast<bool>(out));
	if (!bytes.empty()) {
		out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
	}
	CHECK(static_cast<bool>(out));
}

void WriteText(const std::filesystem::path& path, std::string_view text) {
	std::vector<uint8_t> bytes(text.begin(), text.end());
	WriteBytes(path, bytes);
}

std::vector<uint8_t> ReadBytes(const std::filesystem::path& path) {
	std::ifstream in(path, std::ios::binary | std::ios::ate);
	CHECK(static_cast<bool>(in));
	const auto size = static_cast<size_t>(in.tellg());
	in.seekg(0, std::ios::beg);
	std::vector<uint8_t> buf(size);
	if (size > 0) {
		in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(size));
	}
	CHECK(static_cast<bool>(in));
	return buf;
}

std::string ReadText(const std::filesystem::path& path) {
	std::vector<uint8_t> bytes = ReadBytes(path);
	return std::string(bytes.begin(), bytes.end());
}

struct ScopedTempDir {
	std::filesystem::path path;

	explicit ScopedTempDir(std::string_view tag) {
		static uint64_t counter = 0;
		const auto      tick    = std::chrono::steady_clock::now().time_since_epoch().count();
		path                    = std::filesystem::temp_directory_path() /
		       ("ol_backup_test_" + std::string(tag) + "_" + std::to_string(tick) + "_" + std::to_string(++counter));
		std::error_code ec;
		std::filesystem::remove_all(path, ec);
		CHECK(std::filesystem::create_directories(path, ec));
	}

	~ScopedTempDir() {
		std::error_code ec;
		std::filesystem::remove_all(path, ec);
	}
};

struct ScopedRestoreWriteHook {
	explicit ScopedRestoreWriteHook(detail::RestoreWriteHook hook) {
		detail::SetRestoreWriteHookForTesting(std::move(hook));
	}
	~ScopedRestoreWriteHook() { detail::SetRestoreWriteHookForTesting({}); }

	ScopedRestoreWriteHook(const ScopedRestoreWriteHook&)            = delete;
	ScopedRestoreWriteHook& operator=(const ScopedRestoreWriteHook&) = delete;
};

bool WriteBufferForHook(const std::filesystem::path& path, const uint8_t* data, size_t size, std::string& error) {
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	if (!out) {
		error = "hook failed to open file";
		return false;
	}
	if (size > 0) {
		out.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
	}
	if (!out) {
		error = "hook failed to write file";
		return false;
	}
	return true;
}

std::string AsciiLower(std::string_view text) {
	std::string out(text);
	for (char& ch : out) {
		if (ch >= 'A' && ch <= 'Z') {
			ch = static_cast<char>(ch - 'A' + 'a');
		}
	}
	return out;
}

size_t CountLiveEntriesIgnoreCase(const std::filesystem::path& dir, std::string_view expectedName) {
	const std::string expectedLower = AsciiLower(expectedName);
	size_t            count         = 0;
	std::error_code   ec;
	for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
		if (ec) {
			break;
		}
		const std::u8string u8 = entry.path().filename().u8string();
		const std::string   name(reinterpret_cast<const char*>(u8.data()), u8.size());
		if (AsciiLower(name) == expectedLower) {
			++count;
		}
	}
	return count;
}

void TestFormatValidators() {
	const auto legacy = BuildValidD2s(0x60u, 0x10);
	CHECK(ValidateD2sBuffer(legacy.data(), legacy.size()));

	const auto retail = BuildValidD2s(0x69u, 0x11);
	CHECK(ValidateD2sBuffer(retail.data(), retail.size()));

	const auto extended = BuildValidD2s(0x44520005u, 0x22);
	CHECK(ValidateD2sBuffer(extended.data(), extended.size()));

	const auto extendedV6 = BuildValidD2s(0x44520006u, 0x23);
	CHECK(ValidateD2sBuffer(extendedV6.data(), extendedV6.size()));

	const auto tooOld = BuildValidD2s(0x46u, 0x24);
	CHECK(!ValidateD2sBuffer(tooOld.data(), tooOld.size()));

	const auto aboveRetail = BuildValidD2s(0x6Au, 0x25);
	CHECK(!ValidateD2sBuffer(aboveRetail.data(), aboveRetail.size()));

	const auto badExtended = BuildValidD2s(0x44520007u, 0x26);
	CHECK(!ValidateD2sBuffer(badExtended.data(), badExtended.size()));

	auto badMagic = retail;
	badMagic[0]   = 0x00;
	CHECK(!ValidateD2sBuffer(badMagic.data(), badMagic.size()));

	auto badChecksum = retail;
	badChecksum[0x20] ^= 0xFFu;
	CHECK(!ValidateD2sBuffer(badChecksum.data(), badChecksum.size()));

	auto badVersion = retail;
	WriteLe32(badVersion, 0x04, 0x12345678u);
	WriteLe32(badVersion, 0x0C, ComputeD2sChecksum(badVersion.data(), badVersion.size()));
	CHECK(!ValidateD2sBuffer(badVersion.data(), badVersion.size()));

	CHECK(!ValidateD2sBuffer(retail.data(), 0x100));
	CHECK(!ValidateD2sBuffer(nullptr, 0x200));

	const auto retailStash = BuildValidStash(0x69u, 0x33);
	CHECK(ValidateStashStreamBuffer(retailStash.data(), retailStash.size(), true));
	CHECK(ValidateStashStreamBuffer(retailStash.data(), retailStash.size(), false));

	const auto extStash = BuildValidStash(0x44520005u, 0x44);
	CHECK(ValidateStashStreamBuffer(extStash.data(), extStash.size(), true));
	CHECK(!ValidateStashStreamBuffer(extStash.data(), extStash.size(), false));

	const auto extStashV6 = BuildValidStash(0x44520006u, 0x45);
	CHECK(ValidateStashStreamBuffer(extStashV6.data(), extStashV6.size(), true));
	CHECK(!ValidateStashStreamBuffer(extStashV6.data(), extStashV6.size(), false));

	CHECK(!ValidateStashStreamBuffer(nullptr, 0, true));
	CHECK(!ValidateStashStreamBuffer(retailStash.data(), 0, true));
	CHECK(!ValidateStashStreamBuffer(retailStash.data(), 3, true));

	const std::vector<uint8_t> nonMagic = {0x01, 0x02, 0x03, 0x04};
	CHECK(!ValidateStashStreamBuffer(nonMagic.data(), nonMagic.size(), true));

	const std::vector<uint8_t> nonMagicFull(0x40, 0x55);
	CHECK(!ValidateStashStreamBuffer(nonMagicFull.data(), nonMagicFull.size(), true));

	auto truncatedStash = retailStash;
	truncatedStash.resize(0x20);
	CHECK(!ValidateStashStreamBuffer(truncatedStash.data(), truncatedStash.size(), true));

	auto badSizeStash = retailStash;
	WriteLe16(badSizeStash, 0x10, 0x99);
	CHECK(!ValidateStashStreamBuffer(badSizeStash.data(), badSizeStash.size(), true));
}

void TestNamesAndHelpers() {
	BackupTrigger trigger = BackupTrigger::Manual;
	CHECK_EQ(std::string(BackupTriggerName(BackupTrigger::Auto)), "auto");
	CHECK_EQ(std::string(BackupTriggerName(BackupTrigger::Manual)), "manual");
	CHECK_EQ(std::string(BackupTriggerName(BackupTrigger::PreRestore)), "pre_restore");
	CHECK(ParseBackupTrigger("auto", trigger) && trigger == BackupTrigger::Auto);
	CHECK(ParseBackupTrigger("manual", trigger) && trigger == BackupTrigger::Manual);
	CHECK(ParseBackupTrigger("pre_restore", trigger) && trigger == BackupTrigger::PreRestore);
	CHECK(!ParseBackupTrigger("unknown", trigger));

	BackupTargetKind kind = BackupTargetKind::Character;
	CHECK_EQ(std::string(BackupTargetKindName(BackupTargetKind::Character)), "character");
	CHECK_EQ(std::string(BackupTargetKindName(BackupTargetKind::SharedStash)), "shared_stash");
	CHECK(ParseBackupTargetKind("character", kind) && kind == BackupTargetKind::Character);
	CHECK(ParseBackupTargetKind("shared_stash", kind) && kind == BackupTargetKind::SharedStash);
	CHECK(!ParseBackupTargetKind("stash", kind));

	const std::string emptyHash = ComputeBlake2bHex(nullptr, 0);
	CHECK_EQ(emptyHash.size(), size_t{64});
	const uint8_t     msg[] = {'a', 'b', 'c'};
	const std::string abc1  = ComputeBlake2bHex(msg, sizeof(msg));
	const std::string abc2  = ComputeBlake2bHex(msg, sizeof(msg));
	CHECK_EQ(abc1, abc2);
	CHECK(abc1 != emptyHash);

	CHECK(IsSafeTargetName("Hero"));
	CHECK(IsSafeTargetName("SharedStashSoftCoreV2"));
	CHECK(IsSafeTargetName("My.Hero-01_test"));
	CHECK(!IsSafeTargetName(""));
	CHECK(!IsSafeTargetName("../evil"));
	CHECK(!IsSafeTargetName("a/b"));
	CHECK(!IsSafeTargetName("a\\b"));
	CHECK(!IsSafeTargetName("a..b"));
	CHECK(!IsSafeTargetName(".hidden"));
	CHECK(!IsSafeTargetName("trailing."));
	CHECK(!IsSafeTargetName(" leading"));
	CHECK(!IsSafeTargetName("trailing "));
	CHECK(!IsSafeTargetName("bad:name"));
	CHECK(!IsSafeTargetName(std::string("nul\0byte", 8)));
	CHECK(!IsSafeTargetName(std::string(129, 'a')));
}

void TestSnapshotCreationAndListing() {
	ScopedTempDir dir("create");
	const auto    heroD2s = BuildValidD2s(0x69u, 0x5A);
	const auto    heroKey = std::vector<uint8_t>{1, 2, 3, 4};
	const auto    heroMap = std::vector<uint8_t>{5, 6, 7, 8, 9};
	const auto    heroMa0 = std::vector<uint8_t>{10, 11};
	const auto    stash   = BuildValidStash(0x44520005u, 0x7B);

	WriteBytes(dir.path / "Hero.d2s", heroD2s);
	WriteBytes(dir.path / "Hero.key", heroKey);
	WriteBytes(dir.path / "Hero.map", heroMap);
	WriteBytes(dir.path / "Hero.ma0", heroMa0);
	WriteBytes(dir.path / "SharedStashSoftCoreV2.d2i", stash);

	BackupManager mgr(dir.path);
	const auto    chars = mgr.ListCharacters();
	CHECK_EQ(chars.size(), size_t{1});
	CHECK_EQ(chars[0], "Hero");

	const auto stashes = mgr.ListSharedStashes();
	CHECK_EQ(stashes.size(), size_t{1});
	CHECK_EQ(stashes[0], "SharedStashSoftCoreV2");

	BackupConfig       cfg;
	BackupSnapshotInfo charInfo;
	const auto         charSt = mgr.CreateBackup(BackupTargetKind::Character, "Hero", BackupTrigger::Manual, cfg, &charInfo);
	CHECK(charSt.Ok());
	CHECK_EQ(charInfo.targetName, "Hero");
	CHECK_EQ(charInfo.kind, BackupTargetKind::Character);
	CHECK_EQ(charInfo.trigger, BackupTrigger::Manual);
	CHECK_EQ(charInfo.files.size(), size_t{4});
	CHECK_EQ(charInfo.totalBytes, heroD2s.size() + heroKey.size() + heroMap.size() + heroMa0.size());
	CHECK(std::filesystem::is_directory(mgr.BackupsRoot() / "characters" / "Hero" / charInfo.id));
	CHECK(std::filesystem::is_regular_file(charInfo.snapshotDir / "manifest.toml"));

	const std::string manifest = ReadText(charInfo.snapshotDir / "manifest.toml");
	CHECK(manifest.find("schema = 1") != std::string::npos);
	CHECK(manifest.find(ComputeBlake2bHex(heroD2s.data(), heroD2s.size())) != std::string::npos);

	BackupSnapshotInfo verifiedChar;
	CHECK(mgr.VerifySnapshot(charInfo.snapshotDir, &verifiedChar).Ok());
	CHECK_EQ(verifiedChar.files.size(), size_t{4});

	BackupSnapshotInfo stashInfo;
	const auto         stashSt =
		mgr.CreateBackup(BackupTargetKind::SharedStash, "SharedStashSoftCoreV2", BackupTrigger::Auto, cfg, &stashInfo);
	CHECK(stashSt.Ok());
	CHECK_EQ(stashInfo.files.size(), size_t{1});
	CHECK(std::filesystem::is_directory(mgr.BackupsRoot() / "shared_stashes" / "SharedStashSoftCoreV2" / stashInfo.id));
	CHECK(mgr.VerifySnapshot(stashInfo.snapshotDir).Ok());

	// Backup directory itself must never leak into character/stash discovery.
	CHECK_EQ(mgr.ListCharacters().size(), size_t{1});
	CHECK_EQ(mgr.ListSharedStashes().size(), size_t{1});
}

void TestCorruptSourceAndAutoAll() {
	ScopedTempDir dir("corrupt_src");
	const auto    goodHero = BuildValidD2s(0x69u, 0x10);
	auto          badHero  = BuildValidD2s(0x69u, 0x20);
	badHero[0x40] ^= 0xAAu;
	auto badStash = BuildValidStash(0x69u, 0x30);
	WriteLe16(badStash, 0x10, 0xFFFF);

	WriteBytes(dir.path / "GoodHero.d2s", goodHero);
	WriteBytes(dir.path / "BadHero.d2s", badHero);
	WriteBytes(dir.path / "BadStash.d2i", badStash);

	BackupManager mgr(dir.path);
	BackupConfig  cfg;
	cfg.enabled              = true;
	cfg.includeSharedStashes = true;

	CHECK_EQ(mgr.CreateBackup(BackupTargetKind::Character, "BadHero", BackupTrigger::Manual, cfg).error,
	         BackupError::IntegrityFailed);
	CHECK_EQ(mgr.CreateBackup(BackupTargetKind::SharedStash, "BadStash", BackupTrigger::Manual, cfg).error,
	         BackupError::IntegrityFailed);
	CHECK(mgr.ListSnapshots(BackupTargetKind::Character, "BadHero").empty());

	// Disabled auto-backup is a clean no-op.
	BackupConfig disabledCfg = cfg;
	disabledCfg.enabled      = false;
	CHECK(mgr.CreateAutoBackupAll(disabledCfg).Ok());
	CHECK(mgr.ListSnapshots(BackupTargetKind::Character, "GoodHero").empty());

	// Enabled auto-backup backs up GoodHero even though BadHero and BadStash fail.
	const auto allSt = mgr.CreateAutoBackupAll(cfg);
	CHECK_EQ(allSt.error, BackupError::IntegrityFailed);
	CHECK_EQ(mgr.ListSnapshots(BackupTargetKind::Character, "GoodHero").size(), size_t{1});
	CHECK(mgr.ListSnapshots(BackupTargetKind::Character, "BadHero").empty());
}

void TestTamperedSnapshotRejection() {
	ScopedTempDir dir("tamper");
	const auto    v1 = BuildValidD2s(0x69u, 0x11);
	const auto    v2 = BuildValidD2s(0x69u, 0x22);
	WriteBytes(dir.path / "Hero.d2s", v1);
	WriteBytes(dir.path / "Hero.key", std::vector<uint8_t>{1, 2, 3});

	BackupManager      mgr(dir.path);
	BackupConfig       cfg;
	BackupSnapshotInfo snapByteTamper;
	BackupSnapshotInfo snapHashTamper;
	BackupSnapshotInfo snapMissingFile;
	CHECK(mgr.CreateBackup(BackupTargetKind::Character, "Hero", BackupTrigger::Manual, cfg, &snapByteTamper).Ok());
	CHECK(mgr.CreateBackup(BackupTargetKind::Character, "Hero", BackupTrigger::Manual, cfg, &snapHashTamper).Ok());
	CHECK(mgr.CreateBackup(BackupTargetKind::Character, "Hero", BackupTrigger::Manual, cfg, &snapMissingFile).Ok());

	// Advance live save to v2 so we can verify tampered restores leave live save untouched.
	WriteBytes(dir.path / "Hero.d2s", v2);

	// 1. Corrupt a byte in backed-up .d2s.
	auto tamperedD2s = ReadBytes(snapByteTamper.snapshotDir / "Hero.d2s");
	tamperedD2s[0x30] ^= 0xFFu;
	WriteBytes(snapByteTamper.snapshotDir / "Hero.d2s", tamperedD2s);
	CHECK_EQ(mgr.VerifySnapshot(snapByteTamper.snapshotDir).error, BackupError::IntegrityFailed);
	CHECK_EQ(mgr.RestoreSnapshot(BackupTargetKind::Character, "Hero", snapByteTamper.id, cfg).error,
	         BackupError::IntegrityFailed);
	CHECK(ReadBytes(dir.path / "Hero.d2s") == v2);

	// 2. Alter manifest.toml hash.
	std::string manifestText = ReadText(snapHashTamper.snapshotDir / "manifest.toml");
	const auto  pos          = manifestText.find("blake2b = \"");
	CHECK(pos != std::string::npos);
	const size_t hashPos = pos + 11;
	manifestText[hashPos] = (manifestText[hashPos] == '0') ? '1' : '0';
	WriteText(snapHashTamper.snapshotDir / "manifest.toml", manifestText);
	CHECK_EQ(mgr.VerifySnapshot(snapHashTamper.snapshotDir).error, BackupError::IntegrityFailed);
	CHECK_EQ(mgr.RestoreSnapshot(BackupTargetKind::Character, "Hero", snapHashTamper.id, cfg).error,
	         BackupError::IntegrityFailed);
	CHECK(ReadBytes(dir.path / "Hero.d2s") == v2);

	// 3. Remove companion file from snapshot.
	std::error_code ec;
	CHECK(std::filesystem::remove(snapMissingFile.snapshotDir / "Hero.key", ec));
	CHECK_EQ(mgr.VerifySnapshot(snapMissingFile.snapshotDir).error, BackupError::IntegrityFailed);
	CHECK_EQ(mgr.RestoreSnapshot(BackupTargetKind::Character, "Hero", snapMissingFile.id, cfg).error,
	         BackupError::IntegrityFailed);
	CHECK(ReadBytes(dir.path / "Hero.d2s") == v2);
}

void TestRestoreHappyPathAndCorruptLive() {
	ScopedTempDir dir("restore");
	const auto    v1    = BuildValidD2s(0x69u, 0x11);
	const auto    v1Key = std::vector<uint8_t>{0xAA, 0xBB};
	const auto    v2    = BuildValidD2s(0x69u, 0x22);
	const auto    v2Key = std::vector<uint8_t>{0xCC, 0xDD};

	WriteBytes(dir.path / "Hero.d2s", v1);
	WriteBytes(dir.path / "Hero.key", v1Key);

	BackupManager      mgr(dir.path);
	BackupConfig       cfg;
	BackupSnapshotInfo snapV1;
	CHECK(mgr.CreateBackup(BackupTargetKind::Character, "Hero", BackupTrigger::Manual, cfg, &snapV1).Ok());

	// Update live save to v2 and restore v1.
	WriteBytes(dir.path / "Hero.d2s", v2);
	WriteBytes(dir.path / "Hero.key", v2Key);

	BackupSnapshotInfo preRestore1;
	CHECK(mgr.RestoreSnapshot(BackupTargetKind::Character, "Hero", snapV1.id, cfg, &preRestore1).Ok());
	CHECK_EQ(preRestore1.trigger, BackupTrigger::PreRestore);
	CHECK(preRestore1.id.find("_pre_restore") != std::string::npos);
	CHECK(ReadBytes(preRestore1.snapshotDir / "Hero.d2s") == v2);
	CHECK(ReadBytes(preRestore1.snapshotDir / "Hero.key") == v2Key);
	CHECK(ReadBytes(dir.path / "Hero.d2s") == v1);
	CHECK(ReadBytes(dir.path / "Hero.key") == v1Key);

	// Now corrupt the live save on disk and ensure restore STILL succeeds and preserves the corrupt bytes in pre_restore.
	const std::vector<uint8_t> corruptLive = {0xDE, 0xAD, 0xBE, 0xEF, 0x00};
	WriteBytes(dir.path / "Hero.d2s", corruptLive);

	BackupSnapshotInfo preRestore2;
	CHECK(mgr.RestoreSnapshot(BackupTargetKind::Character, "Hero", snapV1.id, cfg, &preRestore2).Ok());
	CHECK_EQ(preRestore2.trigger, BackupTrigger::PreRestore);
	CHECK(ReadBytes(preRestore2.snapshotDir / "Hero.d2s") == corruptLive);
	CHECK(ReadBytes(dir.path / "Hero.d2s") == v1);
}

void TestInActiveGameHardGuard() {
	ScopedTempDir dir("active_game");
	const auto    v1 = BuildValidD2s(0x69u, 0x11);
	const auto    v2 = BuildValidD2s(0x69u, 0x22);
	WriteBytes(dir.path / "Hero.d2s", v1);

	bool          inGame = false;
	BackupManager mgr(dir.path, [&]() { return inGame; });
	BackupConfig  cfg;

	BackupSnapshotInfo snapV1;
	CHECK(mgr.CreateBackup(BackupTargetKind::Character, "Hero", BackupTrigger::Manual, cfg, &snapV1).Ok());
	WriteBytes(dir.path / "Hero.d2s", v2);

	inGame = true;
	CHECK(mgr.InActiveGame());
	const auto st = mgr.RestoreSnapshot(BackupTargetKind::Character, "Hero", snapV1.id, cfg);
	CHECK_EQ(st.error, BackupError::InActiveGame);
	CHECK(ReadBytes(dir.path / "Hero.d2s") == v2);
	// No pre_restore snapshot may be created when blocked by InActiveGame.
	CHECK_EQ(mgr.ListSnapshots(BackupTargetKind::Character, "Hero").size(), size_t{1});
}

void TestRetentionPruning() {
	ScopedTempDir dir("retention");
	WriteBytes(dir.path / "Hero.d2s", BuildValidD2s(0x69u, 0x42));

	BackupManager mgr(dir.path);
	BackupConfig  cfg;
	cfg.maxBackups = 2;

	BackupSnapshotInfo manual1;
	BackupSnapshotInfo manual2;
	BackupSnapshotInfo pre1;
	CHECK(mgr.CreateBackup(BackupTargetKind::Character, "Hero", BackupTrigger::Manual, cfg, &manual1).Ok());
	CHECK(mgr.CreateBackup(BackupTargetKind::Character, "Hero", BackupTrigger::PreRestore, cfg, &pre1).Ok());

	std::vector<std::string> autoIds;
	for (int i = 0; i < 5; ++i) {
		BackupSnapshotInfo autoSnap;
		CHECK(mgr.CreateBackup(BackupTargetKind::Character, "Hero", BackupTrigger::Auto, cfg, &autoSnap).Ok());
		autoIds.push_back(autoSnap.id);
	}
	CHECK(mgr.CreateBackup(BackupTargetKind::Character, "Hero", BackupTrigger::Manual, cfg, &manual2).Ok());

	const auto remaining = mgr.ListSnapshots(BackupTargetKind::Character, "Hero");
	int        autoCount = 0;
	int        manCount  = 0;
	int        preCount  = 0;
	bool       sawNewest = false;
	bool       sawOldest = false;
	for (const auto& snap : remaining) {
		if (snap.trigger == BackupTrigger::Auto) {
			++autoCount;
			if (snap.id == autoIds.back()) {
				sawNewest = true;
			}
			if (snap.id == autoIds.front()) {
				sawOldest = true;
			}
		} else if (snap.trigger == BackupTrigger::Manual) {
			++manCount;
		} else if (snap.trigger == BackupTrigger::PreRestore) {
			++preCount;
		}
	}

	CHECK_EQ(autoCount, 2);
	CHECK_EQ(manCount, 2);
	CHECK_EQ(preCount, 1);
	CHECK(sawNewest);
	CHECK(!sawOldest);
}

void TestPathTraversalAndDelete() {
	ScopedTempDir dir("traversal_delete");
	WriteBytes(dir.path / "Hero.d2s", BuildValidD2s(0x69u, 0x55));

	BackupManager mgr(dir.path);
	BackupConfig  cfg;

	CHECK_EQ(mgr.CreateBackup(BackupTargetKind::Character, "../evil", BackupTrigger::Manual, cfg).error,
	         BackupError::InvalidTarget);
	CHECK_EQ(mgr.CreateBackup(BackupTargetKind::Character, "a/b", BackupTrigger::Manual, cfg).error,
	         BackupError::InvalidTarget);
	CHECK_EQ(mgr.CreateBackup(BackupTargetKind::Character, "", BackupTrigger::Manual, cfg).error,
	         BackupError::InvalidTarget);
	CHECK_EQ(mgr.RestoreSnapshot(BackupTargetKind::Character, "Hero", "../escape", cfg).error,
	         BackupError::InvalidTarget);
	CHECK_EQ(mgr.DeleteSnapshot(BackupTargetKind::Character, "Hero", "../escape").error, BackupError::InvalidTarget);
	CHECK(mgr.ListSnapshots(BackupTargetKind::Character, "../evil").empty());

	BackupSnapshotInfo snap;
	CHECK(mgr.CreateBackup(BackupTargetKind::Character, "Hero", BackupTrigger::Manual, cfg, &snap).Ok());
	CHECK_EQ(mgr.ListSnapshots(BackupTargetKind::Character, "Hero").size(), size_t{1});

	CHECK(mgr.DeleteSnapshot(BackupTargetKind::Character, "Hero", snap.id).Ok());
	CHECK(mgr.ListSnapshots(BackupTargetKind::Character, "Hero").empty());
	CHECK_EQ(mgr.DeleteSnapshot(BackupTargetKind::Character, "Hero", snap.id).error, BackupError::SnapshotNotFound);
}

void TestDiscoverProfiles() {
	ScopedTempDir   dir("profiles");
	std::error_code ec;
	const auto      root   = dir.path / "SavedGames";
	const auto      modA   = root / "mods" / "alpha";
	const auto      modB   = root / "mods" / "beta";
	const auto      backup = root / "mods" / "_openloader_backups";
	CHECK(std::filesystem::create_directories(modA, ec));
	CHECK(std::filesystem::create_directories(modB, ec));
	CHECK(std::filesystem::create_directories(backup, ec));

	// Case 1: active dir is a mod profile.
	const auto profiles1 = BackupManager::DiscoverProfiles(root, modA);
	CHECK_EQ(profiles1.size(), size_t{3});
	CHECK_EQ(profiles1[0].label, "alpha");
	CHECK(profiles1[0].isActive);
	CHECK_EQ(profiles1[1].label, "Vanilla");
	CHECK(!profiles1[1].isActive);
	CHECK_EQ(profiles1[2].label, "beta");
	CHECK(!profiles1[2].isActive);

	// Case 2: active dir is Vanilla root (deduplicated).
	const auto profiles2 = BackupManager::DiscoverProfiles(root, root);
	CHECK_EQ(profiles2.size(), size_t{3});
	CHECK_EQ(profiles2[0].label, "Vanilla");
	CHECK(profiles2[0].isActive);
	CHECK_EQ(profiles2[1].label, "alpha");
	CHECK(!profiles2[1].isActive);
	CHECK_EQ(profiles2[2].label, "beta");
	CHECK(!profiles2[2].isActive);
}

void TestMultiPageSharedStash() {
	// 3 concatenated stash pages.
	const auto page1 = BuildValidStash(0x69u, 0x11, 0x80);
	const auto page2 = BuildValidStash(0x69u, 0x22, 0x100);
	const auto page3 = BuildValidStash(0x44520005u, 0x33, 0x90);
	std::vector<uint8_t> multiPage;
	multiPage.insert(multiPage.end(), page1.begin(), page1.end());
	multiPage.insert(multiPage.end(), page2.begin(), page2.end());
	multiPage.insert(multiPage.end(), page3.begin(), page3.end());
	CHECK(ValidateStashStreamBuffer(multiPage.data(), multiPage.size(), true));
	CHECK(!ValidateStashStreamBuffer(multiPage.data(), multiPage.size(), false));

	// >64 KiB total multi-page stash (3 pages of 32 KiB = 96 KiB).
	const auto bigPage1 = BuildValidStash(0x69u, 0x41, 0x8000);
	const auto bigPage2 = BuildValidStash(0x69u, 0x42, 0x8000);
	const auto bigPage3 = BuildValidStash(0x69u, 0x43, 0x8000);
	std::vector<uint8_t> bigStash;
	bigStash.reserve(0x18000);
	bigStash.insert(bigStash.end(), bigPage1.begin(), bigPage1.end());
	bigStash.insert(bigStash.end(), bigPage2.begin(), bigPage2.end());
	bigStash.insert(bigStash.end(), bigPage3.begin(), bigPage3.end());
	CHECK(bigStash.size() > 0xFFFFu);
	CHECK(ValidateStashStreamBuffer(bigStash.data(), bigStash.size(), true));

	// Corrupted 2nd page magic must be rejected.
	auto badSecondPage = multiPage;
	badSecondPage[page1.size()] ^= 0xFFu;
	CHECK(!ValidateStashStreamBuffer(badSecondPage.data(), badSecondPage.size(), true));

	// Corrupted 2nd page length overflowing buffer must be rejected.
	auto badSecondLen = multiPage;
	WriteLe16(badSecondLen, page1.size() + 0x10, 0x7FFFu);
	CHECK(!ValidateStashStreamBuffer(badSecondLen.data(), badSecondLen.size(), true));

	// End-to-end backup and verify of >64 KiB multi-page .d2i.
	ScopedTempDir dir("multipage_stash");
	WriteBytes(dir.path / "SharedStashSoftCoreV2.d2i", bigStash);
	BackupManager      mgr(dir.path);
	BackupConfig       cfg;
	BackupSnapshotInfo snap;
	CHECK(mgr.CreateBackup(BackupTargetKind::SharedStash, "SharedStashSoftCoreV2", BackupTrigger::Manual, cfg, &snap).Ok());
	CHECK(mgr.VerifySnapshot(snap.snapshotDir).Ok());
}

void TestManifestTargetAllowlist() {
	ScopedTempDir dir("allowlist");
	const auto    heroD2s      = BuildValidD2s(0x69u, 0x11);
	const auto    otherHeroD2s = BuildValidD2s(0x69u, 0x22);
	const auto    otherLiveD2s = BuildValidD2s(0x69u, 0x33);
	WriteBytes(dir.path / "Hero.d2s", heroD2s);
	WriteBytes(dir.path / "OtherHero.d2s", otherLiveD2s);

	BackupManager mgr(dir.path);
	BackupConfig  cfg;

	const std::string snapId  = "2026-12-12T01-00-00Z_manual";
	const auto        snapDir = mgr.BackupsRoot() / "characters" / "Hero" / snapId;
	WriteBytes(snapDir / "Hero.d2s", heroD2s);
	WriteBytes(snapDir / "OtherHero.d2s", otherHeroD2s);

	std::ostringstream manifest;
	manifest << "schema = 1\n";
	manifest << "target = \"Hero\"\n";
	manifest << "kind = \"character\"\n";
	manifest << "trigger = \"manual\"\n";
	manifest << "created_utc = \"2026-12-12T01:00:00Z\"\n";
	manifest << "total_bytes = " << (heroD2s.size() + otherHeroD2s.size()) << "\n\n";
	manifest << "[[files]]\n";
	manifest << "name = \"Hero.d2s\"\n";
	manifest << "size = " << heroD2s.size() << "\n";
	manifest << "blake2b = \"" << ComputeBlake2bHex(heroD2s.data(), heroD2s.size()) << "\"\n\n";
	manifest << "[[files]]\n";
	manifest << "name = \"OtherHero.d2s\"\n";
	manifest << "size = " << otherHeroD2s.size() << "\n";
	manifest << "blake2b = \"" << ComputeBlake2bHex(otherHeroD2s.data(), otherHeroD2s.size()) << "\"\n";
	WriteText(snapDir / "manifest.toml", manifest.str());

	CHECK_EQ(mgr.VerifySnapshot(snapDir).error, BackupError::InvalidManifest);
	CHECK_EQ(mgr.RestoreSnapshot(BackupTargetKind::Character, "Hero", snapId, cfg).error, BackupError::InvalidManifest);
	CHECK(ReadBytes(dir.path / "OtherHero.d2s") == otherLiveD2s);
}

void TestSymlinkRejection() {
#ifndef _WIN32
	ScopedTempDir   dir("symlink");
	std::error_code ec;
	const auto      heroD2s = BuildValidD2s(0x69u, 0x61);
	WriteBytes(dir.path / "Hero.d2s", heroD2s);

	BackupManager      mgr(dir.path);
	BackupConfig       cfg;
	BackupSnapshotInfo realSnap;
	CHECK(mgr.CreateBackup(BackupTargetKind::Character, "Hero", BackupTrigger::Manual, cfg, &realSnap).Ok());

	// 1. Symlinked snapshot directory must be rejected by Verify, Restore, and Delete.
	const std::string symSnapId  = "2026-12-12T02-00-00Z_manual";
	const auto        symSnapDir = mgr.BackupsRoot() / "characters" / "Hero" / symSnapId;
	std::filesystem::create_directory_symlink(realSnap.snapshotDir, symSnapDir, ec);
	CHECK(!ec);
	CHECK_EQ(mgr.VerifySnapshot(symSnapDir).error, BackupError::IntegrityFailed);
	CHECK_EQ(mgr.RestoreSnapshot(BackupTargetKind::Character, "Hero", symSnapId, cfg).error, BackupError::IntegrityFailed);
	CHECK_EQ(mgr.DeleteSnapshot(BackupTargetKind::Character, "Hero", symSnapId).error, BackupError::IntegrityFailed);
	CHECK(std::filesystem::is_directory(realSnap.snapshotDir, ec));

	// 2. Symlinked payload file inside snapshot must be rejected.
	const auto outsideFile = dir.path / "outside.bin";
	WriteBytes(outsideFile, heroD2s);
	CHECK(std::filesystem::remove(realSnap.snapshotDir / "Hero.d2s", ec));
	std::filesystem::create_symlink(outsideFile, realSnap.snapshotDir / "Hero.d2s", ec);
	CHECK(!ec);
	CHECK_EQ(mgr.VerifySnapshot(realSnap.snapshotDir).error, BackupError::IntegrityFailed);
	CHECK_EQ(mgr.RestoreSnapshot(BackupTargetKind::Character, "Hero", realSnap.id, cfg).error, BackupError::IntegrityFailed);

	// 3. Symlinked live save file must be rejected by CreateBackup.
	std::filesystem::create_symlink(outsideFile, dir.path / "LinkedHero.d2s", ec);
	CHECK(!ec);
	CHECK_EQ(mgr.CreateBackup(BackupTargetKind::Character, "LinkedHero", BackupTrigger::Manual, cfg).error,
	         BackupError::IntegrityFailed);
#endif
}

void TestDeletedCharacterDiscoveryAndRestore() {
	ScopedTempDir   dir("deleted_discovery");
	std::error_code ec;
	const auto      heroD2s = BuildValidD2s(0x69u, 0x77);
	WriteBytes(dir.path / "Hero.d2s", heroD2s);

	BackupManager      mgr(dir.path);
	BackupConfig       cfg;
	cfg.enabled = true;
	BackupSnapshotInfo snap;
	CHECK(mgr.CreateBackup(BackupTargetKind::Character, "Hero", BackupTrigger::Manual, cfg, &snap).Ok());

	// Delete live character file; it must still appear in ListCharacters() and be restorable.
	CHECK(std::filesystem::remove(dir.path / "Hero.d2s", ec));
	const auto chars = mgr.ListCharacters();
	CHECK_EQ(chars.size(), size_t{1});
	CHECK_EQ(chars[0], "Hero");

	// CreateAutoBackupAll must not fail on deleted characters that only exist in backups.
	CHECK(mgr.CreateAutoBackupAll(cfg).Ok());

	CHECK(mgr.RestoreSnapshot(BackupTargetKind::Character, "Hero", snap.id, cfg).Ok());
	CHECK(ReadBytes(dir.path / "Hero.d2s") == heroD2s);
}

void TestD2rlCompanionRoundTrip() {
	ScopedTempDir dir("sidecar_roundtrip");
	const auto    v1D2s  = BuildValidD2s(0x69u, 0x11);
	const auto    v1Key  = std::vector<uint8_t>{0x01, 0x02, 0x03};
	const auto    v1D2rl = std::vector<uint8_t>{0x44, 0x32, 0x52, 0x4C, 0x10, 0x20, 0x30, 0x40};
	const auto    v2D2s  = BuildValidD2s(0x69u, 0x22);
	const auto    v2Key  = std::vector<uint8_t>{0x04, 0x05};
	const auto    v2D2rl = std::vector<uint8_t>{0x44, 0x32, 0x52, 0x4C, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE};

	WriteBytes(dir.path / "Hero.d2s", v1D2s);
	WriteBytes(dir.path / "Hero.key", v1Key);
	WriteBytes(dir.path / "Hero.d2rl", v1D2rl);

	BackupManager      mgr(dir.path);
	BackupConfig       cfg;
	BackupSnapshotInfo snapV1;
	CHECK(mgr.CreateBackup(BackupTargetKind::Character, "Hero", BackupTrigger::Manual, cfg, &snapV1).Ok());
	CHECK_EQ(snapV1.files.size(), size_t{3});

	bool sawD2rl = false;
	for (const auto& entry : snapV1.files) {
		if (entry.filename == "Hero.d2rl") {
			sawD2rl = true;
			CHECK_EQ(entry.sizeBytes, v1D2rl.size());
			CHECK_EQ(entry.blake2bHex, ComputeBlake2bHex(v1D2rl.data(), v1D2rl.size()));
		}
	}
	CHECK(sawD2rl);

	const std::string manifest = ReadText(snapV1.snapshotDir / "manifest.toml");
	CHECK(manifest.find("Hero.d2rl") != std::string::npos);

	BackupSnapshotInfo verified;
	CHECK(mgr.VerifySnapshot(snapV1.snapshotDir, &verified).Ok());
	CHECK_EQ(verified.files.size(), size_t{3});

	WriteBytes(dir.path / "Hero.d2s", v2D2s);
	WriteBytes(dir.path / "Hero.key", v2Key);
	WriteBytes(dir.path / "Hero.d2rl", v2D2rl);

	BackupSnapshotInfo preRestore;
	CHECK(mgr.RestoreSnapshot(BackupTargetKind::Character, "Hero", snapV1.id, cfg, &preRestore).Ok());
	CHECK_EQ(preRestore.files.size(), size_t{3});
	CHECK(ReadBytes(preRestore.snapshotDir / "Hero.d2rl") == v2D2rl);
	CHECK(ReadBytes(dir.path / "Hero.d2s") == v1D2s);
	CHECK(ReadBytes(dir.path / "Hero.key") == v1Key);
	CHECK(ReadBytes(dir.path / "Hero.d2rl") == v1D2rl);

	const auto plainV1 = BuildValidD2s(0x69u, 0x33);
	const auto plainV2 = BuildValidD2s(0x69u, 0x44);
	WriteBytes(dir.path / "PlainHero.d2s", plainV1);
	WriteBytes(dir.path / "PlainHero.key", v1Key);

	BackupSnapshotInfo plainSnap;
	CHECK(mgr.CreateBackup(BackupTargetKind::Character, "PlainHero", BackupTrigger::Manual, cfg, &plainSnap).Ok());
	CHECK_EQ(plainSnap.files.size(), size_t{2});
	CHECK(mgr.VerifySnapshot(plainSnap.snapshotDir).Ok());

	WriteBytes(dir.path / "PlainHero.d2s", plainV2);
	BackupSnapshotInfo plainPreRestore;
	CHECK(mgr.RestoreSnapshot(BackupTargetKind::Character, "PlainHero", plainSnap.id, cfg, &plainPreRestore).Ok());
	CHECK_EQ(plainPreRestore.files.size(), size_t{2});
	CHECK(ReadBytes(dir.path / "PlainHero.d2s") == plainV1);
	std::error_code ec;
	CHECK(!std::filesystem::exists(dir.path / "PlainHero.d2rl", ec));
}

void TestRestoreRollbackOnMidWriteFailure() {
	ScopedTempDir   dir("rollback_mid");
	std::error_code ec;
	const auto      v1D2s  = BuildValidD2s(0x69u, 0x11);
	const auto      v1Key  = std::vector<uint8_t>{0x10, 0x20, 0x30};
	const auto      v1D2rl = std::vector<uint8_t>{0xA1, 0xA2, 0xA3, 0xA4};
	const auto      v2D2s  = BuildValidD2s(0x69u, 0x22);
	const auto      v2D2rl = std::vector<uint8_t>{0xB1, 0xB2, 0xB3, 0xB4, 0xB5};

	WriteBytes(dir.path / "Hero.d2s", v1D2s);
	WriteBytes(dir.path / "Hero.key", v1Key);
	WriteBytes(dir.path / "Hero.d2rl", v1D2rl);

	BackupManager      mgr(dir.path);
	BackupConfig       cfg;
	BackupSnapshotInfo snapV1;
	CHECK(mgr.CreateBackup(BackupTargetKind::Character, "Hero", BackupTrigger::Manual, cfg, &snapV1).Ok());

	WriteBytes(dir.path / "Hero.d2s", v2D2s);
	CHECK(std::filesystem::remove(dir.path / "Hero.key", ec));
	WriteBytes(dir.path / "Hero.d2rl", v2D2rl);

	{
		ScopedRestoreWriteHook hook(
			[](const std::filesystem::path& path, const uint8_t* data, size_t size, bool isRollback, std::string& err) {
				if (!isRollback && path.filename() == "Hero.d2rl") {
					err = "injected d2rl write failure";
					return false;
				}
				return WriteBufferForHook(path, data, size, err);
			});

		const BackupStatus st = mgr.RestoreSnapshot(BackupTargetKind::Character, "Hero", snapV1.id, cfg);
		CHECK_EQ(st.error, BackupError::IoError);
		CHECK(st.message.find("injected d2rl write failure") != std::string::npos);
		CHECK(st.message.find("rolled back 2 written file(s)") != std::string::npos);
	}

	CHECK(ReadBytes(dir.path / "Hero.d2s") == v2D2s);
	CHECK(!std::filesystem::exists(dir.path / "Hero.key", ec));
	CHECK(ReadBytes(dir.path / "Hero.d2rl") == v2D2rl);

	// Non-regular destination must abort before creating a PreRestore snapshot or touching live files.
	CHECK(std::filesystem::remove(dir.path / "Hero.d2rl", ec));
	CHECK(std::filesystem::create_directory(dir.path / "Hero.d2rl", ec));
	const size_t       snapsBeforeDirErr = mgr.ListSnapshots(BackupTargetKind::Character, "Hero").size();
	const BackupStatus dirSt             = mgr.RestoreSnapshot(BackupTargetKind::Character, "Hero", snapV1.id, cfg);
	CHECK_EQ(dirSt.error, BackupError::IoError);
	CHECK_EQ(mgr.ListSnapshots(BackupTargetKind::Character, "Hero").size(), snapsBeforeDirErr);
	CHECK(ReadBytes(dir.path / "Hero.d2s") == v2D2s);
	CHECK(!std::filesystem::exists(dir.path / "Hero.key", ec));
}

void TestRestoreD2rlFreeSnapshotOverLiveD2rl() {
	ScopedTempDir   dir("sidecar_free_over_live");
	std::error_code ec;
	const auto      v1D2s  = BuildValidD2s(0x69u, 0x11);
	const auto      v1Key  = std::vector<uint8_t>{0x01, 0x02};
	const auto      v2D2s  = BuildValidD2s(0x69u, 0x22);
	const auto      v2Key  = std::vector<uint8_t>{0x03, 0x04};
	const auto      v2D2rl = std::vector<uint8_t>{0x44, 0x32, 0x52, 0x4C, 0x99, 0x88};

	WriteBytes(dir.path / "Hero.d2s", v1D2s);
	WriteBytes(dir.path / "Hero.key", v1Key);

	BackupManager      mgr(dir.path);
	BackupConfig       cfg;
	BackupSnapshotInfo snapV1;
	CHECK(mgr.CreateBackup(BackupTargetKind::Character, "Hero", BackupTrigger::Manual, cfg, &snapV1).Ok());
	CHECK_EQ(snapV1.files.size(), size_t{2});

	WriteBytes(dir.path / "Hero.d2s", v2D2s);
	WriteBytes(dir.path / "Hero.key", v2Key);
	WriteBytes(dir.path / "Hero.d2rl", v2D2rl);

	{
		ScopedRestoreWriteHook hook(
			[](const std::filesystem::path& path, const uint8_t* data, size_t size, bool isRollback, std::string& err) {
				if (!isRollback && path.filename() == "Hero.key") {
					err = "injected key write failure";
					return false;
				}
				return WriteBufferForHook(path, data, size, err);
			});

		const BackupStatus failSt = mgr.RestoreSnapshot(BackupTargetKind::Character, "Hero", snapV1.id, cfg);
		CHECK_EQ(failSt.error, BackupError::IoError);
	}

	CHECK(ReadBytes(dir.path / "Hero.d2s") == v2D2s);
	CHECK(ReadBytes(dir.path / "Hero.key") == v2Key);
	CHECK(ReadBytes(dir.path / "Hero.d2rl") == v2D2rl);

	BackupSnapshotInfo preRestore;
	CHECK(mgr.RestoreSnapshot(BackupTargetKind::Character, "Hero", snapV1.id, cfg, &preRestore).Ok());
	CHECK(ReadBytes(dir.path / "Hero.d2s") == v1D2s);
	CHECK(ReadBytes(dir.path / "Hero.key") == v1Key);
	CHECK(!std::filesystem::exists(dir.path / "Hero.d2rl", ec));
	CHECK(ReadBytes(preRestore.snapshotDir / "Hero.d2rl") == v2D2rl);

	CHECK(std::filesystem::create_directory(dir.path / "Hero.d2rl", ec));
	const size_t       snapsBeforeDirErr = mgr.ListSnapshots(BackupTargetKind::Character, "Hero").size();
	const BackupStatus dirSt             = mgr.RestoreSnapshot(BackupTargetKind::Character, "Hero", snapV1.id, cfg);
	CHECK_EQ(dirSt.error, BackupError::IoError);
	CHECK_EQ(mgr.ListSnapshots(BackupTargetKind::Character, "Hero").size(), snapsBeforeDirErr);
}

void TestRestoreRollbackDeletedCharacterFailure() {
	ScopedTempDir   dir("rollback_deleted");
	std::error_code ec;
	const auto      v1D2s  = BuildValidD2s(0x69u, 0x51);
	const auto      v1Key  = std::vector<uint8_t>{0x01, 0x02};
	const auto      v1D2rl = std::vector<uint8_t>{0x03, 0x04, 0x05};

	WriteBytes(dir.path / "Hero.d2s", v1D2s);
	WriteBytes(dir.path / "Hero.key", v1Key);
	WriteBytes(dir.path / "Hero.d2rl", v1D2rl);

	BackupManager      mgr(dir.path);
	BackupConfig       cfg;
	BackupSnapshotInfo snapV1;
	CHECK(mgr.CreateBackup(BackupTargetKind::Character, "Hero", BackupTrigger::Manual, cfg, &snapV1).Ok());

	CHECK(std::filesystem::remove(dir.path / "Hero.d2s", ec));
	CHECK(std::filesystem::remove(dir.path / "Hero.key", ec));
	CHECK(std::filesystem::remove(dir.path / "Hero.d2rl", ec));

	{
		ScopedRestoreWriteHook hook(
			[](const std::filesystem::path& path, const uint8_t* data, size_t size, bool isRollback, std::string& err) {
				if (!isRollback && path.filename() == "Hero.key") {
					err = "injected key write failure";
					return false;
				}
				return WriteBufferForHook(path, data, size, err);
			});

		const BackupStatus st = mgr.RestoreSnapshot(BackupTargetKind::Character, "Hero", snapV1.id, cfg);
		CHECK_EQ(st.error, BackupError::IoError);
		CHECK(st.message.find("injected key write failure") != std::string::npos);
		CHECK(st.message.find("rolled back 1 written file(s)") != std::string::npos);
	}

	CHECK(!std::filesystem::exists(dir.path / "Hero.d2s", ec));
	CHECK(!std::filesystem::exists(dir.path / "Hero.key", ec));
	CHECK(!std::filesystem::exists(dir.path / "Hero.d2rl", ec));
}

void TestRestoreRollbackErrorReporting() {
	ScopedTempDir dir("rollback_err");
	const auto    v1D2s  = BuildValidD2s(0x69u, 0x61);
	const auto    v1Key  = std::vector<uint8_t>{0x11, 0x12};
	const auto    v1D2rl = std::vector<uint8_t>{0x13, 0x14};
	const auto    v2D2s  = BuildValidD2s(0x69u, 0x72);
	const auto    v2Key  = std::vector<uint8_t>{0x21, 0x22};
	const auto    v2D2rl = std::vector<uint8_t>{0x23, 0x24};

	WriteBytes(dir.path / "Hero.d2s", v1D2s);
	WriteBytes(dir.path / "Hero.key", v1Key);
	WriteBytes(dir.path / "Hero.d2rl", v1D2rl);

	BackupManager      mgr(dir.path);
	BackupConfig       cfg;
	BackupSnapshotInfo snapV1;
	CHECK(mgr.CreateBackup(BackupTargetKind::Character, "Hero", BackupTrigger::Manual, cfg, &snapV1).Ok());

	WriteBytes(dir.path / "Hero.d2s", v2D2s);
	WriteBytes(dir.path / "Hero.key", v2Key);
	WriteBytes(dir.path / "Hero.d2rl", v2D2rl);

	{
		ScopedRestoreWriteHook hook(
			[](const std::filesystem::path& path, const uint8_t* data, size_t size, bool isRollback, std::string& err) {
				if (!isRollback && path.filename() == "Hero.d2rl") {
					err = "injected forward d2rl error";
					return false;
				}
				if (isRollback && path.filename() == "Hero.key") {
					err = "injected rollback key error";
					return false;
				}
				return WriteBufferForHook(path, data, size, err);
			});

		const BackupStatus st = mgr.RestoreSnapshot(BackupTargetKind::Character, "Hero", snapV1.id, cfg);
		CHECK_EQ(st.error, BackupError::IoError);
		CHECK(st.message.find("injected forward d2rl error") != std::string::npos);
		CHECK(st.message.find("injected rollback key error") != std::string::npos);
	}

	CHECK(ReadBytes(dir.path / "Hero.d2s") == v2D2s);
	CHECK(ReadBytes(dir.path / "Hero.d2rl") == v2D2rl);
}

void TestEmptyAndNonMagicStashBackupAndPreRestore() {
	ScopedTempDir dir("stash_invalid_prerestore");
	const auto    validStash = BuildValidStash(0x44520006u, 0x71);
	WriteBytes(dir.path / "SharedStashSoftCoreV2.d2i", validStash);

	BackupManager      mgr(dir.path);
	BackupConfig       cfg;
	BackupSnapshotInfo validSnap;
	CHECK(mgr.CreateBackup(BackupTargetKind::SharedStash, "SharedStashSoftCoreV2", BackupTrigger::Manual, cfg, &validSnap)
	          .Ok());
	CHECK(mgr.VerifySnapshot(validSnap.snapshotDir).Ok());

	const std::vector<uint8_t> emptyStash;
	WriteBytes(dir.path / "SharedStashSoftCoreV2.d2i", emptyStash);
	CHECK_EQ(mgr.CreateBackup(BackupTargetKind::SharedStash, "SharedStashSoftCoreV2", BackupTrigger::Manual, cfg).error,
	         BackupError::IntegrityFailed);
	CHECK_EQ(mgr.CreateBackup(BackupTargetKind::SharedStash, "SharedStashSoftCoreV2", BackupTrigger::Auto, cfg).error,
	         BackupError::IntegrityFailed);

	BackupSnapshotInfo preEmpty;
	CHECK(mgr.RestoreSnapshot(BackupTargetKind::SharedStash, "SharedStashSoftCoreV2", validSnap.id, cfg, &preEmpty).Ok());
	CHECK_EQ(preEmpty.trigger, BackupTrigger::PreRestore);
	CHECK(ReadBytes(preEmpty.snapshotDir / "SharedStashSoftCoreV2.d2i").empty());
	CHECK(ReadBytes(dir.path / "SharedStashSoftCoreV2.d2i") == validStash);

	const std::vector<uint8_t> nonMagicStash(0x40, 0x5Au);
	WriteBytes(dir.path / "SharedStashSoftCoreV2.d2i", nonMagicStash);
	CHECK_EQ(mgr.CreateBackup(BackupTargetKind::SharedStash, "SharedStashSoftCoreV2", BackupTrigger::Manual, cfg).error,
	         BackupError::IntegrityFailed);
	CHECK_EQ(mgr.CreateBackup(BackupTargetKind::SharedStash, "SharedStashSoftCoreV2", BackupTrigger::Auto, cfg).error,
	         BackupError::IntegrityFailed);

	BackupSnapshotInfo preNonMagic;
	CHECK(mgr.RestoreSnapshot(BackupTargetKind::SharedStash, "SharedStashSoftCoreV2", validSnap.id, cfg, &preNonMagic)
	          .Ok());
	CHECK_EQ(preNonMagic.trigger, BackupTrigger::PreRestore);
	CHECK(ReadBytes(preNonMagic.snapshotDir / "SharedStashSoftCoreV2.d2i") == nonMagicStash);
	CHECK(ReadBytes(dir.path / "SharedStashSoftCoreV2.d2i") == validStash);
}

void TestAutoBackupReportAndDeduplication() {
	ScopedTempDir   dir("auto_report_dedup");
	std::error_code ec;

	const auto heroAv1  = BuildValidD2s(0x69u, 0x11);
	const auto heroAv2  = BuildValidD2s(0x69u, 0x12);
	const auto heroAv3  = BuildValidD2s(0x69u, 0x13);
	const auto heroAKey = std::vector<uint8_t>{0x01, 0x02, 0x03, 0x04};
	const auto heroB    = BuildValidD2s(0x44520006u, 0x21);
	const auto heroBD2rl = std::vector<uint8_t>{0x44, 0x32, 0x52, 0x4C, 0xAA, 0xBB};
	const auto stash    = BuildValidStash(0x44520006u, 0x31);
	auto       badHero  = BuildValidD2s(0x69u, 0x41);
	badHero[0x40] ^= 0xFFu;

	WriteBytes(dir.path / "HeroA.d2s", heroAv1);
	WriteBytes(dir.path / "HeroA.key", heroAKey);
	WriteBytes(dir.path / "HeroB.d2s", heroB);
	WriteBytes(dir.path / "BadHero.d2s", badHero);
	WriteBytes(dir.path / "SharedStashSoftCoreV2.d2i", stash);

	BackupManager mgr(dir.path);
	BackupConfig  cfg;
	cfg.enabled              = false;
	cfg.maxBackups           = 2;
	cfg.includeSharedStashes = true;

	AutoBackupReport disabledReport{9u, 9u, 9u, 9u, 9u, 999u};
	CHECK(mgr.CreateAutoBackupAll(cfg, &disabledReport).Ok());
	CHECK_EQ(disabledReport.charactersBackedUp, 0u);
	CHECK_EQ(disabledReport.sharedStashesBackedUp, 0u);
	CHECK_EQ(disabledReport.skippedUnchanged, 0u);
	CHECK_EQ(disabledReport.targetsFailed, 0u);
	CHECK_EQ(disabledReport.snapshotsPruned, 0u);
	CHECK_EQ(disabledReport.totalBytes, uint64_t{0});

	cfg.enabled = true;
	AutoBackupReport rep1;
	const auto       st1 = mgr.CreateAutoBackupAll(cfg, &rep1);
	CHECK_EQ(st1.error, BackupError::IntegrityFailed);
	CHECK_EQ(rep1.charactersBackedUp, 2u);
	CHECK_EQ(rep1.sharedStashesBackedUp, 1u);
	CHECK_EQ(rep1.skippedUnchanged, 0u);
	CHECK_EQ(rep1.targetsFailed, 1u);
	CHECK_EQ(rep1.snapshotsPruned, 0u);
	CHECK_EQ(rep1.totalBytes,
	         static_cast<uint64_t>(heroAv1.size() + heroAKey.size() + heroB.size() + stash.size()));

	AutoBackupReport rep2;
	const auto       st2 = mgr.CreateAutoBackupAll(cfg, &rep2);
	CHECK_EQ(st2.error, BackupError::IntegrityFailed);
	CHECK_EQ(rep2.charactersBackedUp, 0u);
	CHECK_EQ(rep2.sharedStashesBackedUp, 0u);
	CHECK_EQ(rep2.skippedUnchanged, 3u);
	CHECK_EQ(rep2.targetsFailed, 1u);
	CHECK_EQ(rep2.snapshotsPruned, 0u);
	CHECK_EQ(rep2.totalBytes, uint64_t{0});
	CHECK_EQ(mgr.ListSnapshots(BackupTargetKind::Character, "HeroA").size(), size_t{1});
	CHECK_EQ(mgr.ListSnapshots(BackupTargetKind::Character, "HeroB").size(), size_t{1});
	CHECK_EQ(mgr.ListSnapshots(BackupTargetKind::SharedStash, "SharedStashSoftCoreV2").size(), size_t{1});

	CHECK(std::filesystem::remove(dir.path / "BadHero.d2s", ec));

	WriteBytes(dir.path / "HeroA.d2s", heroAv2);
	AutoBackupReport rep3;
	CHECK(mgr.CreateAutoBackupAll(cfg, &rep3).Ok());
	CHECK_EQ(rep3.charactersBackedUp, 1u);
	CHECK_EQ(rep3.sharedStashesBackedUp, 0u);
	CHECK_EQ(rep3.skippedUnchanged, 2u);
	CHECK_EQ(rep3.targetsFailed, 0u);
	CHECK_EQ(rep3.snapshotsPruned, 0u);
	CHECK_EQ(rep3.totalBytes, static_cast<uint64_t>(heroAv2.size() + heroAKey.size()));
	CHECK_EQ(mgr.ListSnapshots(BackupTargetKind::Character, "HeroA").size(), size_t{2});

	WriteBytes(dir.path / "HeroA.d2s", heroAv3);
	AutoBackupReport rep4;
	CHECK(mgr.CreateAutoBackupAll(cfg, &rep4).Ok());
	CHECK_EQ(rep4.charactersBackedUp, 1u);
	CHECK_EQ(rep4.sharedStashesBackedUp, 0u);
	CHECK_EQ(rep4.skippedUnchanged, 2u);
	CHECK_EQ(rep4.targetsFailed, 0u);
	CHECK_EQ(rep4.snapshotsPruned, 1u);
	CHECK_EQ(rep4.totalBytes, static_cast<uint64_t>(heroAv3.size() + heroAKey.size()));
	CHECK_EQ(mgr.ListSnapshots(BackupTargetKind::Character, "HeroA").size(), size_t{2});

	WriteBytes(dir.path / "HeroB.d2rl", heroBD2rl);
	AutoBackupReport rep5;
	CHECK(mgr.CreateAutoBackupAll(cfg, &rep5).Ok());
	CHECK_EQ(rep5.charactersBackedUp, 1u);
	CHECK_EQ(rep5.sharedStashesBackedUp, 0u);
	CHECK_EQ(rep5.skippedUnchanged, 2u);
	CHECK_EQ(rep5.targetsFailed, 0u);
	CHECK_EQ(rep5.snapshotsPruned, 0u);
	CHECK_EQ(rep5.totalBytes, static_cast<uint64_t>(heroB.size() + heroBD2rl.size()));
	CHECK_EQ(mgr.ListSnapshots(BackupTargetKind::Character, "HeroB").size(), size_t{2});

	AutoBackupReport rep6;
	CHECK(mgr.CreateAutoBackupAll(cfg, &rep6).Ok());
	CHECK_EQ(rep6.charactersBackedUp, 0u);
	CHECK_EQ(rep6.skippedUnchanged, 3u);
	CHECK_EQ(rep6.totalBytes, uint64_t{0});

	CHECK(std::filesystem::remove(dir.path / "HeroB.d2rl", ec));
	AutoBackupReport rep7;
	CHECK(mgr.CreateAutoBackupAll(cfg, &rep7).Ok());
	CHECK_EQ(rep7.charactersBackedUp, 1u);
	CHECK_EQ(rep7.sharedStashesBackedUp, 0u);
	CHECK_EQ(rep7.skippedUnchanged, 2u);
	CHECK_EQ(rep7.targetsFailed, 0u);
	CHECK_EQ(rep7.snapshotsPruned, 1u);
	CHECK_EQ(rep7.totalBytes, static_cast<uint64_t>(heroB.size()));
	const auto heroBSnaps = mgr.ListSnapshots(BackupTargetKind::Character, "HeroB");
	CHECK_EQ(heroBSnaps.size(), size_t{2});

	BackupSnapshotInfo directSnap;
	uint32_t           directPruned = 0;
	CHECK(mgr.CreateBackup(BackupTargetKind::Character, "HeroB", BackupTrigger::Auto, cfg, &directSnap, &directPruned)
	          .Ok());
	CHECK_EQ(directPruned, 1u);
	CHECK(directSnap.id != heroBSnaps.front().id);

	auto tamperedSnapD2s = ReadBytes(directSnap.snapshotDir / "HeroB.d2s");
	tamperedSnapD2s[0x30] ^= 0xFFu;
	WriteBytes(directSnap.snapshotDir / "HeroB.d2s", tamperedSnapD2s);
	AutoBackupReport rep8;
	CHECK(mgr.CreateAutoBackupAll(cfg, &rep8).Ok());
	CHECK_EQ(rep8.charactersBackedUp, 1u);
	CHECK_EQ(rep8.skippedUnchanged, 2u);
	CHECK_EQ(rep8.snapshotsPruned, 1u);
}

void TestMixedCaseDiscoveryBackupAndRestore() {
	ScopedTempDir   dir("mixed_case");
	std::error_code ec;

	const auto v1D2s   = BuildValidD2s(0x69u, 0x11);
	const auto v1Key   = std::vector<uint8_t>{0x01, 0x02, 0x03};
	const auto v1D2rl  = std::vector<uint8_t>{0x44, 0x32, 0x52, 0x4C, 0x11, 0x22};
	const auto v2D2s   = BuildValidD2s(0x69u, 0x22);
	const auto v2Key   = std::vector<uint8_t>{0x04, 0x05};
	const auto v2D2rl  = std::vector<uint8_t>{0x44, 0x32, 0x52, 0x4C, 0x33, 0x44, 0x55};
	const auto stashV1 = BuildValidStash(0x44520006u, 0x61);
	const auto stashV2 = BuildValidStash(0x44520006u, 0x62);

	WriteBytes(dir.path / "Hero.D2S", v1D2s);
	WriteBytes(dir.path / "Hero.KEY", v1Key);
	WriteBytes(dir.path / "Hero.D2RL", v1D2rl);
	WriteBytes(dir.path / "SharedStash.D2I", stashV1);

	BackupManager mgr(dir.path);
	BackupConfig  cfg;
	cfg.enabled              = true;
	cfg.includeSharedStashes = true;

	const auto chars = mgr.ListCharacters();
	CHECK_EQ(chars.size(), size_t{1});
	CHECK_EQ(chars[0], "Hero");
	const auto stashes = mgr.ListSharedStashes();
	CHECK_EQ(stashes.size(), size_t{1});
	CHECK_EQ(stashes[0], "SharedStash");

	BackupSnapshotInfo snapWithD2rl;
	CHECK(mgr.CreateBackup(BackupTargetKind::Character, "Hero", BackupTrigger::Manual, cfg, &snapWithD2rl).Ok());
	CHECK_EQ(snapWithD2rl.files.size(), size_t{3});
	CHECK(std::filesystem::is_regular_file(snapWithD2rl.snapshotDir / "Hero.d2s", ec));
	CHECK(std::filesystem::is_regular_file(snapWithD2rl.snapshotDir / "Hero.key", ec));
	CHECK(std::filesystem::is_regular_file(snapWithD2rl.snapshotDir / "Hero.d2rl", ec));
	CHECK(mgr.VerifySnapshot(snapWithD2rl.snapshotDir).Ok());

	BackupSnapshotInfo stashSnap;
	CHECK(mgr.CreateBackup(BackupTargetKind::SharedStash, "SharedStash", BackupTrigger::Manual, cfg, &stashSnap).Ok());
	CHECK_EQ(stashSnap.files.size(), size_t{1});
	CHECK(std::filesystem::is_regular_file(stashSnap.snapshotDir / "SharedStash.d2i", ec));
	CHECK(mgr.VerifySnapshot(stashSnap.snapshotDir).Ok());

	CHECK(std::filesystem::remove(dir.path / "Hero.D2RL", ec));
	BackupSnapshotInfo snapWithoutSidecar;
	CHECK(mgr.CreateBackup(BackupTargetKind::Character, "Hero", BackupTrigger::Manual, cfg, &snapWithoutSidecar).Ok());
	CHECK_EQ(snapWithoutSidecar.files.size(), size_t{2});
	CHECK(mgr.VerifySnapshot(snapWithoutSidecar.snapshotDir).Ok());

	CHECK_EQ(mgr.ListSnapshots(BackupTargetKind::Character, "hero").size(), size_t{2});
	CHECK_EQ(mgr.ListSnapshots(BackupTargetKind::SharedStash, "sharedstash").size(), size_t{1});

	AutoBackupReport autoRep1;
	CHECK(mgr.CreateAutoBackupAll(cfg, &autoRep1).Ok());
	CHECK_EQ(autoRep1.charactersBackedUp, 1u);
	CHECK_EQ(autoRep1.sharedStashesBackedUp, 1u);
	AutoBackupReport autoRep2;
	CHECK(mgr.CreateAutoBackupAll(cfg, &autoRep2).Ok());
	CHECK_EQ(autoRep2.charactersBackedUp, 0u);
	CHECK_EQ(autoRep2.sharedStashesBackedUp, 0u);
	CHECK_EQ(autoRep2.skippedUnchanged, 2u);

	WriteBytes(dir.path / "Hero.D2S", v2D2s);
	WriteBytes(dir.path / "Hero.KEY", v2Key);
	WriteBytes(dir.path / "Hero.D2RL", v2D2rl);
	WriteBytes(dir.path / "SharedStash.D2I", stashV2);

	{
		ScopedRestoreWriteHook hook(
			[](const std::filesystem::path& path, const uint8_t* data, size_t size, bool isRollback, std::string& err) {
				if (!isRollback && path.filename() == "Hero.key") {
					err = "injected mixed-case key failure";
					return false;
				}
				return WriteBufferForHook(path, data, size, err);
			});
		const BackupStatus failSt = mgr.RestoreSnapshot(BackupTargetKind::Character, "Hero", snapWithoutSidecar.id, cfg);
		CHECK_EQ(failSt.error, BackupError::IoError);
	}
	CHECK(ReadBytes(dir.path / "Hero.D2S") == v2D2s);
	CHECK(ReadBytes(dir.path / "Hero.KEY") == v2Key);
	CHECK(ReadBytes(dir.path / "Hero.D2RL") == v2D2rl);
	CHECK_EQ(CountLiveEntriesIgnoreCase(dir.path, "Hero.d2s"), size_t{1});
	CHECK_EQ(CountLiveEntriesIgnoreCase(dir.path, "Hero.key"), size_t{1});

	BackupSnapshotInfo preRestore;
	CHECK(mgr.RestoreSnapshot(BackupTargetKind::Character, "Hero", snapWithoutSidecar.id, cfg, &preRestore).Ok());
	CHECK_EQ(preRestore.trigger, BackupTrigger::PreRestore);
	CHECK(ReadBytes(preRestore.snapshotDir / "Hero.d2s") == v2D2s);
	CHECK(ReadBytes(preRestore.snapshotDir / "Hero.key") == v2Key);
	CHECK(ReadBytes(preRestore.snapshotDir / "Hero.d2rl") == v2D2rl);
	CHECK(ReadBytes(dir.path / "Hero.d2s") == v1D2s);
	CHECK(ReadBytes(dir.path / "Hero.key") == v1Key);
	CHECK_EQ(CountLiveEntriesIgnoreCase(dir.path, "Hero.d2s"), size_t{1});
	CHECK_EQ(CountLiveEntriesIgnoreCase(dir.path, "Hero.key"), size_t{1});
	CHECK_EQ(CountLiveEntriesIgnoreCase(dir.path, "Hero.d2rl"), size_t{0});

	BackupSnapshotInfo stashPreRestore;
	CHECK(mgr.RestoreSnapshot(BackupTargetKind::SharedStash, "SharedStash", stashSnap.id, cfg, &stashPreRestore).Ok());
	CHECK_EQ(stashPreRestore.trigger, BackupTrigger::PreRestore);
	CHECK(ReadBytes(stashPreRestore.snapshotDir / "SharedStash.d2i") == stashV2);
	CHECK(ReadBytes(dir.path / "SharedStash.d2i") == stashV1);
	CHECK_EQ(CountLiveEntriesIgnoreCase(dir.path, "SharedStash.d2i"), size_t{1});

	CHECK(std::filesystem::create_directory(dir.path / "Hero.D2RL", ec));
	const size_t       snapsBeforeDirErr = mgr.ListSnapshots(BackupTargetKind::Character, "Hero").size();
	const BackupStatus dirSt             = mgr.RestoreSnapshot(BackupTargetKind::Character, "Hero", snapWithoutSidecar.id, cfg);
	CHECK_EQ(dirSt.error, BackupError::IoError);
	CHECK_EQ(mgr.ListSnapshots(BackupTargetKind::Character, "Hero").size(), snapsBeforeDirErr);

#ifndef _WIN32
	{
		ScopedTempDir   caseDir("mixed_case_posix");
		const auto      pV1 = BuildValidD2s(0x69u, 0x71);
		const auto      pV2 = BuildValidD2s(0x69u, 0x72);
		WriteBytes(caseDir.path / "Hero.d2s", pV1);
		BackupManager      caseMgr(caseDir.path);
		BackupSnapshotInfo pSnap;
		CHECK(caseMgr.CreateBackup(BackupTargetKind::Character, "Hero", BackupTrigger::Manual, cfg, &pSnap).Ok());

		CHECK(std::filesystem::remove(caseDir.path / "Hero.d2s", ec));
		WriteBytes(caseDir.path / "hero.D2S", pV2);
		const auto dedupChars = caseMgr.ListCharacters();
		CHECK_EQ(dedupChars.size(), size_t{1});
		CHECK_EQ(dedupChars[0], "hero");
		CHECK_EQ(caseMgr.ListSnapshots(BackupTargetKind::Character, "hero").size(), size_t{1});

		BackupSnapshotInfo casePre;
		CHECK(caseMgr.RestoreSnapshot(BackupTargetKind::Character, "hero", pSnap.id, cfg, &casePre).Ok());
		CHECK_EQ(casePre.trigger, BackupTrigger::PreRestore);
		CHECK(ReadBytes(casePre.snapshotDir / "hero.d2s") == pV2);
		CHECK(ReadBytes(caseDir.path / "Hero.d2s") == pV1);
		CHECK_EQ(CountLiveEntriesIgnoreCase(caseDir.path, "Hero.d2s"), size_t{1});

		const auto outside = caseDir.path / "outside.bin";
		WriteBytes(outside, v1D2rl);
		std::filesystem::create_symlink(outside, caseDir.path / "Hero.D2RL", ec);
		CHECK(!ec);
		CHECK_EQ(caseMgr.CreateBackup(BackupTargetKind::Character, "Hero", BackupTrigger::Manual, cfg).error,
		         BackupError::IntegrityFailed);
		CHECK_EQ(caseMgr.RestoreSnapshot(BackupTargetKind::Character, "Hero", pSnap.id, cfg).error,
		         BackupError::IntegrityFailed);
	}
#endif
}

void TestLongBackupPath() {
	ScopedTempDir root("long_path_backup");
	// Build a save directory deep enough that staged shared-stash snapshot files exceed 265 chars (Windows MAX_PATH).
	std::filesystem::path saveDir = root.path;
	for (int i = 0; i < 6 && saveDir.wstring().size() < 155; ++i) {
		saveDir /= ("nested_profile_segment_" + std::to_string(i));
	}
	std::error_code ec;
	std::filesystem::create_directories(saveDir, ec);
	CHECK(!ec);

	const auto stashV1 = BuildValidStash(0x69u, 0x31);
	const auto stashV2 = BuildValidStash(0x69u, 0x42);
	WriteBytes(saveDir / "ModernSharedStashSoftCoreV2.d2i", stashV1);

	BackupManager mgr(saveDir);
	BackupConfig  cfg;
	cfg.enabled              = true;
	cfg.maxBackups           = 2;
	cfg.includeSharedStashes = true;

	AutoBackupReport report;
	const auto       st = mgr.CreateAutoBackupAll(cfg, &report);
	CHECK(st.Ok());
	CHECK_EQ(report.sharedStashesBackedUp, size_t{1});
	CHECK_EQ(report.targetsFailed, size_t{0});

	const auto snaps = mgr.ListSnapshots(BackupTargetKind::SharedStash, "ModernSharedStashSoftCoreV2");
	CHECK_EQ(snaps.size(), size_t{1});
	if (!snaps.empty()) {
		const std::filesystem::path snapPayload = snaps.front().snapshotDir / "ModernSharedStashSoftCoreV2.d2i";
		CHECK(snapPayload.wstring().size() > 260);
		CHECK(mgr.VerifySnapshot(snaps.front().snapshotDir).Ok());

		WriteBytes(saveDir / "ModernSharedStashSoftCoreV2.d2i", stashV2);
		BackupSnapshotInfo preRestore;
		CHECK(mgr.RestoreSnapshot(BackupTargetKind::SharedStash, "ModernSharedStashSoftCoreV2", snaps.front().id, cfg,
		                          &preRestore)
		          .Ok());
		CHECK(ReadBytes(saveDir / "ModernSharedStashSoftCoreV2.d2i") == stashV1);
		CHECK(mgr.DeleteSnapshot(BackupTargetKind::SharedStash, "ModernSharedStashSoftCoreV2", snaps.front().id).Ok());
		CHECK(mgr.DeleteSnapshot(BackupTargetKind::SharedStash, "ModernSharedStashSoftCoreV2", preRestore.id).Ok());
	}
}

}

int main() {
	TestFormatValidators();
	TestNamesAndHelpers();
	TestSnapshotCreationAndListing();
	TestCorruptSourceAndAutoAll();
	TestTamperedSnapshotRejection();
	TestRestoreHappyPathAndCorruptLive();
	TestInActiveGameHardGuard();
	TestRetentionPruning();
	TestPathTraversalAndDelete();
	TestDiscoverProfiles();
	TestMultiPageSharedStash();
	TestManifestTargetAllowlist();
	TestSymlinkRejection();
	TestDeletedCharacterDiscoveryAndRestore();
	TestD2rlCompanionRoundTrip();
	TestRestoreRollbackOnMidWriteFailure();
	TestRestoreD2rlFreeSnapshotOverLiveD2rl();
	TestRestoreRollbackDeletedCharacterFailure();
	TestRestoreRollbackErrorReporting();
	TestEmptyAndNonMagicStashBackupAndPreRestore();
	TestAutoBackupReportAndDeduplication();
	TestMixedCaseDiscoveryBackupAndRestore();
	TestLongBackupPath();
	std::printf("ol_backup_tests: all tests passed\n");
	return 0;
}
