#pragma once

#include <openloader/core/services.h>

#include <D2RLPlugin/lifecycle.h>
#include <D2RLPlugin/resources.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::runtime {

// ResourceService v1: plugin-supplied files served under
// virtual data/ paths.
class ResourceServiceProvider final : public core::ServiceProvider {
public:
	static constexpr uint64_t MaxResourceBytes = 0x4000000;  // 64 MiB
	static constexpr uint64_t MaxOwnerBytes    = 0x10000000; // 256 MiB per owner load
	static constexpr size_t   MaxPathBytes     = 512;

	using Bytes = std::shared_ptr<const std::vector<uint8_t>>;

	[[nodiscard]] D2RL::ServiceId Id() const noexcept override { return D2RL::ServiceId::Resource; }
	[[nodiscard]] uint32_t Version() const noexcept override { return D2RL::ResourceService::AbiVersion; }
	[[nodiscard]] const void* Table() const noexcept override;

	// PublishOwnerResources, QuiesceOwnerResources,
	// FinalizeOwnerResources.
	bool PublishOwner(const core::OwnerKey& owner) noexcept override;
	void QuiesceOwner(const core::OwnerKey& owner) noexcept override;
	void FinalizeOwner(const core::OwnerKey& owner) noexcept override;

	// RegisterResourceImpl, UnregisterResourceImpl,
	// GetResourceRegistrationInfoImpl.
	D2RL::Resources::Result Register(const D2RL::PluginContext* context, const D2RL::Resources::ResourceRegistration* registration,
	                                 D2RL::Resources::RegistrationHandle* handle) noexcept;
	D2RL::Resources::Result Unregister(const D2RL::PluginContext* context, D2RL::Resources::RegistrationHandle handle) noexcept;
	D2RL::Resources::Result GetInfo(const D2RL::PluginContext* context, D2RL::Resources::RegistrationHandle handle,
	                                D2RL::Resources::RegistrationInfo* info) noexcept;

	// Game side: the bytes for a virtual path, from a published
	// owner of the plugin the path names. Mod scope wins over Global. scope and
	// pluginId, when given, receive the match's load scope and plugin id (the
	// reference result record carries both).
	[[nodiscard]] Bytes Resolve(std::string_view path, D2RL::LoadScope* scope = nullptr, std::string* pluginId = nullptr);

	// Active strings resources of published owners, for the string loader
	struct StringsInput {
		std::string pluginId;
		std::string path;
		Bytes       bytes;
	};
	[[nodiscard]] std::vector<StringsInput> CollectStrings() const;

	[[nodiscard]] size_t EntryCount() const;

	// [LH-16] Reads one virtual "data/..." file. Order: a published plugin
	// resource; then the host's VFS when one was supplied (its answer stands:
	// NotFound is final); then, when the host has no VFS or reports it
	// unavailable, the plain file under the data directory. No image anchors:
	// the host supplies the VFS.
	enum class ReadStatus : uint8_t { Ok, InvalidPath, NotFound, TooLarge, Failed };
	// vfsRead as the host service: OL_OK / OL_ERR_NOT_FOUND / OL_ERR_BUFFER_TOO_SMALL / OL_ERR_UNAVAILABLE.
	using HostVfsFn = std::function<int32_t(const char* path, void* buffer, size_t capacity, size_t* bytesRead)>;
	void SetHostVfs(HostVfsFn fn);
	// The directory that virtual "data/" maps to for plain files.
	void SetDataDirectory(std::filesystem::path directory);
	[[nodiscard]] ReadStatus ReadVirtual(std::string_view path, std::vector<uint8_t>& out);

private:
	struct Entry {
		D2RL::Resources::RegistrationHandle handle = 0;
		std::string                         path;
		Bytes                               bytes;
		D2RL::Resources::RegistrationState  state   = D2RL::Resources::RegistrationState::Staged;
		bool                                strings = false;
	};
	enum class RecordState : uint8_t { Staged = 0, Published = 1, Quiesced = 2 };
	struct OwnerRecord {
		core::OwnerKey     key;
		D2RL::LoadScope    scope = D2RL::LoadScope::Mod;
		std::string        pluginId;
		RecordState        state = RecordState::Staged;
		uint64_t           bytes = 0;
		std::vector<Entry> entries;
	};

	OwnerRecord* FindOrCreateRecordLocked(const core::OwnerKey& key, D2RL::LoadScope scope, std::string_view pluginId);
	OwnerRecord* FindRecordLocked(const core::OwnerKey& key);

	mutable std::mutex     mutex_;
	std::list<OwnerRecord> records_;
	HostVfsFn              hostVfs_;
	std::filesystem::path  dataDirectory_;
	uint64_t               nextHandle_ = 1;
};

namespace resources {

// Copies, checks and normalizes a plugin path:
// printable ASCII, 1..512 bytes; '\' becomes '/', leading '/' are dropped,
// ASCII is lowercased; then "data/" first, no empty, "." or ".." segment, no
// trailing '/', none of " * : < > ? |. Empty when rejected.
[[nodiscard]] std::string NormalizePath(std::string_view raw);

// The plugin id a normalized path belongs to: the segment after
// "/d2rloader/", or after the longest ui/layouts prefix. Empty when none.
[[nodiscard]] std::string PathPluginId(std::string_view normalized);

}

}
