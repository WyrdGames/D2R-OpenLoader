#include "companion_resources.h"

#include <openloader/gamedata/mpq_archive.h>
#include <openloader/runtime/runtime_services.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace openloader::core {

namespace {

std::string_view TrimAscii(std::string_view text) noexcept {
	while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r' || text.front() == '\n')) {
		text.remove_prefix(1);
	}
	while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r' || text.back() == '\n')) {
		text.remove_suffix(1);
	}
	return text;
}

bool EqualsIgnoreCase(std::string_view a, std::string_view b) noexcept {
	if (a.size() != b.size()) {
		return false;
	}
	for (size_t i = 0; i < a.size(); ++i) {
		const unsigned char ca = static_cast<unsigned char>(a[i]);
		const unsigned char cb = static_cast<unsigned char>(b[i]);
		if (std::tolower(ca) != std::tolower(cb)) {
			return false;
		}
	}
	return true;
}

bool IsMetadataEntry(std::string_view entry) noexcept {
	return EqualsIgnoreCase(entry, "(listfile)") || EqualsIgnoreCase(entry, "(attributes)")
	       || EqualsIgnoreCase(entry, "(signature)");
}

const char* MpqReadResultName(gamedata::MpqReadResult result) noexcept {
	switch (result) {
	case gamedata::MpqReadResult::Ok:
		return "ok";
	case gamedata::MpqReadResult::NotFound:
		return "not found";
	case gamedata::MpqReadResult::Unsupported:
		return "unsupported format";
	case gamedata::MpqReadResult::Corrupt:
		return "corrupt archive";
	}
	return "unknown error";
}

gamedata::MpqReadResult ReadMpqEntry(const std::filesystem::path& archive, std::string_view name, std::string& out) noexcept {
	auto res = gamedata::ReadMpqFile(archive, name, out);
	if (res != gamedata::MpqReadResult::NotFound) {
		return res;
	}
	std::string backslash(name);
	std::replace(backslash.begin(), backslash.end(), '/', '\\');
	if (backslash != name) {
		res = gamedata::ReadMpqFile(archive, backslash, out);
		if (res != gamedata::MpqReadResult::NotFound) {
			return res;
		}
	}
	std::string slash(name);
	std::replace(slash.begin(), slash.end(), '\\', '/');
	if (slash != name) {
		res = gamedata::ReadMpqFile(archive, slash, out);
	}
	return res;
}

}

