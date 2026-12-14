#include "manifest_store.h"

#include "sha256.hpp"

#include <openloader_boot/log_lines.hpp>
#include <openloader_internal/attach_contract.h>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <toml++/toml.hpp>

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>

namespace openloader::runtime {

using internal::ManifestState;

namespace {

constexpr uintmax_t kMaxSectionBytes = internal::kMaxManifestSectionBytes;
constexpr const char* kSectionTooLarge = "section file is larger than 4 MiB";

bool isHex64(std::string_view text) {
	if (text.size() != 64) return false;
	return std::all_of(text.begin(), text.end(), [](char c) { return internal::hexNibble(c) >= 0; });
}

bool isPrintableAscii(std::string_view text) {
	return std::all_of(text.begin(), text.end(), [](char c) { return c >= 0x20 && c <= 0x7e; });
}

std::string pathText(const std::filesystem::path& path) {
	const auto text = path.u8string();
	return std::string(text.begin(), text.end());
}

std::string hexRva(uint32_t rva) {
	char text[32];
	std::snprintf(text, sizeof(text), "0x%" PRIX32, rva);
	return text;
}

std::filesystem::path utf8Path(std::string_view text) {
	return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

bool readFile(const std::filesystem::path& path, std::string& out, std::string& why) {
	std::error_code ec;
	const uintmax_t size = std::filesystem::file_size(path, ec);
	if (ec) {
		why = "cannot stat: " + ec.message();
		return false;
	}
	if (size > kMaxSectionBytes) {
		why = kSectionTooLarge;
		return false;
	}
	std::ifstream stream(path, std::ios::binary);
	if (!stream) {
		why = "cannot open";
		return false;
	}
	out.assign(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
	return true;
}

bool getU32(const toml::table& table, std::string_view key, uint32_t& out) {
	const auto value = table[key].value<int64_t>();
	if (!value || *value < 0 || *value > 0xFFFFFFFFll) return false;
	out = static_cast<uint32_t>(*value);
	return true;
}

const char* identityReason(internal::IdentityVerdict verdict) {
	switch (verdict) {
	case internal::IdentityVerdict::KeyMismatch: return "UNKNOWN IMAGE KEY: the host's imageKey is not the manifest's [image] key";
	case internal::IdentityVerdict::HashMissing: return "the manifest pins [image] sha256 but the host supplied no imageHash";
	case internal::IdentityVerdict::HashMismatch: return "the host's imageHash differs from the manifest's [image] sha256";
	case internal::IdentityVerdict::Match: break;
	}
	return "";
}

const char* identityToken(internal::IdentityVerdict verdict) {
	switch (verdict) {
	case internal::IdentityVerdict::KeyMismatch: return "image-key-mismatch";
	case internal::IdentityVerdict::HashMissing: return "image-hash-missing";
	case internal::IdentityVerdict::HashMismatch: return "image-hash-mismatch";
	case internal::IdentityVerdict::Match: break;
	}
	return "";
}

}

ManifestStoreImpl::ManifestStoreImpl(internal::Registry& registry, internal::HostServices& host, AttachPhase& phase) noexcept
    : registry_(registry), host_(host), phase_(phase) {}

internal::ImageIdentity ManifestStoreImpl::identity() const noexcept {
	internal::ImageIdentity result;
	result.key        = attach_.imageKey;
	result.hash       = attach_.imageHash;
	result.hashPinned = hashPinned_;
	result.manifest   = state_;
	return result;
}

bool ManifestStoreImpl::siteAt(size_t index, internal::SiteInfo& out) const noexcept {
	if (state_ != ManifestState::Verified || index >= entries_.size()) return false;
	const Entry& entry = entries_[index];
	out.name    = entry.name;
	out.section = entry.section;
	out.side    = entry.side;
	out.kind    = entry.kind;
	out.rva     = entry.rva;
	out.length  = entry.length;
	out.address = attach_.moduleBase + entry.rva;
	return true;
}

bool ManifestStoreImpl::findSite(std::string_view name, internal::SiteInfo& out) const noexcept {
	if (state_ != ManifestState::Verified) return false;
	try {
		const auto found = byName_.find(std::string(name));
		if (found == byName_.end()) return false;
		const Entry& entry = entries_[found->second];
		out.name    = entry.name;
		out.section = entry.section;
		out.side    = entry.side;
		out.kind    = entry.kind;
		out.rva     = entry.rva;
		out.length  = entry.length;
		out.address = attach_.moduleBase + entry.rva;
		return true;
	}
	catch (...) {
		return false;
	}
}

void ManifestStoreImpl::error(std::string_view section, std::string_view name, const char* reason, std::string_view detail) noexcept {
	++errors_;
	try {
		boot::lines::Line line("OL-MANIFEST-ENTRY");
		if (!name.empty()) line.kv("name", name);
		if (!section.empty()) line.kv("section", section);
		line.kv("reason", reason);
		if (!detail.empty()) line.kv("detail", detail);
		host_.log(OL_LOG_ERROR, "manifest", line.c_str());
	}
	catch (...) {
		host_.log(OL_LOG_ERROR, "manifest", "OL-MANIFEST-ENTRY reason=out-of-memory");
	}
}

void ManifestStoreImpl::refuse(const char* reason) noexcept {
	state_ = ManifestState::Refused;
	entries_.clear();
	byName_.clear();
	hashPinned_ = false;
	phase_.open.store(false, std::memory_order_release);
	registry_.setCapability(internal::Capability::Manifest, internal::Availability::Refused, reason);
	registry_.setCapability(internal::Capability::Hooks, internal::Availability::Refused, "manifest refused");
	char line[160];
	std::snprintf(line, sizeof(line), "OL-MANIFEST-REFUSED errors=%zu hooks=0", errors_);
	host_.log(OL_LOG_ERROR, "manifest", line);
}

bool ManifestStoreImpl::parseSection(const std::string& name, const std::string& text, Section& out) {
	out.name = name;
	toml::table doc;
	try {
		doc = toml::parse(text, std::string_view{});
	}
	catch (const toml::parse_error& failure) {
		error(name, {}, "toml-parse", "not valid TOML: " + std::string(failure.description()));
		return false;
	}
	bool ok   = true;
	auto fail = [&](const std::string& what) {
		error(name, {}, "section-invalid", what);
		ok = false;
	};

	for (const auto& [key, node] : doc) {
		const std::string_view k = key.str();
		if (k != "schema_version" && k != "image" && k != "build" && k != "entry") fail("unknown top-level key '" + std::string(k) + "'");
	}
	if (doc["schema_version"].value<int64_t>() != std::optional<int64_t>{internal::kManifestSchemaVersion}) fail("schema_version must be 2");

	const toml::table* image = doc["image"].as_table();
	if (image == nullptr) {
		fail("[image] table with key is required");
	}
	else {
		for (const auto& [key, node] : *image) {
			if (key.str() != "key" && key.str() != "sha256") fail("unknown [image] key '" + std::string(key.str()) + "'");
		}
		const auto imageKey = (*image)["key"].value<std::string>();
		if (!imageKey || !internal::isValidEntryName(*imageKey)) fail("[image] key must be 1..64 of [A-Za-z0-9_.-]");
		else out.imageKey = *imageKey;
		if (image->contains("sha256")) {
			const auto hash = (*image)["sha256"].value<std::string>();
			if (!hash || !isHex64(*hash)) fail("[image] sha256 must be 64 lowercase hex digits");
			else out.imageHash = *hash;
		}
	}

	if (doc.contains("build")) {
		const toml::table* build = doc["build"].as_table();
		bool shape = build != nullptr && build->size() == 2;
		if (shape) shape = getU32(*build, "time_date_stamp", out.buildStamp) && getU32(*build, "size_of_image", out.buildSize);
		if (!shape) fail("[build] needs exactly time_date_stamp and size_of_image (u32)");
		out.hasBuild = shape;
	}

	if (!doc.contains("entry")) return ok;
	const toml::array* entries = doc["entry"].as_array();
	if (entries == nullptr || !entries->is_array_of_tables()) {
		fail("entry must be an array of tables ([[entry]])");
		return false;
	}
	size_t index = 0;
	for (const toml::node& node : *entries) {
		++index;
		const toml::table& table = *node.as_table();
		Entry              entry;
		entry.section = name;
		const auto        entryName = table["name"].value<std::string>();
		const std::string label     = entryName ? *entryName : "#" + std::to_string(index);
		auto              bad       = [&](const std::string& what) {
			error(name, label, "entry-invalid", what);
			ok = false;
		};
		for (const auto& [key, value] : table) {
			const std::string_view k = key.str();
			if (k != "name" && k != "side" && k != "kind" && k != "rva" && k != "length" && k != "mask" && k != "sha256" && k != "notes") {
				bad("unknown key '" + std::string(k) + "' (manifests are hash-only)");
			}
		}
		if (!entryName || !internal::isValidEntryName(*entryName)) {
			bad("name must be 1..64 of [A-Za-z0-9_.-]");
			continue;
		}
		entry.name = *entryName;
		const auto side = table["side"].value<std::string>();
		if (!side || !internal::parseSide(*side, entry.side)) bad("side must be client or fakegame");
		const auto kind = table.contains("kind") ? table["kind"].value<std::string>() : std::optional<std::string>{"function"};
		if (!kind || !internal::parseKind(*kind, entry.kind)) bad("kind must be function, iat_slot or pointer_slot");
		if (!getU32(table, "rva", entry.rva)) bad("rva must be an integer 0..0xFFFFFFFF");
		if (!getU32(table, "length", entry.length) || entry.length == 0 || entry.length > internal::kEntryLengthMax) {
			bad("length must be 1..4096");
			continue;
		}
		if (static_cast<uint64_t>(entry.rva) + entry.length > 0x100000000ull) bad("rva + length passes 4 GiB");
		const auto sha = table["sha256"].value<std::string>();
		if (!sha || !isHex64(*sha)) bad("sha256 must be 64 lowercase hex digits");
		else entry.sha256 = *sha;
		std::string maskText;
		if (table.contains("mask")) {
			const auto mask = table["mask"].value<std::string>();
			if (!mask) bad("mask must be a string");
			else maskText = *mask;
		}
		entry.mask.assign(entry.length, 0xFF);
		const int64_t kept = internal::parseMask(maskText, entry.length, entry.mask);
		if (kept < 0) bad("mask must be exactly 2*length hex digits of 00/ff pairs");
		else if (!internal::entryShapeOk(entry.kind, entry.length, kept)) bad("entry shape: a function needs 8..4096 bytes with >= 8 unmasked, a slot exactly 8 bytes");
		if (table.contains("notes")) {
			const auto notes = table["notes"].value<std::string>();
			if (!notes || notes->size() > 200 || !isPrintableAscii(*notes)) bad("notes must be <= 200 printable ASCII characters");
		}
		out.entries.push_back(std::move(entry));
	}
	return ok;
}

bool ManifestStoreImpl::addSection(const std::filesystem::path& fileName, const std::string& text, std::vector<Section>& sections) {
	const std::string stem = pathText(fileName.stem());
	if (!internal::isValidSectionName(stem)) {
		error({}, {}, "section-file", pathText(fileName) + ": section file stem must match [a-z][a-z0-9_]{0,31}");
		return false;
	}
	Section    section;
	const bool ok = parseSection(stem, text, section);
	sections.push_back(std::move(section));
	return ok;
}

bool ManifestStoreImpl::loadFromBuffers(const internal::AttachSnapshot& attach, std::vector<Section>& sections) {
	std::vector<internal::ManifestBuffer> buffers(attach.manifestBuffers.begin(), attach.manifestBuffers.end());
	std::sort(buffers.begin(), buffers.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
	bool ok = true;
	for (const internal::ManifestBuffer& buffer : buffers) {
		const std::filesystem::path fileName = utf8Path(buffer.name);
		if (fileName != fileName.filename() || fileName.extension() != ".toml") {
			error({}, {}, "section-file", std::string(buffer.name) + ": buffer name must be <section>.toml");
			ok = false;
			continue;
		}
		if (buffer.bytes.size() > kMaxSectionBytes) {
			error({}, {}, "section-file", std::string(buffer.name) + ": " + kSectionTooLarge);
			ok = false;
			continue;
		}
		if (!addSection(fileName, std::string(buffer.bytes), sections)) ok = false;
	}
	return ok;
}

bool ManifestStoreImpl::loadFromPath(const internal::AttachSnapshot& attach, std::vector<Section>& sections) {
	const std::filesystem::path root = utf8Path(attach.manifestPath);
	std::error_code             ec;
	std::vector<std::filesystem::path> files;
	if (std::filesystem::is_directory(root, ec)) {
		for (const auto& item : std::filesystem::directory_iterator(root, ec)) {
			std::error_code kind;
			if (item.is_regular_file(kind) && item.path().extension() == ".toml") files.push_back(item.path());
		}
		if (ec) {
			error({}, {}, "section-file", pathText(root) + ": cannot list directory (" + ec.message() + ")");
			return false;
		}
		std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return pathText(a.filename()) < pathText(b.filename()); });
		if (files.empty()) {
			error({}, {}, "section-file", pathText(root) + ": no *.toml section files");
			return false;
		}
	}
	else if (std::filesystem::is_regular_file(root, ec)) {
		files.push_back(root);
	}
	else {
		error({}, {}, "section-file", pathText(root) + ": no such file or directory");
		return false;
	}

	bool ok = true;
	for (const auto& file : files) {
		std::string text;
		std::string why;
		if (!readFile(file, text, why)) {
			error({}, {}, "section-file", pathText(file.filename()) + ": " + why);
			ok = false;
			continue;
		}
		if (!addSection(file.filename(), text, sections)) ok = false;
	}
	return ok;
}

bool ManifestStoreImpl::verify(const internal::AttachSnapshot& attach, const std::vector<Section>& sections) {
	bool                                    ok = true;
	std::set<std::string>                   keys;
	std::set<std::string>                   hashes;
	std::set<std::pair<uint32_t, uint32_t>> builds;
	for (const Section& section : sections) {
		if (!section.imageKey.empty()) keys.insert(section.imageKey);
		if (!section.imageHash.empty()) hashes.insert(section.imageHash);
		if (section.hasBuild) builds.insert({section.buildStamp, section.buildSize});
	}
	if (keys.size() > 1) {
		error({}, {}, "sections-disagree", "[image] key");
		ok = false;
	}
	if (hashes.size() > 1) {
		error({}, {}, "sections-disagree", "[image] sha256");
		ok = false;
	}
	if (builds.size() > 1) {
		error({}, {}, "sections-disagree", "[build]");
		ok = false;
	}
	if (keys.size() == 1) {
		const std::string manifestHash = hashes.size() == 1 ? *hashes.begin() : std::string{};
		const auto        verdict      = internal::checkImageIdentity(attach.imageKey, attach.imageHash, *keys.begin(), manifestHash);
		if (verdict != internal::IdentityVerdict::Match) {
			error({}, {}, identityToken(verdict), std::string(identityReason(verdict)) + " (host key '" + std::string(attach.imageKey) +
			                                          "', manifest key '" + *keys.begin() + "')");
			ok = false;
		}
		else if (!manifestHash.empty()) {
			hashPinned_ = true;
		}
	}

	if (!sha256SelfTest()) {
		error({}, {}, "internal", "SHA-256 self-test failed");
		return false;
	}

	std::set<std::string> seen;
	std::vector<uint8_t>  bytes;
	for (const Section& section : sections) {
		for (const Entry& entry : section.entries) {
			if (!seen.insert(entry.name).second) {
				error(entry.section, entry.name, "duplicate-name", "duplicate entry name");
				ok = false;
				continue;
			}
			if (entry.sha256.empty()) continue;
			if (!internal::entryInBounds(entry.rva, entry.length, attach.moduleSize)) {
				error(entry.section, entry.name, "out-of-bounds", "rva " + hexRva(entry.rva) + " length " + std::to_string(entry.length) + " is outside moduleSize " +
				      std::to_string(attach.moduleSize));
				ok = false;
				continue;
			}
			bytes.resize(entry.length);
			SIZE_T read = 0;
			if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(attach.moduleBase + entry.rva), bytes.data(), bytes.size(), &read) ||
			    read != bytes.size()) {
				error(entry.section, entry.name, "unreadable", "image bytes are not readable");
				ok = false;
				continue;
			}
			std::vector<uint8_t> masked(entry.length);
			internal::applyMask(bytes, entry.mask, masked);
			const std::string actual = sha256Hex(masked.data(), masked.size());
			if (actual != entry.sha256) {
				error(entry.section, entry.name, "hash-mismatch", "expected " + entry.sha256 + " actual " + actual);
				ok = false;
			}
		}
	}
	return ok;
}

