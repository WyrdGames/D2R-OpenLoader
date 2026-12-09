#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <openloader/runtime/archives.h>
#include <openloader/core/file_hash.h>

#include <algorithm>
#include <cstring>
#include <fstream>

namespace openloader::runtime {

namespace {

struct LocalHeader {
	uint32_t signature;
	uint16_t versionNeeded;
	uint16_t flags;
	uint16_t compression;
	uint16_t modTime;
	uint16_t modDate;
	uint32_t crc32;
	uint32_t compressedSize;
	uint32_t uncompressedSize;
	uint16_t nameLength;
	uint16_t extraLength;
};
static_assert(sizeof(LocalHeader) == 30);

constexpr uint32_t kLocalHeaderSig = 0x04034b50;
constexpr uint32_t kCentralDirSig = 0x02014b50;
constexpr uint16_t kCompStore = 0;
constexpr uint64_t kMaxEntrySize = 64u * 1024 * 1024;
constexpr uint64_t kMaxTotalSize = 256u * 1024 * 1024;

bool HasPathTraversal(const std::string& name) {
	if (name.empty() || name[0] == '/' || name[0] == '\\') return true;
	if (name.find("..") != std::string::npos) return true;
	if (name.find(':') != std::string::npos) return true;
	return false;
}

bool IsDllAtRoot(const std::string& name) {
	if (name.find('/') != std::string::npos || name.find('\\') != std::string::npos) return false;
	if (name.size() < 5) return false;
	const std::string ext = name.substr(name.size() - 4);
	return ext == ".dll" || ext == ".DLL";
}

} // namespace

bool ExtractArchive(const std::filesystem::path& archivePath,
                    const std::filesystem::path& mountDir,
                    std::string& error) {
	std::ifstream in(archivePath, std::ios::binary);
	if (!in) {
		error = "cannot open archive";
		return false;
	}

	std::error_code ec;
	std::filesystem::create_directories(mountDir, ec);
	if (ec) {
		error = "cannot create mount directory";
		return false;
	}

	uint64_t totalExtracted = 0;
	LocalHeader hdr {};
	while (in.read(reinterpret_cast<char*>(&hdr), sizeof(hdr))) {
		if (hdr.signature == kCentralDirSig) break;
		if (hdr.signature != kLocalHeaderSig) {
			error = "invalid ZIP local header";
			return false;
		}
		std::string name(hdr.nameLength, '\0');
		in.read(name.data(), hdr.nameLength);
		in.seekg(hdr.extraLength, std::ios::cur);

		if (HasPathTraversal(name)) {
			error = "path traversal in archive entry: " + name;
			return false;
		}
		if (hdr.compression != kCompStore) {
			error = "unsupported compression method " + std::to_string(hdr.compression) + " for " + name;
			return false;
		}
		if (hdr.uncompressedSize > kMaxEntrySize) {
			error = "entry too large: " + name;
			return false;
		}
		totalExtracted += hdr.uncompressedSize;
		if (totalExtracted > kMaxTotalSize) {
			error = "total extracted size exceeds 256 MiB";
			return false;
		}

		if (!name.empty() && (name.back() == '/' || name.back() == '\\')) {
			std::filesystem::create_directories(mountDir / name, ec);
			continue;
		}

		const auto outPath = mountDir / name;
		std::filesystem::create_directories(outPath.parent_path(), ec);
		std::ofstream out(outPath, std::ios::binary | std::ios::trunc);
		if (!out) {
			error = "cannot create file: " + name;
			return false;
		}

		uint32_t remaining = hdr.compressedSize;
		char buf[8192];
		while (remaining > 0) {
			const auto chunk = std::min(remaining, static_cast<uint32_t>(sizeof(buf)));
			in.read(buf, chunk);
			if (static_cast<uint32_t>(in.gcount()) != chunk) {
				error = "truncated archive entry: " + name;
				return false;
			}
			out.write(buf, chunk);
			remaining -= chunk;
		}
	}
	return true;
}

ArchiveDiscoveryResult DiscoverArchives(const std::filesystem::path& pluginDir,
                                        const std::filesystem::path& sessionDir) {
	ArchiveDiscoveryResult result;
	std::error_code ec;
	if (!std::filesystem::exists(pluginDir, ec)) return result;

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
		const auto hash = core::Sha256OfFile(zip);
		if (!hash) {
			result.errors.push_back("could not hash " + zip.filename().string());
			continue;
		}

		std::string pluginId = zip.stem().string();
		auto mountPath = sessionDir / pluginId;

		std::string extractError;
		if (!ExtractArchive(zip, mountPath, extractError)) {
			result.errors.push_back(zip.filename().string() + ": " + extractError);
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
			result.errors.push_back(zip.filename().string() + ": no DLL at archive root");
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
	return result;
}

void CleanupMountDir(const std::filesystem::path& mountDir) {
	std::error_code ec;
	std::filesystem::remove_all(mountDir, ec);
}

} // namespace openloader::runtime
