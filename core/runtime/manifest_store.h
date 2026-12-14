#pragma once

#include "runtime_state.h"

#include <openloader_internal/hook_service.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace openloader::runtime {

class ManifestStoreImpl final : public internal::ManifestStore {
public:
	ManifestStoreImpl(internal::Registry& registry, internal::HostServices& host, AttachPhase& phase) noexcept;

	internal::ManifestState load(const internal::AttachSnapshot& attach) noexcept override;
	[[nodiscard]] internal::ManifestState state() const noexcept override { return state_; }
	[[nodiscard]] internal::ImageIdentity identity() const noexcept override;
	[[nodiscard]] bool findSite(std::string_view name, internal::SiteInfo& out) const noexcept override;
	[[nodiscard]] size_t siteCount() const noexcept override { return entries_.size(); }
	[[nodiscard]] bool siteAt(size_t index, internal::SiteInfo& out) const noexcept;

private:
	struct Entry {
		std::string          name;
		std::string          section;
		internal::ImageSide  side = internal::ImageSide::Client;
		internal::SiteKind   kind = internal::SiteKind::Function;
		uint32_t             rva = 0;
		uint32_t             length = 0;
		std::vector<uint8_t> mask;
		std::string          sha256;
	};
	struct Section {
		std::string        name;
		std::string        imageKey;
		std::string        imageHash;
		bool               hasBuild = false;
		uint32_t           buildStamp = 0;
		uint32_t           buildSize = 0;
		std::vector<Entry> entries;
	};

	void refuse(const char* reason) noexcept;
	// One [SP-06] OL-MANIFEST-ENTRY line (docs/integration/log-lines.md); empty section or name is left out.
	void error(std::string_view section, std::string_view name, const char* reason, std::string_view detail) noexcept;
	bool loadFromPath(const internal::AttachSnapshot& attach, std::vector<Section>& sections);
	bool loadFromBuffers(const internal::AttachSnapshot& attach, std::vector<Section>& sections);
	// The rules one section passes whether it came from a file or a host buffer.
	bool addSection(const std::filesystem::path& fileName, const std::string& text, std::vector<Section>& sections);
	bool parseSection(const std::string& name, const std::string& text, Section& out);
	bool verify(const internal::AttachSnapshot& attach, const std::vector<Section>& sections);

	internal::Registry&     registry_;
	internal::HostServices& host_;
	AttachPhase&            phase_;
	internal::ManifestState state_ = internal::ManifestState::NotLoaded;
	internal::AttachSnapshot attach_{};
	bool                    hashPinned_ = false;
	size_t                  errors_ = 0;
	std::vector<Entry>                       entries_;
	std::unordered_map<std::string, size_t>  byName_;
};

}