ManifestState ManifestStoreImpl::load(const internal::AttachSnapshot& attach) noexcept {
	attach_ = attach;
	errors_ = 0;
	state_  = ManifestState::NotLoaded;
	registry_.setCapability(internal::Capability::ImageHash,
	                        attach.imageHash.empty() ? internal::Availability::NotSupplied : internal::Availability::Available,
	                        attach.imageHash.empty() ? "the host supplied no imageHash" : "host-supplied imageHash");
	try {
		std::vector<Section> sections;
		bool                 ok = attach.manifestBuffers.empty() ? loadFromPath(attach, sections) : loadFromBuffers(attach, sections);
		if (!verify(attach, sections)) ok = false;
		if (!ok || errors_ != 0) {
			refuse("manifest failed to load or verify");
			return state_;
		}
		for (Section& section : sections) {
			for (Entry& entry : section.entries) {
				byName_[entry.name] = entries_.size();
				entries_.push_back(std::move(entry));
			}
		}
		state_ = ManifestState::Verified;
		registry_.setCapability(internal::Capability::Manifest, internal::Availability::Available, "manifest verified");
		registry_.setCapability(internal::Capability::Hooks, internal::Availability::Available, "hooks available");
		phase_.open.store(true, std::memory_order_release);
		char line[160];
		std::snprintf(line, sizeof(line), "OL-MANIFEST-VERIFIED sites=%zu sections=%zu", entries_.size(), sections.size());
		host_.log(OL_LOG_INFO, "manifest", line);
	}
	catch (const std::exception& failure) {
		error({}, {}, "internal", failure.what());
		refuse("manifest loader failed");
	}
	catch (...) {
		error({}, {}, "internal", "unknown failure");
		refuse("manifest loader failed");
	}
	return state_;
}

}
