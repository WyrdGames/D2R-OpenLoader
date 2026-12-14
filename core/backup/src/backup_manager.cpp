#include <openloader/backup/backup_manager.h>

#include <monocypher.h>
#include <toml++/toml.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <limits>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace openloader::backup {

namespace {

constexpr uint32_t kSaveMagic         = 0xAA55AA55u;
constexpr uint32_t kOldestVersion     = 0x47u;
constexpr uint32_t kRetailVersion     = 0x69u;
constexpr uint32_t kExtendedVersion   = 0x44520005u;
constexpr uint32_t kExtendedVersionV6 = 0x44520006u;
constexpr size_t   kD2sMinSize        = 0x193;
constexpr size_t   kStashHeaderSize   = 0x40;
constexpr uint32_t kStashFormatMax    = 2u;
constexpr uint32_t kStashGoldMax      = 0x7FFFFFFFu;
constexpr uint8_t  kStashKindMax      = 2u;
constexpr size_t   kStashKindOffset   = 0x14;
constexpr size_t   kMaxTargetNameLen  = 128;
constexpr int64_t  kManifestSchema    = 1;

constexpr std::array<std::string_view, 8> kCharacterCompanionExts = {
	".key", ".map", ".ma0", ".ma1", ".ma2", ".ma3", ".ctl", ".d2rl",
};

constexpr bool IsExtendedVersion(uint32_t version) noexcept {
	return version == kExtendedVersion || version == kExtendedVersionV6;
}

uint16_t ReadLe16(const uint8_t* p) noexcept {
	return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t ReadLe32(const uint8_t* p) noexcept {
	return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
	       (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

std::filesystem::path PathFromUtf8(std::string_view utf8) {
	return std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

std::string Utf8FromPath(const std::filesystem::path& path) {
	const std::u8string u8 = path.u8string();
	return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::filesystem::path Win32LongPath(const std::filesystem::path& path) {
#ifdef _WIN32
	std::error_code       ec;
	std::filesystem::path abs = path.is_absolute() ? path : std::filesystem::absolute(path, ec);
	if (ec) {
		return path;
	}
	abs = abs.lexically_normal();
	abs.make_preferred();
	const std::wstring& w = abs.native();
	if (w.size() < 240 || w.rfind(L"\\\\?\\", 0) == 0 || w.rfind(L"\\\\.\\", 0) == 0) {
		return path;
	}
	if (w.size() >= 3 && w[1] == L':' && w[2] == L'\\') {
		return std::filesystem::path(L"\\\\?\\" + w);
	}
	if (w.size() >= 2 && w[0] == L'\\' && w[1] == L'\\') {
		return std::filesystem::path(L"\\\\?\\UNC\\" + w.substr(2));
	}
	return path;
#else
	return path;
#endif
}

bool IsSymlink(const std::filesystem::path& path) noexcept {
	std::error_code                    ec;
	const std::filesystem::file_status st = std::filesystem::symlink_status(Win32LongPath(path), ec);
	return !ec && std::filesystem::is_symlink(st);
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

bool IsLowerHex64(std::string_view text) noexcept {
	if (text.size() != 64) {
		return false;
	}
	for (char ch : text) {
		const bool isDigit = ch >= '0' && ch <= '9';
		const bool isHex   = ch >= 'a' && ch <= 'f';
		if (!isDigit && !isHex) {
			return false;
		}
	}
	return true;
}

const char* KindDirName(BackupTargetKind kind) noexcept {
	switch (kind) {
	case BackupTargetKind::Character:
		return "characters";
	case BackupTargetKind::SharedStash:
		return "shared_stashes";
	}
	return "characters";
}

std::string_view PrimaryExtension(BackupTargetKind kind) noexcept {
	return kind == BackupTargetKind::Character ? ".d2s" : ".d2i";
}

bool IsAllowedTargetFilename(BackupTargetKind kind, std::string_view targetName, std::string_view filename) {
	const std::string lowerFile = AsciiLower(filename);
	if (lowerFile == AsciiLower(std::string(targetName) + std::string(PrimaryExtension(kind)))) {
		return true;
	}
	if (kind == BackupTargetKind::Character) {
		for (std::string_view ext : kCharacterCompanionExts) {
			if (lowerFile == AsciiLower(std::string(targetName) + std::string(ext))) {
				return true;
			}
		}
	}
	return false;
}

bool EndsWithIgnoreCase(std::string_view text, std::string_view suffixLower) noexcept {
	if (text.size() < suffixLower.size()) {
		return false;
	}
	const size_t offset = text.size() - suffixLower.size();
	for (size_t i = 0; i < suffixLower.size(); ++i) {
		char c = text[offset + i];
		if (c >= 'A' && c <= 'Z') {
			c = static_cast<char>(c - 'A' + 'a');
		}
		if (c != suffixLower[i]) {
			return false;
		}
	}
	return true;
}

bool ReadFileBytes(const std::filesystem::path& path, std::vector<uint8_t>& out, std::string& error) {
	std::ifstream in(Win32LongPath(path), std::ios::binary | std::ios::ate);
	if (!in) {
		error = "Failed to open file for reading: " + Utf8FromPath(path);
		return false;
	}
	const std::streampos endPos = in.tellg();
	if (endPos < 0) {
		error = "Failed to determine file size: " + Utf8FromPath(path);
		return false;
	}
	const auto size = static_cast<size_t>(endPos);
	out.resize(size);
	in.seekg(0, std::ios::beg);
	if (size > 0) {
		in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(size));
		if (!in || static_cast<size_t>(in.gcount()) != size) {
			error = "Failed to read full file contents: " + Utf8FromPath(path);
			return false;
		}
	}
	return true;
}

bool WriteFileFlushed(const std::filesystem::path& path, const uint8_t* data, size_t size, std::string& error) {
#ifdef _WIN32
	const std::filesystem::path openPath = Win32LongPath(path);
	const HANDLE                handle =
		CreateFileW(openPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (handle == INVALID_HANDLE_VALUE) {
		error = "CreateFileW failed with error " + std::to_string(GetLastError());
		return false;
	}

	bool   writeOk     = true;
	DWORD  writeErr    = 0;
	size_t totalOffset = 0;
	while (totalOffset < size) {
		const size_t remaining = size - totalOffset;
		const DWORD  chunk     = remaining > static_cast<size_t>((std::numeric_limits<DWORD>::max)())
		                             ? (std::numeric_limits<DWORD>::max)()
		                             : static_cast<DWORD>(remaining);
		DWORD        written   = 0;
		if (!WriteFile(handle, data + totalOffset, chunk, &written, nullptr) || written == 0) {
			writeOk  = false;
			writeErr = GetLastError();
			break;
		}
		totalOffset += written;
	}

	if (writeOk && !FlushFileBuffers(handle)) {
		writeOk  = false;
		writeErr = GetLastError();
	}
	CloseHandle(handle);

	if (!writeOk) {
		error = "Failed to write file (Win32 error " + std::to_string(writeErr) + ")";
		return false;
	}
	return true;
#else
	const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0) {
		error = std::string("open failed: ") + std::strerror(errno);
		return false;
	}

	bool   writeOk     = true;
	int    writeErr    = 0;
	size_t totalOffset = 0;
	while (totalOffset < size) {
		const ssize_t written = ::write(fd, data + totalOffset, size - totalOffset);
		if (written < 0) {
			if (errno == EINTR) {
				continue;
			}
			writeOk  = false;
			writeErr = errno;
			break;
		}
		totalOffset += static_cast<size_t>(written);
	}

	if (writeOk && ::fsync(fd) != 0) {
		writeOk  = false;
		writeErr = errno;
	}
	if (::close(fd) != 0 && writeOk) {
		writeOk  = false;
		writeErr = errno;
	}

	if (!writeOk) {
		error = std::string("Failed to write file: ") + std::strerror(writeErr);
		return false;
	}
	return true;
#endif
}

bool WriteFileAtomic(const std::filesystem::path& path, const uint8_t* data, size_t size, std::string& error) {
	std::filesystem::path tmpPath = path;
	tmpPath += ".ol.tmp";

	std::error_code ec;
	if (!WriteFileFlushed(tmpPath, data, size, error)) {
		std::filesystem::remove(Win32LongPath(tmpPath), ec);
		return false;
	}

#ifdef _WIN32
	const std::filesystem::path winTmp  = Win32LongPath(tmpPath);
	const std::filesystem::path winDest = Win32LongPath(path);
	if (!MoveFileExW(winTmp.c_str(), winDest.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
		const DWORD moveErr = GetLastError();
		std::filesystem::remove(winTmp, ec);
		error = "MoveFileExW failed with error " + std::to_string(moveErr);
		return false;
	}
#else
	std::filesystem::rename(tmpPath, path, ec);
	if (ec) {
		std::error_code removeEc;
		std::filesystem::remove(tmpPath, removeEc);
		error = "Failed to atomically rename temporary file: " + ec.message();
		return false;
	}
#endif
	return true;
}

std::mutex               gRestoreWriteHookMutex;
detail::RestoreWriteHook gRestoreWriteHook;

bool WriteRestoreFile(const std::filesystem::path& path, const uint8_t* data, size_t size, bool isRollback,
                      std::string& error) {
	detail::RestoreWriteHook hook;
	{
		std::lock_guard<std::mutex> lock(gRestoreWriteHookMutex);
		hook = gRestoreWriteHook;
	}
	if (hook) {
		return hook(path, data, size, isRollback, error);
	}
	return WriteFileAtomic(path, data, size, error);
}

std::string EscapeTomlString(std::string_view input) {
	std::string out;
	out.reserve(input.size() + 2);
	out.push_back('"');
	for (char ch : input) {
		switch (ch) {
		case '\\':
			out += "\\\\";
			break;
		case '"':
			out += "\\\"";
			break;
		case '\n':
			out += "\\n";
			break;
		case '\r':
			out += "\\r";
			break;
		case '\t':
			out += "\\t";
			break;
		default:
			out.push_back(ch);
			break;
		}
	}
	out.push_back('"');
	return out;
}

std::string FormatManifestToml(const BackupSnapshotInfo& info) {
	std::ostringstream ss;
	ss << "schema = " << kManifestSchema << "\n";
	ss << "target = " << EscapeTomlString(info.targetName) << "\n";
	ss << "kind = " << EscapeTomlString(BackupTargetKindName(info.kind)) << "\n";
	ss << "trigger = " << EscapeTomlString(BackupTriggerName(info.trigger)) << "\n";
	ss << "created_utc = " << EscapeTomlString(info.createdUtc) << "\n";
	ss << "total_bytes = " << info.totalBytes << "\n";
	for (const BackupFileEntry& entry : info.files) {
		ss << "\n[[files]]\n";
		ss << "name = " << EscapeTomlString(entry.filename) << "\n";
		ss << "size = " << entry.sizeBytes << "\n";
		ss << "blake2b = " << EscapeTomlString(entry.blake2bHex) << "\n";
	}
	return ss.str();
}

void FormatUtcTimestamps(std::string& outDirStamp, std::string& outIsoUtc) {
	const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
	std::tm           utc = {};
#ifdef _WIN32
	gmtime_s(&utc, &now);
#else
	gmtime_r(&now, &utc);
#endif
	char dirBuf[64] = {};
	char isoBuf[64] = {};
	std::strftime(dirBuf, sizeof(dirBuf), "%Y-%m-%dT%H-%M-%SZ", &utc);
	std::strftime(isoBuf, sizeof(isoBuf), "%Y-%m-%dT%H:%M:%SZ", &utc);
	outDirStamp = dirBuf;
	outIsoUtc   = isoBuf;
}

std::string AllocateSnapshotId(const std::vector<std::filesystem::path>& targetRoots, std::string_view dirStamp,
                               BackupTrigger trigger) {
	const std::string base    = std::string(dirStamp) + "_" + BackupTriggerName(trigger);
	bool              sawBase = false;
	uint32_t          maxSeq  = 0;

	for (const auto& root : targetRoots) {
		const std::filesystem::path scanRoot = Win32LongPath(root);
		std::error_code             ec;
		if (!std::filesystem::is_directory(scanRoot, ec)) {
			continue;
		}
		for (const auto& entry : std::filesystem::directory_iterator(scanRoot, ec)) {
			if (ec) {
				break;
			}
			std::string name = Utf8FromPath(entry.path().filename());
			if (EndsWithIgnoreCase(name, ".ol.tmp")) {
				name.resize(name.size() - 7);
			}
			if (name == base) {
				sawBase = true;
			} else if (name.size() > base.size() + 1 && name.compare(0, base.size(), base) == 0 &&
			           name[base.size()] == '_') {
				uint32_t seq   = 0;
				bool     valid = true;
				for (size_t i = base.size() + 1; i < name.size(); ++i) {
					const char ch = name[i];
					if (ch < '0' || ch > '9') {
						valid = false;
						break;
					}
					seq = seq * 10u + static_cast<uint32_t>(ch - '0');
				}
				if (valid) {
					sawBase = true;
					if (seq > maxSeq) {
						maxSeq = seq;
					}
				}
			}
		}
	}

	if (!sawBase) {
		return base;
	}
	char suffix[16] = {};
	std::snprintf(suffix, sizeof(suffix), "_%02u", maxSeq + 1u);
	return base + suffix;
}

BackupStatus ParseManifestFile(const std::filesystem::path& snapshotDir, BackupSnapshotInfo& outInfo) {
	const std::filesystem::path manifestPath = snapshotDir / "manifest.toml";
	if (IsSymlink(manifestPath)) {
		return {BackupError::InvalidManifest, "Snapshot manifest.toml must not be a symlink."};
	}
	std::error_code ec;
	if (!std::filesystem::is_regular_file(Win32LongPath(manifestPath), ec)) {
		return {BackupError::InvalidManifest, "Snapshot manifest.toml is missing."};
	}

	std::vector<uint8_t> rawBytes;
	std::string          readErr;
	if (!ReadFileBytes(manifestPath, rawBytes, readErr)) {
		return {BackupError::InvalidManifest, readErr};
	}

	const std::string_view text(reinterpret_cast<const char*>(rawBytes.data()), rawBytes.size());
	toml::table            tbl;
	try {
		tbl = toml::parse(text);
	} catch (const toml::parse_error& err) {
		return {BackupError::InvalidManifest, std::string("Failed to parse manifest.toml: ") + err.what()};
	}

	const auto schemaOpt = tbl["schema"].value<int64_t>();
	if (!schemaOpt || *schemaOpt != kManifestSchema) {
		return {BackupError::InvalidManifest, "Unsupported or missing manifest schema version."};
	}

	const auto targetOpt     = tbl["target"].value<std::string>();
	const auto kindOpt       = tbl["kind"].value<std::string>();
	const auto triggerOpt    = tbl["trigger"].value<std::string>();
	const auto createdUtcOpt = tbl["created_utc"].value<std::string>();
	const auto totalBytesOpt = tbl["total_bytes"].value<int64_t>();
	if (!targetOpt || !kindOpt || !triggerOpt || !createdUtcOpt || !totalBytesOpt) {
		return {BackupError::InvalidManifest, "Manifest is missing required header fields."};
	}
	if (!IsSafeTargetName(*targetOpt) || createdUtcOpt->empty() || *totalBytesOpt < 0) {
		return {BackupError::InvalidManifest, "Manifest header fields contain invalid values."};
	}

	BackupTargetKind kind = BackupTargetKind::Character;
	if (!ParseBackupTargetKind(*kindOpt, kind)) {
		return {BackupError::InvalidManifest, "Manifest contains unknown target kind."};
	}
	BackupTrigger trigger = BackupTrigger::Manual;
	if (!ParseBackupTrigger(*triggerOpt, trigger)) {
		return {BackupError::InvalidManifest, "Manifest contains unknown backup trigger."};
	}

	const toml::array* filesArr = tbl["files"].as_array();
	if (!filesArr || filesArr->empty()) {
		return {BackupError::InvalidManifest, "Manifest files list is missing or empty."};
	}

	std::vector<BackupFileEntry> entries;
	entries.reserve(filesArr->size());
	std::unordered_set<std::string> seenNames;
	for (const toml::node& node : *filesArr) {
		const toml::table* entryTbl = node.as_table();
		if (!entryTbl) {
			return {BackupError::InvalidManifest, "Manifest files entry is not a table."};
		}
		const auto nameOpt = (*entryTbl)["name"].value<std::string>();
		const auto sizeOpt = (*entryTbl)["size"].value<int64_t>();
		const auto hashOpt = (*entryTbl)["blake2b"].value<std::string>();
		if (!nameOpt || !sizeOpt || !hashOpt) {
			return {BackupError::InvalidManifest, "Manifest file entry is missing required fields."};
		}
		if (!IsSafeTargetName(*nameOpt) || *sizeOpt < 0 || !IsLowerHex64(*hashOpt)) {
			return {BackupError::InvalidManifest, "Manifest file entry contains invalid values."};
		}
		if (!IsAllowedTargetFilename(kind, *targetOpt, *nameOpt)) {
			return {BackupError::InvalidManifest, "Manifest contains disallowed filename for target: " + *nameOpt};
		}
		if (!seenNames.insert(AsciiLower(*nameOpt)).second) {
			return {BackupError::InvalidManifest, "Manifest contains duplicate filename entry."};
		}
		entries.push_back(BackupFileEntry{
			*nameOpt,
			static_cast<uint64_t>(*sizeOpt),
			*hashOpt,
		});
	}

	outInfo.id          = Utf8FromPath(snapshotDir.filename());
	outInfo.targetName  = *targetOpt;
	outInfo.kind        = kind;
	outInfo.trigger     = trigger;
	outInfo.createdUtc  = *createdUtcOpt;
	outInfo.totalBytes  = static_cast<uint64_t>(*totalBytesOpt);
	outInfo.snapshotDir = snapshotDir;
	outInfo.files       = std::move(entries);
	return {BackupError::Ok, {}};
}

BackupStatus VerifyAndLoadSnapshot(const std::filesystem::path&                               snapshotDir,
                                   BackupSnapshotInfo*                                        outInfo,
                                   std::vector<std::pair<std::string, std::vector<uint8_t>>>* outPayloads) {
	if (IsSymlink(snapshotDir)) {
		return {BackupError::IntegrityFailed, "Snapshot directory must not be a symlink."};
	}
	std::error_code ec;
	if (!std::filesystem::is_directory(Win32LongPath(snapshotDir), ec)) {
		return {BackupError::SnapshotNotFound, "Snapshot directory not found."};
	}

	BackupSnapshotInfo info;
	BackupStatus       parseStatus = ParseManifestFile(snapshotDir, info);
	if (!parseStatus.Ok()) {
		return parseStatus;
	}

	const std::string expectedPrimaryLower = AsciiLower(info.targetName + std::string(PrimaryExtension(info.kind)));
	bool              sawPrimary           = false;
	uint64_t          computedTotalBytes   = 0;

	std::vector<std::pair<std::string, std::vector<uint8_t>>> payloads;
	if (outPayloads) {
		payloads.reserve(info.files.size());
	}

	for (const BackupFileEntry& entry : info.files) {
		const std::filesystem::path filePath = snapshotDir / PathFromUtf8(entry.filename);
		if (IsSymlink(filePath)) {
			return {BackupError::IntegrityFailed, "Snapshot payload file must not be a symlink: " + entry.filename};
		}
		if (!std::filesystem::is_regular_file(Win32LongPath(filePath), ec)) {
			return {BackupError::IntegrityFailed, "Snapshot file is missing: " + entry.filename};
		}

		std::vector<uint8_t> bytes;
		std::string          readErr;
		if (!ReadFileBytes(filePath, bytes, readErr)) {
			return {BackupError::IntegrityFailed, readErr};
		}
		if (bytes.size() != entry.sizeBytes) {
			return {BackupError::IntegrityFailed, "Snapshot file size mismatch: " + entry.filename};
		}
		if (ComputeBlake2bHex(bytes.data(), bytes.size()) != entry.blake2bHex) {
			return {BackupError::IntegrityFailed, "Snapshot file BLAKE2b mismatch: " + entry.filename};
		}

		if (EndsWithIgnoreCase(entry.filename, ".d2s")) {
			if (!ValidateD2sBuffer(bytes.data(), bytes.size())) {
				return {BackupError::IntegrityFailed, "Snapshot .d2s failed header/checksum validation: " + entry.filename};
			}
		} else if (EndsWithIgnoreCase(entry.filename, ".d2i")) {
			if (!ValidateStashStreamBuffer(bytes.data(), bytes.size(), true)) {
				return {BackupError::IntegrityFailed, "Snapshot .d2i failed stash validation: " + entry.filename};
			}
		}

		if (AsciiLower(entry.filename) == expectedPrimaryLower) {
			sawPrimary = true;
		}
		computedTotalBytes += bytes.size();
		if (outPayloads) {
			payloads.emplace_back(entry.filename, std::move(bytes));
		}
	}

	if (!sawPrimary) {
		return {BackupError::IntegrityFailed, "Snapshot manifest does not include the primary save file."};
	}
	if (computedTotalBytes != info.totalBytes) {
		return {BackupError::IntegrityFailed, "Snapshot total_bytes does not match file sizes."};
	}

	if (outInfo) {
		*outInfo = std::move(info);
	}
	if (outPayloads) {
		*outPayloads = std::move(payloads);
	}
	return {BackupError::Ok, {}};
}

std::filesystem::path FindLiveFileIgnoreCase(const std::filesystem::path& saveDir, std::string_view expectedName) {
	if (saveDir.empty() || expectedName.empty()) {
		return {};
	}
	const std::filesystem::path        exactPath = saveDir / PathFromUtf8(expectedName);
	std::error_code                    ec;
	const std::filesystem::file_status exactSt = std::filesystem::symlink_status(exactPath, ec);
	if (std::filesystem::exists(exactSt) || (ec && exactSt.type() != std::filesystem::file_type::not_found)) {
		return exactPath;
	}

	ec.clear();
	if (!std::filesystem::is_directory(saveDir, ec)) {
		return {};
	}

	const std::string     expectedLower = AsciiLower(expectedName);
	std::filesystem::path bestMatch;
	std::string           bestName;
	for (const auto& entry : std::filesystem::directory_iterator(saveDir, ec)) {
		if (ec) {
			break;
		}
		const std::string entryName = Utf8FromPath(entry.path().filename());
		if (entryName == BackupManager::kBackupsDirName) {
			continue;
		}
		if (AsciiLower(entryName) == expectedLower) {
			if (bestMatch.empty() || entryName < bestName) {
				bestMatch = entry.path();
				bestName  = entryName;
			}
		}
	}
	return bestMatch;
}

std::filesystem::path FindTargetDirIgnoreCase(const std::filesystem::path& kindRoot, std::string_view targetName) {
	if (kindRoot.empty() || targetName.empty()) {
		return {};
	}
	const std::filesystem::path        exactPath = kindRoot / PathFromUtf8(targetName);
	std::error_code                    ec;
	const std::filesystem::file_status exactSt = std::filesystem::symlink_status(exactPath, ec);
	if (std::filesystem::exists(exactSt) || (ec && exactSt.type() != std::filesystem::file_type::not_found)) {
		return exactPath;
	}

	ec.clear();
	if (!std::filesystem::is_directory(kindRoot, ec)) {
		return {};
	}

	const std::string     targetLower = AsciiLower(targetName);
	std::filesystem::path bestMatch;
	std::string           bestName;
	for (const auto& entry : std::filesystem::directory_iterator(kindRoot, ec)) {
		if (ec) {
			break;
		}
		const std::string entryName = Utf8FromPath(entry.path().filename());
		if (AsciiLower(entryName) == targetLower) {
			if (bestMatch.empty() || entryName < bestName) {
				bestMatch = entry.path();
				bestName  = entryName;
			}
		}
	}
	return bestMatch;
}

std::vector<std::filesystem::path> FindMatchingTargetDirs(const std::filesystem::path& kindRoot,
                                                          std::string_view             targetName) {
	std::vector<std::filesystem::path> dirs;
	const std::filesystem::path        scanKindRoot = Win32LongPath(kindRoot);
	std::error_code                    ec;
	if (IsSymlink(kindRoot) || !std::filesystem::is_directory(scanKindRoot, ec)) {
		return dirs;
	}

	const std::string targetLower = AsciiLower(targetName);
	for (const auto& entry : std::filesystem::directory_iterator(scanKindRoot, ec)) {
		if (ec) {
			break;
		}
		std::error_code entryEc;
		if (IsSymlink(entry.path()) || !entry.is_directory(entryEc)) {
			continue;
		}
		if (AsciiLower(Utf8FromPath(entry.path().filename())) == targetLower) {
			dirs.push_back(kindRoot / entry.path().filename());
		}
	}
	std::sort(dirs.begin(), dirs.end());
	return dirs;
}

BackupStatus ResolveSnapshotDir(const std::filesystem::path& backupsRoot, BackupTargetKind kind,
                                std::string_view targetName, std::string_view snapshotId,
                                std::filesystem::path& outSnapshotDir) {
	const std::filesystem::path kindRoot        = backupsRoot / KindDirName(kind);
	const std::filesystem::path exactTargetRoot = kindRoot / PathFromUtf8(targetName);
	const std::filesystem::path exactSnapDir    = exactTargetRoot / PathFromUtf8(snapshotId);
	if (IsSymlink(backupsRoot) || IsSymlink(kindRoot) || IsSymlink(exactTargetRoot) || IsSymlink(exactSnapDir)) {
		return {BackupError::IntegrityFailed, "Snapshot path must not be a symlink."};
	}

	std::error_code ec;
	if (std::filesystem::is_directory(Win32LongPath(exactSnapDir), ec)) {
		outSnapshotDir = exactSnapDir;
		return {BackupError::Ok, {}};
	}

	ec.clear();
	const std::filesystem::path scanKindRoot = Win32LongPath(kindRoot);
	if (!std::filesystem::is_directory(scanKindRoot, ec)) {
		return {BackupError::SnapshotNotFound, "Snapshot not found."};
	}

	const std::string                  targetLower = AsciiLower(targetName);
	std::vector<std::filesystem::path> candidateTargetDirs;
	for (const auto& entry : std::filesystem::directory_iterator(scanKindRoot, ec)) {
		if (ec) {
			break;
		}
		if (AsciiLower(Utf8FromPath(entry.path().filename())) != targetLower) {
			continue;
		}
		if (IsSymlink(entry.path())) {
			return {BackupError::IntegrityFailed, "Snapshot path must not be a symlink."};
		}
		std::error_code entryEc;
		if (entry.is_directory(entryEc)) {
			candidateTargetDirs.push_back(kindRoot / entry.path().filename());
		}
	}
	std::sort(candidateTargetDirs.begin(), candidateTargetDirs.end());

	for (const std::filesystem::path& targetRoot : candidateTargetDirs) {
		const std::filesystem::path candidate = targetRoot / PathFromUtf8(snapshotId);
		if (IsSymlink(candidate)) {
			return {BackupError::IntegrityFailed, "Snapshot directory must not be a symlink."};
		}
		ec.clear();
		if (std::filesystem::is_directory(Win32LongPath(candidate), ec)) {
			outSnapshotDir = candidate;
			return {BackupError::Ok, {}};
		}
	}
	return {BackupError::SnapshotNotFound, "Snapshot not found."};
}

struct FileFingerprint {
	std::string lowerName;
	uint64_t    sizeBytes = 0;
	std::string blake2bHex;

	bool operator==(const FileFingerprint&) const = default;
	bool operator<(const FileFingerprint& other) const {
		if (lowerName != other.lowerName) {
			return lowerName < other.lowerName;
		}
		if (sizeBytes != other.sizeBytes) {
			return sizeBytes < other.sizeBytes;
		}
		return blake2bHex < other.blake2bHex;
	}
};

bool CollectLiveFingerprints(const std::filesystem::path& saveDir, BackupTargetKind kind, std::string_view targetName,
                             std::vector<FileFingerprint>& out) {
	out.clear();
	const std::string           primaryName = std::string(targetName) + std::string(PrimaryExtension(kind));
	const std::filesystem::path primaryPath = FindLiveFileIgnoreCase(saveDir, primaryName);
	if (primaryPath.empty() || IsSymlink(primaryPath)) {
		return false;
	}
	std::error_code ec;
	if (!std::filesystem::is_regular_file(primaryPath, ec)) {
		return false;
	}

	std::vector<uint8_t> primaryBytes;
	std::string          readErr;
	if (!ReadFileBytes(primaryPath, primaryBytes, readErr)) {
		return false;
	}
	const bool valid = kind == BackupTargetKind::Character
	                       ? ValidateD2sBuffer(primaryBytes.data(), primaryBytes.size())
	                       : ValidateStashStreamBuffer(primaryBytes.data(), primaryBytes.size(), true);
	if (!valid) {
		return false;
	}
	out.push_back(FileFingerprint{
		AsciiLower(primaryName),
		static_cast<uint64_t>(primaryBytes.size()),
		ComputeBlake2bHex(primaryBytes.data(), primaryBytes.size()),
	});

	if (kind == BackupTargetKind::Character) {
		for (std::string_view ext : kCharacterCompanionExts) {
			const std::string           compName = std::string(targetName) + std::string(ext);
			const std::filesystem::path compPath = FindLiveFileIgnoreCase(saveDir, compName);
			if (compPath.empty()) {
				continue;
			}
			if (IsSymlink(compPath)) {
				return false;
			}
			ec.clear();
			if (!std::filesystem::is_regular_file(compPath, ec)) {
				continue;
			}
			std::vector<uint8_t> compBytes;
			std::string          compErr;
			if (!ReadFileBytes(compPath, compBytes, compErr)) {
				return false;
			}
			out.push_back(FileFingerprint{
				AsciiLower(compName),
				static_cast<uint64_t>(compBytes.size()),
				ComputeBlake2bHex(compBytes.data(), compBytes.size()),
			});
		}
	}

	std::sort(out.begin(), out.end());
	return true;
}

std::vector<FileFingerprint> BuildSnapshotFingerprints(const BackupSnapshotInfo& info) {
	std::vector<FileFingerprint> out;
	out.reserve(info.files.size());
	for (const BackupFileEntry& entry : info.files) {
		out.push_back(FileFingerprint{
			AsciiLower(entry.filename),
			entry.sizeBytes,
			entry.blake2bHex,
		});
	}
	std::sort(out.begin(), out.end());
	return out;
}

std::vector<std::string> ListLiveTargetsByExtension(const std::filesystem::path& saveDir, std::string_view extLower) {
	std::vector<std::string> raw;
	std::error_code          ec;
	if (saveDir.empty() || !std::filesystem::is_directory(saveDir, ec)) {
		return raw;
	}

	for (const auto& entry : std::filesystem::directory_iterator(saveDir, ec)) {
		if (ec) {
			break;
		}
		const std::filesystem::path p = entry.path();
		if (IsSymlink(p)) {
			continue;
		}
		std::error_code entryEc;
		if (!entry.is_regular_file(entryEc)) {
			continue;
		}
		if (Utf8FromPath(p.filename()) == BackupManager::kBackupsDirName) {
			continue;
		}
		if (AsciiLower(Utf8FromPath(p.extension())) != extLower) {
			continue;
		}
		const std::string stem = Utf8FromPath(p.stem());
		if (IsSafeTargetName(stem)) {
			raw.push_back(stem);
		}
	}

	std::sort(raw.begin(), raw.end());
	std::vector<std::string>        results;
	std::unordered_set<std::string> seenLower;
	results.reserve(raw.size());
	for (std::string& stem : raw) {
		if (seenLower.insert(AsciiLower(stem)).second) {
			results.push_back(std::move(stem));
		}
	}
	return results;
}

std::vector<std::string> ListTargetsForKind(const BackupManager& mgr, BackupTargetKind kind) {
	std::vector<std::string>        results = ListLiveTargetsByExtension(mgr.SaveDir(), PrimaryExtension(kind));
	std::unordered_set<std::string> seenLower;
	seenLower.reserve(results.size());
	for (const std::string& name : results) {
		seenLower.insert(AsciiLower(name));
	}

	const std::filesystem::path backupsRoot = mgr.BackupsRoot();
	const std::filesystem::path kindRoot    = backupsRoot / KindDirName(kind);
	std::error_code             ec;
	if (!IsSymlink(backupsRoot) && !IsSymlink(kindRoot) && std::filesystem::is_directory(kindRoot, ec)) {
		std::vector<std::string> backupNames;
		for (const auto& entry : std::filesystem::directory_iterator(kindRoot, ec)) {
			if (ec) {
				break;
			}
			std::error_code entryEc;
			if (IsSymlink(entry.path()) || !entry.is_directory(entryEc)) {
				continue;
			}
			const std::string name = Utf8FromPath(entry.path().filename());
			if (IsSafeTargetName(name) && !mgr.ListSnapshots(kind, name).empty()) {
				backupNames.push_back(name);
			}
		}
		std::sort(backupNames.begin(), backupNames.end());
		for (std::string& name : backupNames) {
			if (seenLower.insert(AsciiLower(name)).second) {
				results.push_back(std::move(name));
			}
		}
	}

	std::sort(results.begin(), results.end());
	return results;
}

std::string NormalizePathKey(const std::filesystem::path& path) {
	std::error_code       ec;
	std::filesystem::path normalized = std::filesystem::weakly_canonical(path, ec);
	if (ec) {
		normalized = path.lexically_normal();
	}
	std::string key = Utf8FromPath(normalized);
#ifdef _WIN32
	key = AsciiLower(key);
#endif
	while (key.size() > 1 && (key.back() == '/' || key.back() == '\\')) {
		key.pop_back();
	}
	return key;
}

}

const char* BackupTriggerName(BackupTrigger trigger) noexcept {
	switch (trigger) {
	case BackupTrigger::Auto:
		return "auto";
	case BackupTrigger::Manual:
		return "manual";
	case BackupTrigger::PreRestore:
		return "pre_restore";
	}
	return "manual";
}

bool ParseBackupTrigger(std::string_view text, BackupTrigger& out) noexcept {
	if (text == "auto") {
		out = BackupTrigger::Auto;
		return true;
	}
	if (text == "manual") {
		out = BackupTrigger::Manual;
		return true;
	}
	if (text == "pre_restore") {
		out = BackupTrigger::PreRestore;
		return true;
	}
	return false;
}

const char* BackupTargetKindName(BackupTargetKind kind) noexcept {
	switch (kind) {
	case BackupTargetKind::Character:
		return "character";
	case BackupTargetKind::SharedStash:
		return "shared_stash";
	}
	return "character";
}

bool ParseBackupTargetKind(std::string_view text, BackupTargetKind& out) noexcept {
	if (text == "character") {
		out = BackupTargetKind::Character;
		return true;
	}
	if (text == "shared_stash") {
		out = BackupTargetKind::SharedStash;
		return true;
	}
	return false;
}

uint32_t ComputeD2sChecksum(const uint8_t* data, size_t size) noexcept {
	if (!data || size == 0) {
		return 0;
	}
	uint32_t checksum = 0;
	for (size_t i = 0; i < size; ++i) {
		const uint32_t byteVal = (i >= 0x0C && i < 0x10) ? 0u : static_cast<uint32_t>(data[i]);
		checksum               = ((checksum << 1) | (checksum >> 31)) + byteVal;
	}
	return checksum;
}

bool ValidateD2sBuffer(const uint8_t* data, size_t size) noexcept {
	if (!data || size < kD2sMinSize || size > static_cast<size_t>((std::numeric_limits<uint32_t>::max)())) {
		return false;
	}
	if (ReadLe32(data) != kSaveMagic) {
		return false;
	}
	const uint32_t version = ReadLe32(data + 4);
	if (!((version >= kOldestVersion && version <= kRetailVersion) || IsExtendedVersion(version))) {
		return false;
	}
	if (ReadLe32(data + 8) != static_cast<uint32_t>(size)) {
		return false;
	}
	return ReadLe32(data + 0x0C) == ComputeD2sChecksum(data, size);
}

bool ValidateStashStreamBuffer(const uint8_t* data, size_t size, bool allowExtended) noexcept {
	if (!data || size < kStashHeaderSize) {
		return false;
	}
	if (ReadLe32(data) != kSaveMagic) {
		return false;
	}
	size_t offset = 0;
	while (offset < size) {
		if (size - offset < kStashHeaderSize) {
			return false;
		}
		const uint8_t* page = data + offset;
		if (ReadLe32(page) != kSaveMagic) {
			return false;
		}
		if (ReadLe32(page + 4) > kStashFormatMax) {
			return false;
		}
		const uint32_t version      = ReadLe32(page + 8);
		const bool     validVersion = (version >= kOldestVersion && version <= kRetailVersion) ||
		                              (allowExtended && IsExtendedVersion(version));
		if (!validVersion) {
			return false;
		}
		if (ReadLe32(page + 0x0C) > kStashGoldMax) {
			return false;
		}
		const size_t pageLen = static_cast<size_t>(ReadLe16(page + 0x10));
		if (pageLen < kStashHeaderSize || pageLen > size - offset) {
			return false;
		}
		if (page[kStashKindOffset] > kStashKindMax) {
			return false;
		}
		offset += pageLen;
	}
	return true;
}

std::string ComputeBlake2bHex(const uint8_t* data, size_t size) {
	static constexpr uint8_t kEmptyByte = 0;
	uint8_t                  digest[32] = {};
	crypto_blake2b(digest, sizeof(digest), data ? data : &kEmptyByte, size);

	static constexpr char kHexDigits[] = "0123456789abcdef";
	std::string           hex(64, '0');
	for (size_t i = 0; i < sizeof(digest); ++i) {
		hex[i * 2]     = kHexDigits[(digest[i] >> 4) & 0x0Fu];
		hex[i * 2 + 1] = kHexDigits[digest[i] & 0x0Fu];
	}
	return hex;
}

bool IsSafeTargetName(std::string_view name) noexcept {
	if (name.empty() || name.size() > kMaxTargetNameLen) {
		return false;
	}
	const unsigned char first = static_cast<unsigned char>(name.front());
	const unsigned char last  = static_cast<unsigned char>(name.back());
	if (first == '.' || last == '.' || first <= 0x20 || last <= 0x20) {
		return false;
	}
	if (name.find("..") != std::string_view::npos) {
		return false;
	}
	for (char ch : name) {
		const unsigned char uc = static_cast<unsigned char>(ch);
		if (uc < 0x20 || uc == 0x7F || ch == '/' || ch == '\\' || ch == ':') {
			return false;
		}
	}
	return true;
}

BackupManager::BackupManager(std::filesystem::path saveDir, std::function<bool()> inActiveGameFn)
	: saveDir_(std::move(saveDir)), inActiveGameFn_(std::move(inActiveGameFn)) {}

const std::filesystem::path& BackupManager::SaveDir() const noexcept {
	return saveDir_;
}

std::filesystem::path BackupManager::BackupsRoot() const {
	return saveDir_ / PathFromUtf8(kBackupsDirName);
}

bool BackupManager::InActiveGame() const {
	return inActiveGameFn_ ? inActiveGameFn_() : false;
}

std::vector<std::string> BackupManager::ListCharacters() const {
	return ListTargetsForKind(*this, BackupTargetKind::Character);
}

std::vector<std::string> BackupManager::ListSharedStashes() const {
	return ListTargetsForKind(*this, BackupTargetKind::SharedStash);
}

std::vector<BackupSnapshotInfo> BackupManager::ListSnapshots(BackupTargetKind kind, std::string_view targetName) const {
	std::vector<BackupSnapshotInfo> snapshots;
	if (!IsSafeTargetName(targetName)) {
		return snapshots;
	}
	const std::filesystem::path backupsRoot = BackupsRoot();
	if (IsSymlink(backupsRoot)) {
		return snapshots;
	}

	const std::string                  targetLower = AsciiLower(targetName);
	const std::filesystem::path        kindRoot    = backupsRoot / KindDirName(kind);
	const std::vector<std::filesystem::path> targetDirs = FindMatchingTargetDirs(kindRoot, targetName);
	for (const std::filesystem::path& targetRoot : targetDirs) {
		std::error_code ec;
		for (const auto& entry : std::filesystem::directory_iterator(Win32LongPath(targetRoot), ec)) {
			if (ec) {
				break;
			}
			std::error_code entryEc;
			if (IsSymlink(entry.path()) || !entry.is_directory(entryEc)) {
				continue;
			}
			const std::string dirName = Utf8FromPath(entry.path().filename());
			if (EndsWithIgnoreCase(dirName, ".ol.tmp")) {
				continue;
			}
			const std::filesystem::path snapDir = targetRoot / entry.path().filename();
			BackupSnapshotInfo          info;
			if (ParseManifestFile(snapDir, info).Ok() && info.kind == kind &&
			    AsciiLower(info.targetName) == targetLower) {
				snapshots.push_back(std::move(info));
			}
		}
	}

	std::sort(snapshots.begin(), snapshots.end(),
	          [](const BackupSnapshotInfo& a, const BackupSnapshotInfo& b) { return a.id > b.id; });
	return snapshots;
}

BackupStatus BackupManager::VerifySnapshot(const std::filesystem::path& snapshotDir, BackupSnapshotInfo* outInfo) const {
	return VerifyAndLoadSnapshot(snapshotDir, outInfo, nullptr);
}

BackupStatus BackupManager::CreateBackup(BackupTargetKind kind, std::string_view targetName, BackupTrigger trigger,
                                         const BackupConfig& config, BackupSnapshotInfo* outInfo,
                                         uint32_t* outPrunedCount) const {
	if (outPrunedCount) {
		*outPrunedCount = 0;
	}
	if (!IsSafeTargetName(targetName)) {
		return {BackupError::InvalidTarget, "Invalid backup target name."};
	}

	const std::string           primaryName = std::string(targetName) + std::string(PrimaryExtension(kind));
	const std::filesystem::path primaryPath = FindLiveFileIgnoreCase(saveDir_, primaryName);
	if (primaryPath.empty()) {
		return {BackupError::SourceNotFound, "Source save file not found: " + primaryName};
	}
	if (IsSymlink(primaryPath)) {
		return {BackupError::IntegrityFailed, "Source save file must not be a symlink: " + primaryName};
	}
	std::error_code ec;
	if (!std::filesystem::is_regular_file(primaryPath, ec)) {
		return {BackupError::SourceNotFound, "Source save file not found: " + primaryName};
	}

	struct StagedFile {
		std::string          filename;
		std::vector<uint8_t> bytes;
		std::string          blake2bHex;
	};

	std::vector<StagedFile> stagedFiles;
	{
		std::vector<uint8_t> primaryBytes;
		std::string          readErr;
		if (!ReadFileBytes(primaryPath, primaryBytes, readErr)) {
			return {BackupError::IoError, readErr};
		}

		// Pre-restore snapshots must preserve even a corrupted live save so restore is never blocked.
		if (trigger != BackupTrigger::PreRestore) {
			const bool valid = kind == BackupTargetKind::Character
			                       ? ValidateD2sBuffer(primaryBytes.data(), primaryBytes.size())
			                       : ValidateStashStreamBuffer(primaryBytes.data(), primaryBytes.size(), true);
			if (!valid) {
				return {BackupError::IntegrityFailed, "Source save failed integrity validation: " + primaryName};
			}
		}

		std::string hash = ComputeBlake2bHex(primaryBytes.data(), primaryBytes.size());
		stagedFiles.push_back(StagedFile{primaryName, std::move(primaryBytes), std::move(hash)});
	}

	if (kind == BackupTargetKind::Character) {
		for (std::string_view ext : kCharacterCompanionExts) {
			const std::string           compName = std::string(targetName) + std::string(ext);
			const std::filesystem::path compPath = FindLiveFileIgnoreCase(saveDir_, compName);
			if (compPath.empty()) {
				continue;
			}
			if (IsSymlink(compPath)) {
				return {BackupError::IntegrityFailed, "Source companion file must not be a symlink: " + compName};
			}
			ec.clear();
			if (!std::filesystem::is_regular_file(compPath, ec)) {
				continue;
			}
			std::vector<uint8_t> compBytes;
			std::string          readErr;
			if (!ReadFileBytes(compPath, compBytes, readErr)) {
				return {BackupError::IoError, readErr};
			}
			std::string hash = ComputeBlake2bHex(compBytes.data(), compBytes.size());
			stagedFiles.push_back(StagedFile{compName, std::move(compBytes), std::move(hash)});
		}
	}

	const std::filesystem::path backupsRoot = BackupsRoot();
	const std::filesystem::path kindRoot    = backupsRoot / KindDirName(kind);
	if (IsSymlink(backupsRoot) || IsSymlink(kindRoot)) {
		return {BackupError::IntegrityFailed, "Backup root directory must not be a symlink."};
	}
	std::filesystem::path targetRoot = FindTargetDirIgnoreCase(kindRoot, targetName);
	if (targetRoot.empty()) {
		targetRoot = kindRoot / PathFromUtf8(targetName);
	} else if (IsSymlink(targetRoot)) {
		return {BackupError::IntegrityFailed, "Backup target directory must not be a symlink."};
	}

	ec.clear();
	std::filesystem::create_directories(Win32LongPath(targetRoot), ec);
	if (ec) {
		return {BackupError::IoError, "Failed to create backup directory: " + ec.message()};
	}

	std::string           dirStamp;
	std::string           isoUtc;
	std::string           snapshotId;
	std::filesystem::path stagingDir;
	std::filesystem::path finalDir;

	bool createdStaging = false;
	for (int attempt = 0; attempt < 8; ++attempt) {
		FormatUtcTimestamps(dirStamp, isoUtc);
		std::vector<std::filesystem::path> scanRoots = FindMatchingTargetDirs(kindRoot, targetName);
		if (scanRoots.empty()) {
			scanRoots.push_back(targetRoot);
		}
		snapshotId = AllocateSnapshotId(scanRoots, dirStamp, trigger);
		stagingDir = targetRoot / PathFromUtf8(snapshotId + ".ol.tmp");
		finalDir   = targetRoot / PathFromUtf8(snapshotId);
		ec.clear();
		if (std::filesystem::create_directory(Win32LongPath(stagingDir), ec)) {
			createdStaging = true;
			break;
		}
		if (ec) {
			return {BackupError::IoError, "Failed to create staging directory: " + ec.message()};
		}
	}
	if (!createdStaging) {
		return {BackupError::IoError, "Failed to claim unique staging directory."};
	}

	auto cleanupStaging = [&]() {
		std::error_code rmEc;
		std::filesystem::remove_all(Win32LongPath(stagingDir), rmEc);
	};

	BackupSnapshotInfo info;
	info.id          = snapshotId;
	info.targetName  = std::string(targetName);
	info.kind        = kind;
	info.trigger     = trigger;
	info.createdUtc  = isoUtc;
	info.snapshotDir = finalDir;
	info.files.reserve(stagedFiles.size());

	for (const StagedFile& file : stagedFiles) {
		std::string writeErr;
		if (!WriteFileFlushed(stagingDir / PathFromUtf8(file.filename), file.bytes.data(), file.bytes.size(), writeErr)) {
			cleanupStaging();
			return {BackupError::IoError, writeErr};
		}
		info.totalBytes += file.bytes.size();
		info.files.push_back(BackupFileEntry{file.filename, file.bytes.size(), file.blake2bHex});
	}

	const std::string manifestText = FormatManifestToml(info);
	{
		std::string writeErr;
		if (!WriteFileFlushed(stagingDir / "manifest.toml",
		                      reinterpret_cast<const uint8_t*>(manifestText.data()),
		                      manifestText.size(), writeErr)) {
			cleanupStaging();
			return {BackupError::IoError, writeErr};
		}
	}

	std::filesystem::rename(Win32LongPath(stagingDir), Win32LongPath(finalDir), ec);
	if (ec) {
		cleanupStaging();
		return {BackupError::IoError, "Failed to commit snapshot directory: " + ec.message()};
	}

	uint32_t prunedCount = 0;
	if (trigger == BackupTrigger::Auto) {
		const uint32_t maxKeep  = std::clamp(config.maxBackups, kMinMaxBackups, kMaxMaxBackups);
		auto           all      = ListSnapshots(kind, targetName);
		uint32_t       autoSeen = 0;
		for (const BackupSnapshotInfo& snap : all) {
			if (snap.trigger != BackupTrigger::Auto) {
				continue;
			}
			++autoSeen;
			if (autoSeen > maxKeep && !IsSymlink(snap.snapshotDir)) {
				std::error_code      rmEc;
				const std::uintmax_t removed = std::filesystem::remove_all(Win32LongPath(snap.snapshotDir), rmEc);
				if (!rmEc && removed > 0) {
					++prunedCount;
				}
			}
		}
	}

	if (outPrunedCount) {
		*outPrunedCount = prunedCount;
	}
	if (outInfo) {
		*outInfo = std::move(info);
	}
	return {BackupError::Ok, {}};
}

BackupStatus BackupManager::CreateAutoBackupAll(const BackupConfig& config, AutoBackupReport* outReport) const {
	if (outReport) {
		*outReport = {};
	}
	if (!config.enabled) {
		return {BackupError::Ok, {}};
	}

	AutoBackupReport report;
	BackupStatus     firstError;

	auto processTarget = [&](BackupTargetKind kind, const std::string& name) {
		const auto                snapshots  = ListSnapshots(kind, name);
		const BackupSnapshotInfo* newestAuto = nullptr;
		for (const BackupSnapshotInfo& snap : snapshots) {
			if (snap.trigger == BackupTrigger::Auto) {
				newestAuto = &snap;
				break;
			}
		}

		if (newestAuto) {
			BackupSnapshotInfo verifiedAuto;
			if (VerifySnapshot(newestAuto->snapshotDir, &verifiedAuto).Ok()) {
				std::vector<FileFingerprint> liveFingerprints;
				if (CollectLiveFingerprints(saveDir_, kind, name, liveFingerprints) &&
				    liveFingerprints == BuildSnapshotFingerprints(verifiedAuto)) {
					++report.skippedUnchanged;
					return;
				}
			}
		}

		BackupSnapshotInfo snapInfo;
		uint32_t           pruned = 0;
		BackupStatus       st     = CreateBackup(kind, name, BackupTrigger::Auto, config, &snapInfo, &pruned);
		if (st.Ok()) {
			if (kind == BackupTargetKind::Character) {
				++report.charactersBackedUp;
			} else {
				++report.sharedStashesBackedUp;
			}
			report.snapshotsPruned += pruned;
			report.totalBytes += snapInfo.totalBytes;
		} else {
			++report.targetsFailed;
			if (firstError.Ok()) {
				firstError = std::move(st);
			}
		}
	};

	for (const std::string& name : ListLiveTargetsByExtension(saveDir_, ".d2s")) {
		processTarget(BackupTargetKind::Character, name);
	}

	if (config.includeSharedStashes) {
		for (const std::string& name : ListLiveTargetsByExtension(saveDir_, ".d2i")) {
			processTarget(BackupTargetKind::SharedStash, name);
		}
	}

	if (outReport) {
		*outReport = report;
	}
	return firstError;
}

BackupStatus BackupManager::RestoreSnapshot(BackupTargetKind kind, std::string_view targetName,
                                            std::string_view snapshotId, const BackupConfig& config,
                                            BackupSnapshotInfo* outPreRestore) const {
	if (InActiveGame()) {
		return {BackupError::InActiveGame, "Cannot restore backup while in an active game."};
	}
	if (!IsSafeTargetName(targetName) || !IsSafeTargetName(snapshotId)) {
		return {BackupError::InvalidTarget, "Invalid target or snapshot identifier."};
	}

	std::filesystem::path snapshotDir;
	BackupStatus          resolveStatus = ResolveSnapshotDir(BackupsRoot(), kind, targetName, snapshotId, snapshotDir);
	if (!resolveStatus.Ok()) {
		return resolveStatus;
	}

	BackupSnapshotInfo                                        verifiedInfo;
	std::vector<std::pair<std::string, std::vector<uint8_t>>> restorePayloads;
	BackupStatus verifyStatus = VerifyAndLoadSnapshot(snapshotDir, &verifiedInfo, &restorePayloads);
	if (!verifyStatus.Ok()) {
		return verifyStatus;
	}
	if (verifiedInfo.kind != kind || AsciiLower(verifiedInfo.targetName) != AsciiLower(targetName)) {
		return {BackupError::InvalidManifest, "Snapshot manifest target does not match requested target."};
	}

	const std::string           primaryName = std::string(targetName) + std::string(PrimaryExtension(kind));
	const std::filesystem::path primaryPath = FindLiveFileIgnoreCase(saveDir_, primaryName);
	if (!primaryPath.empty() && IsSymlink(primaryPath)) {
		return {BackupError::IntegrityFailed, "Live save file must not be a symlink: " + primaryName};
	}

	struct PriorFileState {
		std::filesystem::path path;
		std::string           filename;
		bool                  existed = false;
		std::vector<uint8_t>  bytes;
	};

	std::vector<PriorFileState> priorStates;
	std::vector<PriorFileState> filesToRemove;
	priorStates.reserve(restorePayloads.size());

	auto captureVariantForRemoval = [&](const std::filesystem::path& entryPath, const std::string& entryName,
	                                    const std::filesystem::path* existingSamePath) -> BackupStatus {
		std::error_code                    varEc;
		const std::filesystem::file_status varSt = std::filesystem::symlink_status(entryPath, varEc);
		if (varEc && varSt.type() != std::filesystem::file_type::not_found) {
			return {BackupError::IoError,
			        "Failed to inspect live save destination " + entryName + ": " + varEc.message()};
		}
		if (std::filesystem::is_symlink(varSt)) {
			return {BackupError::IntegrityFailed, "Live save destination must not be a symlink: " + entryName};
		}
		if (!std::filesystem::exists(varSt)) {
			return {BackupError::Ok, {}};
		}
		if (existingSamePath) {
			std::error_code eqEc;
			const bool      sameFile = std::filesystem::equivalent(*existingSamePath, entryPath, eqEc);
			if (eqEc) {
				return {BackupError::IoError,
				        "Failed to compare live save destination " + entryName + ": " + eqEc.message()};
			}
			if (sameFile) {
				return {BackupError::Ok, {}};
			}
		}
		if (std::filesystem::is_regular_file(varSt)) {
			PriorFileState variantPrior;
			variantPrior.path     = entryPath;
			variantPrior.filename = entryName;
			variantPrior.existed  = true;
			std::string readErr;
			if (!ReadFileBytes(entryPath, variantPrior.bytes, readErr)) {
				return {BackupError::IoError, "Failed to capture prior state for " + entryName + ": " + readErr};
			}
			filesToRemove.push_back(std::move(variantPrior));
		} else {
			return {BackupError::IoError, "Live save destination is not a regular file: " + entryName};
		}
		return {BackupError::Ok, {}};
	};

	auto captureOtherCaseVariants = [&](std::string_view expectedName,
	                                    const std::filesystem::path* existingSamePath) -> BackupStatus {
		std::error_code dirEc;
		if (saveDir_.empty() || !std::filesystem::is_directory(saveDir_, dirEc)) {
			return {BackupError::Ok, {}};
		}
		const std::string                                expectedLower = AsciiLower(expectedName);
		std::vector<std::pair<std::string, std::filesystem::path>> variants;
		for (const auto& entry : std::filesystem::directory_iterator(saveDir_, dirEc)) {
			if (dirEc) {
				break;
			}
			const std::string entryName = Utf8FromPath(entry.path().filename());
			if (entryName == kBackupsDirName || entryName == expectedName ||
			    AsciiLower(entryName) != expectedLower) {
				continue;
			}
			variants.emplace_back(entryName, entry.path());
		}
		std::sort(variants.begin(), variants.end(),
		          [](const auto& a, const auto& b) { return a.first < b.first; });
		for (const auto& [entryName, entryPath] : variants) {
			BackupStatus varSt = captureVariantForRemoval(entryPath, entryName, existingSamePath);
			if (!varSt.Ok()) {
				return varSt;
			}
		}
		return {BackupError::Ok, {}};
	};

	const std::string staleD2rlName      = std::string(targetName) + ".d2rl";
	const std::string staleD2rlNameLower = AsciiLower(staleD2rlName);
	bool              snapshotHasD2rl    = false;

	for (const auto& [filename, bytes] : restorePayloads) {
		(void)bytes;
		if (AsciiLower(filename) == staleD2rlNameLower) {
			snapshotHasD2rl = true;
		}
		const std::filesystem::path        destPath = saveDir_ / PathFromUtf8(filename);
		std::error_code                    stEc;
		const std::filesystem::file_status st = std::filesystem::symlink_status(destPath, stEc);
		if (stEc && st.type() != std::filesystem::file_type::not_found) {
			return {BackupError::IoError, "Failed to inspect live save destination " + filename + ": " + stEc.message()};
		}
		if (std::filesystem::is_symlink(st)) {
			return {BackupError::IntegrityFailed, "Live save destination must not be a symlink: " + filename};
		}

		PriorFileState prior;
		prior.path     = destPath;
		prior.filename = filename;
		if (std::filesystem::is_regular_file(st)) {
			prior.existed = true;
			std::string readErr;
			if (!ReadFileBytes(destPath, prior.bytes, readErr)) {
				return {BackupError::IoError, "Failed to capture prior state for " + filename + ": " + readErr};
			}
		} else if (std::filesystem::exists(st)) {
			return {BackupError::IoError, "Live save destination is not a regular file: " + filename};
		}
		const bool destExisted = prior.existed;
		priorStates.push_back(std::move(prior));

		BackupStatus varSt = captureOtherCaseVariants(filename, destExisted ? &destPath : nullptr);
		if (!varSt.Ok()) {
			return varSt;
		}
	}

	if (kind == BackupTargetKind::Character && !snapshotHasD2rl) {
		const std::filesystem::path staleD2rlPath = FindLiveFileIgnoreCase(saveDir_, staleD2rlName);
		if (!staleD2rlPath.empty()) {
			const std::string staleName   = Utf8FromPath(staleD2rlPath.filename());
			const size_t      beforeStale = filesToRemove.size();
			BackupStatus      staleSt     = captureVariantForRemoval(staleD2rlPath, staleName, nullptr);
			if (!staleSt.Ok()) {
				return staleSt;
			}
			const std::filesystem::path* capturedStalePath =
				filesToRemove.size() > beforeStale ? &staleD2rlPath : nullptr;
			BackupStatus extraSt = captureOtherCaseVariants(staleName, capturedStalePath);
			if (!extraSt.Ok()) {
				return extraSt;
			}
		}
	}

	std::error_code ec;
	if (!primaryPath.empty() && std::filesystem::is_regular_file(primaryPath, ec)) {
		BackupStatus preStatus = CreateBackup(kind, targetName, BackupTrigger::PreRestore, config, outPreRestore);
		if (!preStatus.Ok()) {
			return preStatus;
		}
	}

	ec.clear();
	std::filesystem::create_directories(saveDir_, ec);
	if (ec) {
		return {BackupError::IoError, "Failed to ensure save directory exists: " + ec.message()};
	}

	auto rollbackApplied = [&](size_t appliedCount, size_t removedCount, std::string_view failureDetail) -> BackupStatus {
		std::vector<std::string> rollbackErrors;
		for (size_t r = appliedCount; r > 0; --r) {
			const PriorFileState& prior = priorStates[r - 1];
			if (prior.existed) {
				std::string rbErr;
				if (!WriteRestoreFile(prior.path, prior.bytes.data(), prior.bytes.size(), true, rbErr)) {
					rollbackErrors.push_back(prior.filename + ": " + rbErr);
				}
			} else {
				std::error_code rmEc;
				std::filesystem::remove(prior.path, rmEc);
				if (rmEc) {
					rollbackErrors.push_back(prior.filename + ": " + rmEc.message());
				}
			}
		}
		for (size_t r = removedCount; r > 0; --r) {
			const PriorFileState& removed = filesToRemove[r - 1];
			std::string           rbErr;
			if (!WriteRestoreFile(removed.path, removed.bytes.data(), removed.bytes.size(), true, rbErr)) {
				rollbackErrors.push_back(removed.filename + ": " + rbErr);
			}
		}

		const size_t       totalRolledBack = appliedCount + removedCount;
		std::ostringstream msg;
		msg << failureDetail;
		if (rollbackErrors.empty()) {
			msg << " (rolled back " << totalRolledBack << " written file(s))";
		} else {
			msg << " (rollback failed for " << rollbackErrors.size() << " of " << totalRolledBack << " file(s): ";
			for (size_t e = 0; e < rollbackErrors.size(); ++e) {
				if (e > 0) {
					msg << "; ";
				}
				msg << rollbackErrors[e];
			}
			msg << ")";
		}
		return {BackupError::IoError, msg.str()};
	};

	size_t appliedCount = 0;
	for (size_t i = 0; i < restorePayloads.size(); ++i) {
		const auto& [filename, bytes] = restorePayloads[i];
		std::string writeErr;
		if (WriteRestoreFile(priorStates[i].path, bytes.data(), bytes.size(), false, writeErr)) {
			++appliedCount;
			continue;
		}
		return rollbackApplied(appliedCount, 0, "Failed to restore " + filename + ": " + writeErr);
	}

	size_t removedCount = 0;
	for (const PriorFileState& stale : filesToRemove) {
		std::error_code rmEc;
		std::filesystem::remove(stale.path, rmEc);
		if (rmEc) {
			return rollbackApplied(appliedCount, removedCount,
			                       "Failed to remove " + stale.filename + ": " + rmEc.message());
		}
		++removedCount;
	}

	return {BackupError::Ok, {}};
}

BackupStatus BackupManager::DeleteSnapshot(BackupTargetKind kind, std::string_view targetName,
                                           std::string_view snapshotId) const {
	if (!IsSafeTargetName(targetName) || !IsSafeTargetName(snapshotId)) {
		return {BackupError::InvalidTarget, "Invalid target or snapshot identifier."};
	}

	std::filesystem::path snapshotDir;
	BackupStatus          resolveStatus = ResolveSnapshotDir(BackupsRoot(), kind, targetName, snapshotId, snapshotDir);
	if (!resolveStatus.Ok()) {
		return resolveStatus;
	}

	std::error_code ec;
	std::filesystem::remove_all(Win32LongPath(snapshotDir), ec);
	if (ec) {
		return {BackupError::IoError, "Failed to delete snapshot: " + ec.message()};
	}
	return {BackupError::Ok, {}};
}

std::vector<BackupProfile> BackupManager::DiscoverProfiles(const std::filesystem::path& savedGamesRoot,
                                                           const std::filesystem::path& activeSaveDir) {
	std::vector<BackupProfile> profiles;
	std::set<std::string>      seenKeys;
	std::error_code            ec;

	const std::string rootKey = savedGamesRoot.empty() ? std::string{} : NormalizePathKey(savedGamesRoot);

	if (!activeSaveDir.empty()) {
		const std::string activeKey = NormalizePathKey(activeSaveDir);
		seenKeys.insert(activeKey);

		std::string label;
		if (!rootKey.empty() && activeKey == rootKey) {
			label = "Vanilla";
		} else {
			label = Utf8FromPath(activeSaveDir.filename());
			if (label.empty()) {
				label = "Active";
			}
		}
		profiles.push_back(BackupProfile{std::move(label), activeSaveDir, true});
	}

	if (!savedGamesRoot.empty() && std::filesystem::is_directory(savedGamesRoot, ec)) {
		if (seenKeys.insert(rootKey).second) {
			profiles.push_back(BackupProfile{"Vanilla", savedGamesRoot, false});
		}

		const std::filesystem::path modsDir = savedGamesRoot / "mods";
		if (std::filesystem::is_directory(modsDir, ec)) {
			std::vector<std::filesystem::path> modDirs;
			for (const auto& entry : std::filesystem::directory_iterator(modsDir, ec)) {
				if (ec) {
					break;
				}
				std::error_code entryEc;
				if (IsSymlink(entry.path()) || !entry.is_directory(entryEc)) {
					continue;
				}
				const std::string name = Utf8FromPath(entry.path().filename());
				if (name.empty() || name == kBackupsDirName) {
					continue;
				}
				modDirs.push_back(entry.path());
			}
			std::sort(modDirs.begin(), modDirs.end(), [](const std::filesystem::path& a, const std::filesystem::path& b) {
				return Utf8FromPath(a.filename()) < Utf8FromPath(b.filename());
			});
			for (const std::filesystem::path& modDir : modDirs) {
				const std::string modKey = NormalizePathKey(modDir);
				if (seenKeys.insert(modKey).second) {
					profiles.push_back(BackupProfile{Utf8FromPath(modDir.filename()), modDir, false});
				}
			}
		}
	}

	return profiles;
}

namespace detail {

void SetRestoreWriteHookForTesting(RestoreWriteHook hook) {
	std::lock_guard<std::mutex> lock(gRestoreWriteHookMutex);
	gRestoreWriteHook = std::move(hook);
}

}

}
