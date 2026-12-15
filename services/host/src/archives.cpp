// Plugin archives [SP-05]: discovery, approval and store-only ZIP extraction.
// Host-neutral C++ (no platform headers) so the contract tests also build on Linux.

#include <openloader/runtime/archives.h>
#include <openloader/core/approval.h>
#include <openloader/core/file_hash.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>

namespace openloader::runtime {

namespace {

constexpr uint32_t kLocalHeaderSig = 0x04034b50;
constexpr uint32_t kCentralDirSig = 0x02014b50;
constexpr uint32_t kEndOfCentralDirSig = 0x06054b50;
constexpr size_t kLocalHeaderSize = 30;
constexpr size_t kCentralHeaderSize = 46;
constexpr size_t kEndOfCentralDirSize = 22;
constexpr size_t kMaxCommentSize = 0xFFFF;

constexpr uint16_t kCompStore = 0;
constexpr uint16_t kFlagEncrypted = 0x0001;
constexpr uint16_t kFlagDataDescriptor = 0x0008;
constexpr uint16_t kFlagStrongEncryption = 0x0040;

constexpr uint32_t kUnixFileTypeMask = 0170000;
constexpr uint32_t kUnixSymlink = 0120000;
constexpr uint32_t kWindowsReparsePoint = 0x0400;

constexpr uint64_t kMaxEntrySize = 64u * 1024 * 1024;
constexpr uint64_t kMaxTotalSize = 256u * 1024 * 1024;
// Store-only data plus generous room for headers; anything larger cannot pass validation.
constexpr uint64_t kMaxArchiveFileSize = kMaxTotalSize + 64u * 1024 * 1024;

uint16_t Le16(const unsigned char* p) {
	return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

uint32_t Le32(const unsigned char* p) {
	return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8)
	       | (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

struct CentralEntry {
	std::string name;
	uint16_t flags = 0;
	uint16_t compression = 0;
	uint32_t compressedSize = 0;
	uint32_t uncompressedSize = 0;
	uint32_t externalAttributes = 0;
	uint32_t localHeaderOffset = 0;
};

bool ReadAt(std::ifstream& in, uint64_t offset, void* buffer, size_t size) {
	in.clear();
	in.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
	if (!in) return false;
	in.read(static_cast<char*>(buffer), static_cast<std::streamsize>(size));
	return static_cast<size_t>(in.gcount()) == size;
}

bool HasPathTraversal(const std::string& name) {
	if (name.empty() || name[0] == '/' || name[0] == '\\') return true;
	if (name.find("..") != std::string::npos) return true;
	if (name.find(':') != std::string::npos) return true;
	return false;
}

bool IsDirectoryName(const std::string& name) {
	return !name.empty() && (name.back() == '/' || name.back() == '\\');
}

bool IsSymlink(uint32_t externalAttributes) {
	const uint32_t unixMode = externalAttributes >> 16;
	if ((unixMode & kUnixFileTypeMask) == kUnixSymlink) return true;
	return (externalAttributes & kWindowsReparsePoint) != 0;
}

// The plugin id comes from the archive file name and names a directory that is wiped and
// recreated, so it must be a single plain path component.
bool IsSafePluginId(const std::string& id) {
	// A leading dot also keeps ids clear of the ".staging" directory.
	if (id.empty() || id[0] == '.') return false;
	return id.find_first_of("/\\:") == std::string::npos && id.find('\0') == std::string::npos;
}

bool ReadCentralDirectory(std::ifstream& in, uint64_t fileSize, std::vector<CentralEntry>& entries,
                          std::string& error) {
	if (fileSize < kEndOfCentralDirSize) {
		error = "file too small to be a ZIP archive";
		return false;
	}
	const uint64_t tailSize = std::min<uint64_t>(fileSize, kEndOfCentralDirSize + kMaxCommentSize);
	std::vector<unsigned char> tail(static_cast<size_t>(tailSize));
	if (!ReadAt(in, fileSize - tailSize, tail.data(), tail.size())) {
		error = "cannot read ZIP end of central directory";
		return false;
	}
	size_t eocd = SIZE_MAX;
	for (size_t i = tail.size() - kEndOfCentralDirSize + 1; i-- > 0;) {
		if (Le32(&tail[i]) == kEndOfCentralDirSig) {
			eocd = i;
			break;
		}
	}
	if (eocd == SIZE_MAX) {
		error = "ZIP end of central directory not found";
		return false;
	}
	const unsigned char* e = &tail[eocd];
	const uint16_t diskNumber = Le16(e + 4);
	const uint16_t cdDisk = Le16(e + 6);
	const uint16_t entriesOnDisk = Le16(e + 8);
	const uint16_t totalEntries = Le16(e + 10);
	const uint32_t cdSize = Le32(e + 12);
	const uint32_t cdOffset = Le32(e + 16);
	if (diskNumber != 0 || cdDisk != 0 || entriesOnDisk != totalEntries) {
		error = "multi-volume ZIP archives are not supported";
		return false;
	}
	if (totalEntries == 0xFFFF || cdSize == 0xFFFFFFFFu || cdOffset == 0xFFFFFFFFu) {
		error = "ZIP64 archives are not supported";
		return false;
	}
	if (static_cast<uint64_t>(cdOffset) + cdSize > fileSize) {
		error = "ZIP central directory out of range";
		return false;
	}

	std::vector<unsigned char> cd(cdSize);
	if (cdSize > 0 && !ReadAt(in, cdOffset, cd.data(), cd.size())) {
		error = "cannot read ZIP central directory";
		return false;
	}
	size_t pos = 0;
	for (uint32_t i = 0; i < totalEntries; ++i) {
		if (cd.size() - pos < kCentralHeaderSize || Le32(&cd[pos]) != kCentralDirSig) {
			error = "invalid ZIP central directory header";
			return false;
		}
		const unsigned char* h = &cd[pos];
		CentralEntry entry;
		entry.flags = Le16(h + 8);
		entry.compression = Le16(h + 10);
		entry.compressedSize = Le32(h + 20);
		entry.uncompressedSize = Le32(h + 24);
		const uint16_t nameLength = Le16(h + 28);
		const uint16_t extraLength = Le16(h + 30);
		const uint16_t commentLength = Le16(h + 32);
		entry.externalAttributes = Le32(h + 38);
		entry.localHeaderOffset = Le32(h + 42);
		const size_t recordSize = kCentralHeaderSize + nameLength + extraLength + commentLength;
		if (cd.size() - pos < recordSize) {
			error = "truncated ZIP central directory entry";
			return false;
		}
		entry.name.assign(reinterpret_cast<const char*>(h + kCentralHeaderSize), nameLength);
		entries.push_back(std::move(entry));
		pos += recordSize;
	}
	return true;
}

// Every check runs before anything is written, so a rejected archive leaves no files behind.
bool ValidateEntries(const std::vector<CentralEntry>& entries, uint64_t fileSize, std::string& error) {
	uint64_t total = 0;
	for (const auto& entry : entries) {
		const std::string& name = entry.name;
		if (name.find('\0') != std::string::npos) {
			error = "NUL byte in archive entry name";
			return false;
		}
		if (HasPathTraversal(name)) {
			error = "path traversal in archive entry: " + name;
			return false;
		}
		if ((entry.flags & (kFlagEncrypted | kFlagStrongEncryption)) != 0) {
			error = "encrypted archive entry: " + name;
			return false;
		}
		if ((entry.flags & kFlagDataDescriptor) != 0) {
			error = "archive entry uses a data descriptor: " + name;
			return false;
		}
		if (IsSymlink(entry.externalAttributes)) {
			error = "symbolic link in archive: " + name;
			return false;
		}
		if (entry.compression != kCompStore) {
			error = "unsupported compression method " + std::to_string(entry.compression) + " for " + name;
			return false;
		}
		if (entry.compressedSize != entry.uncompressedSize) {
			error = "stored entry sizes disagree: " + name;
			return false;
		}
		if (entry.uncompressedSize > kMaxEntrySize) {
			error = "entry too large: " + name;
			return false;
		}
		if (IsDirectoryName(name) && entry.uncompressedSize != 0) {
			error = "directory entry with data: " + name;
			return false;
		}
		total += entry.uncompressedSize;
		if (total > kMaxTotalSize) {
			error = "total extracted size exceeds 256 MiB";
			return false;
		}
	}
	for (const auto& entry : entries) {
		if (static_cast<uint64_t>(entry.localHeaderOffset) + kLocalHeaderSize + entry.compressedSize > fileSize) {
			error = "archive entry out of range: " + entry.name;
			return false;
		}
	}
	return true;
}

bool ExtractEntry(std::ifstream& in, uint64_t fileSize, const CentralEntry& entry,
                  const std::filesystem::path& mountDir, std::string& error) {
	std::array<unsigned char, kLocalHeaderSize> local {};
	if (!ReadAt(in, entry.localHeaderOffset, local.data(), local.size())
	    || Le32(local.data()) != kLocalHeaderSig) {
		error = "invalid ZIP local header: " + entry.name;
		return false;
	}
	const uint16_t flags = Le16(&local[6]);
	const uint16_t compression = Le16(&local[8]);
	const uint32_t compressedSize = Le32(&local[18]);
	const uint32_t uncompressedSize = Le32(&local[22]);
	const uint16_t nameLength = Le16(&local[26]);
	const uint16_t extraLength = Le16(&local[28]);
	// The local header must describe the same entry the central directory validated.
	if (flags != entry.flags || compression != entry.compression || compressedSize != entry.compressedSize
	    || uncompressedSize != entry.uncompressedSize || nameLength != entry.name.size()) {
		error = "local header disagrees with central directory: " + entry.name;
		return false;
	}
	std::string localName(nameLength, '\0');
	if (!ReadAt(in, uint64_t {entry.localHeaderOffset} + kLocalHeaderSize, localName.data(), nameLength)
	    || localName != entry.name) {
		error = "local header name disagrees with central directory: " + entry.name;
		return false;
	}
	const uint64_t dataOffset = uint64_t {entry.localHeaderOffset} + kLocalHeaderSize + nameLength + extraLength;
	if (dataOffset + entry.compressedSize > fileSize) {
		error = "truncated archive entry: " + entry.name;
		return false;
	}

	std::error_code ec;
	if (IsDirectoryName(entry.name)) {
		std::filesystem::create_directories(mountDir / entry.name, ec);
		if (ec) {
			error = "cannot create directory: " + entry.name;
			return false;
		}
		return true;
	}

	const auto outPath = mountDir / entry.name;
	std::filesystem::create_directories(outPath.parent_path(), ec);
	if (ec) {
		error = "cannot create directory for: " + entry.name;
		return false;
	}
	std::ofstream out(outPath, std::ios::binary | std::ios::trunc);
	if (!out) {
		error = "cannot create file: " + entry.name;
		return false;
	}
	in.clear();
	in.seekg(static_cast<std::streamoff>(dataOffset), std::ios::beg);
	uint32_t remaining = entry.compressedSize;
	char buf[8192];
	while (remaining > 0) {
		const auto chunk = std::min(remaining, static_cast<uint32_t>(sizeof(buf)));
		in.read(buf, chunk);
		if (static_cast<uint32_t>(in.gcount()) != chunk) {
			error = "truncated archive entry: " + entry.name;
			return false;
		}
		out.write(buf, chunk);
		if (!out) {
			error = "cannot write file: " + entry.name;
			return false;
		}
		remaining -= chunk;
	}
	return true;
}

void Log(core::LogSink* log, core::LogLevel level, const std::string& line) {
	if (log != nullptr) log->Write(level, line);
}

// Wine 9 lacks CopyFile2 (used by MSVC std::filesystem::copy_file); copy through binary streams.
bool CopyFileBytes(const std::filesystem::path& from, const std::filesystem::path& to, uint64_t maxBytes) {
	std::error_code ec;
	if (std::filesystem::equivalent(from, to, ec) && !ec) return false;
	std::ifstream in(from, std::ios::binary);
	if (!in) return false;
	std::ofstream out(to, std::ios::binary | std::ios::trunc);
	if (!out) return false;
	std::array<char, 16384> buf {};
	uint64_t total = 0;
	while (in) {
		in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
		const auto n = in.gcount();
		if (n > 0) {
			const auto count = static_cast<uint64_t>(n);
			if (count > maxBytes - total) {
				out.close();
				std::filesystem::remove(to, ec);
				return false;
			}
			out.write(buf.data(), n);
			if (!out) {
				out.close();
				std::filesystem::remove(to, ec);
				return false;
			}
			total += count;
		}
	}
	if (!in.eof() || in.bad() || !out.flush()) {
		out.close();
		std::filesystem::remove(to, ec);
		return false;
	}
	return true;
}

} // namespace

bool ExtractArchive(const std::filesystem::path& archivePath,
                    const std::filesystem::path& mountDir,
                    std::string& error) {
	std::error_code ec;
	const auto fileSize = std::filesystem::file_size(archivePath, ec);
	if (ec) {
		error = "cannot stat archive";
		return false;
	}
	std::ifstream in(archivePath, std::ios::binary);
	if (!in) {
		error = "cannot open archive";
		return false;
	}

	std::vector<CentralEntry> entries;
	if (!ReadCentralDirectory(in, fileSize, entries, error)) return false;
	if (!ValidateEntries(entries, fileSize, error)) return false;

	// Each attach starts fresh: nothing from an earlier session survives in the mount directory.
	std::filesystem::remove_all(mountDir, ec);
	if (ec) {
		error = "cannot clear mount directory";
		return false;
	}
	std::filesystem::create_directories(mountDir, ec);
	if (ec) {
		error = "cannot create mount directory";
		return false;
	}

	for (const auto& entry : entries) {
		if (!ExtractEntry(in, fileSize, entry, mountDir, error)) {
			CleanupMountDir(mountDir);
			return false;
		}
	}
	return true;
}

ArchiveDiscoveryResult DiscoverArchives(const std::filesystem::path& pluginDir,
                                        const std::filesystem::path& sessionDir,
                                        const std::filesystem::path& approvalPath,
                                        core::LogSink* log) {
	ArchiveDiscoveryResult result;
	std::error_code ec;
	if (!std::filesystem::exists(pluginDir, ec)) return result;

	// An empty approval path means no approval file: the open-by-default policy applies.
	core::ApprovalFile approval;
	approval.parsed = true;
	if (!approvalPath.empty()) {
		approval = core::LoadApprovalFile(approvalPath);
		if (approval.present && !approval.parsed) {
			Log(log, core::LogLevel::Error, "OL-HOST [APPROVAL-PARSE-ERROR] " + approval.error);
		}
	}

	std::vector<std::filesystem::path> zips;
	for (const auto& entry : std::filesystem::directory_iterator(pluginDir, ec)) {
		if (!entry.is_regular_file()) continue;
		const auto ext = entry.path().extension().string();
		if (ext == ".zip" || ext == ".ZIP") {
			zips.push_back(entry.path());
		}
	}
	std::sort(zips.begin(), zips.end());

	for (const auto& zip : zips) {
		const std::string fileName = zip.filename().string();
		const std::string pluginId = zip.stem().string();
		if (!IsSafePluginId(pluginId)) {
			result.errors.push_back(fileName + ": archive name is not a valid plugin id");
			continue;
		}

		// Hash and extract the same bytes: work from a private copy so the archive cannot be
		// swapped between the approval check and extraction.
		const auto archiveSize = std::filesystem::file_size(zip, ec);
		if (ec || archiveSize > kMaxArchiveFileSize) {
			result.errors.push_back(fileName + ": archive missing or larger than the size cap");
			continue;
		}
		const auto stagingDir = sessionDir / ".staging";
		const auto staged = stagingDir / fileName;
		std::filesystem::create_directories(stagingDir, ec);
		if (ec || !CopyFileBytes(zip, staged, kMaxArchiveFileSize)) {
			result.errors.push_back(fileName + ": cannot stage archive");
			continue;
		}
		struct StagedCopy {
			std::filesystem::path path;
			~StagedCopy() {
				std::error_code removeEc;
				std::filesystem::remove(path, removeEc);
			}
		} stagedCopy {staged};

		const auto hash = core::Sha256OfFile(staged);
		if (!hash) {
			result.errors.push_back("could not hash " + fileName);
			continue;
		}
		Log(log, core::LogLevel::Info, "OL-HOST [PLUGIN-HASH] plugin=" + pluginId + " sha256=" + *hash);
		if (!core::IsApproved(approval, *hash)) {
			Log(log, core::LogLevel::Warn,
			    "OL-HOST [ARCHIVE-NOT-APPROVED] plugin=" + pluginId + " sha256=" + *hash);
			result.skipped.push_back(fileName);
			continue;
		}

		const auto mountPath = sessionDir / pluginId;
		std::string extractError;
		if (!ExtractArchive(staged, mountPath, extractError)) {
			result.errors.push_back(fileName + ": " + extractError);
			continue;
		}

		std::filesystem::path dllPath;
		for (const auto& e : std::filesystem::directory_iterator(mountPath, ec)) {
			if (!e.is_regular_file()) continue;
			const auto dllExt = e.path().extension().string();
			if (dllExt == ".dll" || dllExt == ".DLL") {
				dllPath = e.path();
				break;
			}
		}
		if (dllPath.empty()) {
			CleanupMountDir(mountPath);
			result.errors.push_back(fileName + ": no DLL at archive root");
			continue;
		}

		ArchiveEntry entry;
		entry.archivePath = zip;
		entry.pluginId = pluginId;
		entry.sha256 = *hash;
		entry.mountDir = mountPath;
		entry.pluginDll = dllPath;
		result.archives.push_back(std::move(entry));
	}
	std::filesystem::remove(sessionDir / ".staging", ec);
	return result;
}

void CleanupMountDir(const std::filesystem::path& mountDir) {
	std::error_code ec;
	std::filesystem::remove_all(mountDir, ec);
}

} // namespace openloader::runtime