bool CompanionResourceLoader::PrepareCompanion(const OwnerKey& owner, const PluginRuntime& runtime) noexcept {
	(void)owner;
	try {
		if (runtime.kind == PluginKind::OpenApi || runtime.context.pluginId == nullptr || runtime.pluginPath.empty()) {
			return true;
		}

		const std::filesystem::path pluginPath(runtime.pluginPath);
		const std::filesystem::path companionPath = pluginPath.parent_path() / (L"d2rl-" + Widen(runtime.id) + L".mpq");

		std::error_code ec;
		const auto      status = std::filesystem::status(companionPath, ec);
		if (ec == std::errc::no_such_file_or_directory || status.type() == std::filesystem::file_type::not_found) {
			return true;
		}
		if (ec) {
			log_.Write(LogLevel::Error, "Companion resource probe failed for '" + runtime.id + "': " + ec.message());
			return false;
		}

		runtime::RuntimeServices* services = runtime::ActiveRuntimeServices();
		if (services == nullptr) {
			log_.Write(LogLevel::Error, "Companion resource service is unavailable for plugin '" + runtime.id + "'.");
			return false;
		}

		const std::string archiveName = Narrow(companionPath.filename().wstring());
		auto registerEntry = [&](const std::string& normPath, const void* data, size_t size) -> bool {
			D2RL::Resources::ResourceRegistration reg {};
			reg.structSize = D2RL::Resources::ResourceRegistrationSize;
			reg.flags      = 0;
			reg.path       = normPath.c_str();
			reg.bytes      = data;
			reg.byteCount  = size;
			D2RL::Resources::RegistrationHandle handle = D2RL::Resources::InvalidHandle;
			const auto                          res    = services->resource.Register(&runtime.context, &reg, &handle);
			if (res != D2RL::Resources::Result::Success) {
				log_.Write(LogLevel::Error, "Failed to register companion resource '" + normPath + "' from '" + archiveName
				                                + "' for plugin '" + runtime.id
				                                + "' (result=" + std::to_string(static_cast<uint32_t>(res)) + ").");
				return false;
			}
			return true;
		};

		std::unordered_set<std::string> seen;
		size_t                          loaded  = 0;
		size_t                          skipped = 0;

		if (std::filesystem::is_directory(status)) {
			for (auto it = std::filesystem::recursive_directory_iterator(companionPath, ec);
			     !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
				if (!it->is_regular_file(ec)) {
					if (ec) {
						break;
					}
					continue;
				}
				const std::filesystem::path relPath = std::filesystem::relative(it->path(), companionPath, ec);
				if (ec) {
					break;
				}
				const std::string norm = runtime::resources::NormalizePath(Narrow(relPath.generic_wstring()));
				if (norm.empty() || runtime::resources::PathPluginId(norm) != runtime.id || !seen.insert(norm).second) {
					++skipped;
					continue;
				}
				const uintmax_t fileSize = std::filesystem::file_size(it->path(), ec);
				if (ec) {
					log_.Write(LogLevel::Error, "Failed to stat companion file '" + norm + "' in '" + archiveName + "': " + ec.message());
					return false;
				}
				if (fileSize > runtime::ResourceServiceProvider::MaxResourceBytes) {
					log_.Write(LogLevel::Error, "Companion file '" + norm + "' in '" + archiveName + "' exceeds maximum resource size.");
					return false;
				}
				std::vector<uint8_t> bytes(static_cast<size_t>(fileSize));
				if (fileSize > 0) {
					std::ifstream in(it->path(), std::ios::binary);
					in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
					if (!in || static_cast<uintmax_t>(in.gcount()) != fileSize) {
						log_.Write(LogLevel::Error, "Failed to read companion file '" + norm + "' in '" + archiveName + "'.");
						return false;
					}
				}
				if (!registerEntry(norm, bytes.empty() ? nullptr : bytes.data(), bytes.size())) {
					return false;
				}
				++loaded;
			}
			if (ec) {
				log_.Write(LogLevel::Error, "Failed to walk companion folder '" + archiveName + "' for plugin '" + runtime.id + "': " + ec.message());
				return false;
			}
			log_.Write(LogLevel::Info, "Mounted companion folder '" + archiveName + "' for plugin '" + runtime.id + "': "
			                               + std::to_string(loaded) + " loaded, " + std::to_string(skipped) + " skipped.");
			return true;
		}

		if (std::filesystem::is_regular_file(status)) {
			std::string listfile;
			const auto  listRes = gamedata::ReadMpqFile(companionPath, "(listfile)", listfile);
			if (listRes != gamedata::MpqReadResult::Ok) {
				log_.Write(LogLevel::Error, "Failed to read (listfile) from companion archive '" + archiveName + "' for plugin '"
				                                + runtime.id + "': " + MpqReadResultName(listRes) + ".");
				return false;
			}
			size_t pos = 0;
			while (pos < listfile.size()) {
				size_t end = listfile.find_first_of("\r\n;", pos);
				if (end == std::string::npos) {
					end = listfile.size();
				}
				const std::string_view token = TrimAscii(std::string_view(listfile).substr(pos, end - pos));
				pos                          = end + 1;
				if (token.empty() || IsMetadataEntry(token)) {
					continue;
				}
				const std::string norm = runtime::resources::NormalizePath(token);
				if (norm.empty() || runtime::resources::PathPluginId(norm) != runtime.id || !seen.insert(norm).second) {
					++skipped;
					continue;
				}
				std::string contents;
				const auto  readRes = ReadMpqEntry(companionPath, token, contents);
				if (readRes != gamedata::MpqReadResult::Ok) {
					log_.Write(LogLevel::Error, "Failed to read companion entry '" + std::string(token) + "' from '" + archiveName
					                                + "' for plugin '" + runtime.id + "': " + MpqReadResultName(readRes) + ".");
					return false;
				}
				if (!registerEntry(norm, contents.empty() ? nullptr : contents.data(), contents.size())) {
					return false;
				}
				++loaded;
			}
			log_.Write(LogLevel::Info, "Mounted companion archive '" + archiveName + "' for plugin '" + runtime.id + "': "
			                               + std::to_string(loaded) + " loaded, " + std::to_string(skipped) + " skipped.");
			return true;
		}

		log_.Write(LogLevel::Error, "Companion path '" + archiveName + "' for plugin '" + runtime.id + "' is neither a folder nor a regular file.");
		return false;
	} catch (...) {
		log_.Write(LogLevel::Error, "Unexpected error while preparing companion resources for plugin '" + runtime.id + "'.");
		return false;
	}
}

}
