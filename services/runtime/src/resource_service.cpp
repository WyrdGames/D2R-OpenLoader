#include <openloader/runtime/detail/common.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>

namespace openloader::runtime {

using namespace detail;
using D2RL::Resources::RegistrationHandle;
using D2RL::Resources::RegistrationState;
using D2RL::Resources::Result;
namespace R = D2RL::Resources;

namespace resources {

std::string NormalizePath(std::string_view raw) {
	if (raw.empty() || raw.size() > ResourceServiceProvider::MaxPathBytes) {
		return {};
	}
	for (const char c : raw) {
		if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7e) {
			return {};
		}
	}
	std::string path;
	path.reserve(raw.size());
	for (char c : raw) {
		if (c == '\\') {
			c = '/';
		} else if (c >= 'A' && c <= 'Z') {
			c = static_cast<char>(c - 'A' + 'a');
		}
		path.push_back(c);
	}
	const size_t first = path.find_first_not_of('/');
	path.erase(0, first == std::string::npos ? path.size() : first);
	if (path.size() < 5 || path.compare(0, 5, "data/") != 0) {
		return {};
	}
	if (path.back() == '/' || path.find("//") != std::string::npos
	    || path.find_first_of("\"*:<>?|") != std::string::npos) {
		return {};
	}
	size_t start = 0;
	while (start <= path.size()) {
		size_t end = path.find('/', start);
		if (end == std::string::npos) {
			end = path.size();
		}
		const std::string_view segment(path.data() + start, end - start);
		if (segment.empty() || segment == "." || segment == "..") {
			return {};
		}
		start = end + 1;
	}
	return path;
}

std::string PathPluginId(std::string_view path) {
	// The id segment must be followed by "/" and at least one more character.
	auto segmentAt = [&](size_t offset) -> std::string {
		const size_t slash = path.find('/', offset);
		if (slash == std::string_view::npos || slash == offset || slash + 1 >= path.size()) {
			return {};
		}
		return std::string(path.substr(offset, slash - offset));
	};
	constexpr std::string_view loaderMarker = "/d2rloader/";
	const size_t               marker       = path.find(loaderMarker);
	if (marker != std::string_view::npos) {
		return segmentAt(marker + loaderMarker.size());
	}
	static constexpr std::array<std::string_view, 5> layoutPrefixes {
		"data/global/ui/layouts/controller/pc/handheld/",
		"data/global/ui/layouts/controller/console/",
		"data/global/ui/layouts/controller/pc/",
		"data/global/ui/layouts/controller/",
		"data/global/ui/layouts/",
	};
	for (const std::string_view prefix : layoutPrefixes) {
		if (path.substr(0, prefix.size()) == prefix) {
			return segmentAt(prefix.size());
		}
	}
	return {};
}

}

namespace {

ResourceServiceProvider* Provider() noexcept {
	RuntimeServices* services = Services();
	return services != nullptr ? &services->resource : nullptr;
}

Result __cdecl RegisterResource(const D2RL::PluginContext* context, const R::ResourceRegistration* registration,
                                RegistrationHandle* handle) noexcept {
	auto* provider = Provider();
	if (provider == nullptr) {
		return context == nullptr ? Result::InvalidArgument : Result::Unavailable;
	}
	return provider->Register(context, registration, handle);
}

Result __cdecl UnregisterResource(const D2RL::PluginContext* context, RegistrationHandle handle) noexcept {
	auto* provider = Provider();
	if (provider == nullptr) {
		return context == nullptr || handle == R::InvalidHandle ? Result::InvalidArgument : Result::Unavailable;
	}
	return provider->Unregister(context, handle);
}

Result __cdecl GetRegistrationInfo(const D2RL::PluginContext* context, RegistrationHandle handle, R::RegistrationInfo* info) noexcept {
	auto* provider = Provider();
	if (provider == nullptr) {
		return context == nullptr || handle == R::InvalidHandle ? Result::InvalidArgument : Result::Unavailable;
	}
	return provider->GetInfo(context, handle, info);
}

const D2RL::ResourceService g_table {
	.serviceSize         = D2RL::ResourceServiceSize,
	.serviceVersion      = D2RL::ResourceService::AbiVersion,
	.registerResource    = RegisterResource,
	.unregisterResource  = UnregisterResource,
	.getRegistrationInfo = GetRegistrationInfo,
};

GameHooks& Hooks() noexcept {
	return Services()->Hooks();
}

}

const void* ResourceServiceProvider::Table() const noexcept {
	return &g_table;
}

ResourceServiceProvider::OwnerRecord* ResourceServiceProvider::FindRecordLocked(const core::OwnerKey& key) {
	for (auto& record : records_) {
		if (record.key == key) {
			return &record;
		}
	}
	return nullptr;
}

ResourceServiceProvider::OwnerRecord* ResourceServiceProvider::FindOrCreateRecordLocked(const core::OwnerKey& key,
                                                                                         D2RL::LoadScope  scope,
                                                                                         std::string_view pluginId) {
	if (OwnerRecord* record = FindRecordLocked(key)) {
		return record->scope == scope && record->pluginId == pluginId ? record : nullptr;
	}
	for (const auto& record : records_) {
		if (record.state != RecordState::Quiesced && record.scope == scope && record.pluginId == pluginId) {
			return nullptr;
		}
	}
	OwnerRecord& record = records_.emplace_back();
	record.key          = key;
	record.scope        = scope;
	record.pluginId     = std::string(pluginId);
	return &record;
}

Result ResourceServiceProvider::Register(const D2RL::PluginContext* context, const R::ResourceRegistration* registration,
                                         RegistrationHandle* handle) noexcept {
	if (context == nullptr) {
		return Result::InvalidArgument;
	}
	try {
		OwnerUse use = AcquireOwner(context, AcquirePolicy::Active);
		if (!use) {
			return Result::OwnerInactive;
		}
		if (handle == nullptr) {
			return Result::InvalidArgument;
		}
		*handle = R::InvalidHandle;
		if (registration == nullptr || registration->structSize < R::ResourceRegistrationRequiredSize) {
			return Result::InvalidArgument;
		}
		if (registration->flags != 0) {
			return Result::Unsupported;
		}
		if (registration->path == nullptr) {
			return Result::InvalidArgument;
		}
		if (registration->byteCount > MaxResourceBytes) {
			return Result::TooLarge;
		}
		const size_t      rawLength = strnlen(registration->path, MaxPathBytes + 1);
		const std::string path      = resources::NormalizePath(std::string_view(registration->path, rawLength));
		if (path.empty()) {
			return Result::InvalidArgument;
		}
		const std::string pathId   = resources::PathPluginId(path);
		const char*       pluginId = context->pluginId != nullptr ? context->pluginId : "";
		if (pathId.empty() || pathId != pluginId) {
			return Result::InvalidArgument;
		}
		if (registration->bytes == nullptr && registration->byteCount != 0) {
			return Result::CallbackFault;
		}
		const auto* first = static_cast<const uint8_t*>(registration->bytes);
		auto        bytes = std::make_shared<std::vector<uint8_t>>();
		if (registration->byteCount != 0
		    && !Guarded([&] { bytes->assign(first, first + registration->byteCount); })) {
			return Result::CallbackFault;
		}
		const bool strings = localization::IsStringsResource(path);

		std::unique_lock lock(mutex_);
		OwnerRecord*     record = FindOrCreateRecordLocked(use.Snapshot().key, context->loadScope, pluginId);
		if (record == nullptr || record->state == RecordState::Quiesced) {
			return Result::Conflict;
		}
		if (record->bytes + registration->byteCount > MaxOwnerBytes) {
			return Result::TooLarge;
		}
		for (const auto& other : records_) {
			if (&other != record && (other.scope != record->scope || other.state == RecordState::Quiesced)) {
				continue;
			}
			for (const auto& entry : other.entries) {
				if (entry.path == path) {
					return Result::Conflict;
				}
			}
		}
		Entry entry;
		entry.handle  = nextHandle_++;
		entry.path    = path;
		entry.bytes   = std::move(bytes);
		entry.state   = record->state == RecordState::Published ? RegistrationState::Active : RegistrationState::Staged;
		entry.strings = strings;
		const bool refresh = strings && record->state == RecordState::Published;
		const RegistrationHandle assigned = entry.handle;
		record->bytes += registration->byteCount;
		record->entries.push_back(std::move(entry));
		*handle = assigned;
		lock.unlock();

		if (refresh && !Hooks().RefreshStrings()) {
			lock.lock();
			if (OwnerRecord* again = FindRecordLocked(use.Snapshot().key)) {
				std::erase_if(again->entries, [&](const Entry& e) { return e.handle == assigned; });
				again->bytes -= registration->byteCount;
			}
			lock.unlock();
			Hooks().RefreshStringsAfterRemoval();
			*handle = R::InvalidHandle;
			return Result::Conflict;
		}
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

Result ResourceServiceProvider::Unregister(const D2RL::PluginContext* context, RegistrationHandle handle) noexcept {
	if (context == nullptr || handle == R::InvalidHandle) {
		return Result::InvalidArgument;
	}
	try {
		OwnerUse use = AcquireOwner(context, AcquirePolicy::IncludeTeardown);
		if (!use) {
			return Result::OwnerInactive;
		}
		bool refresh = false;
		{
			std::lock_guard lock(mutex_);
			OwnerRecord*    owner = nullptr;
			auto            found = std::vector<Entry>::iterator {};
			for (auto& record : records_) {
				const auto it = std::find_if(record.entries.begin(), record.entries.end(),
				                             [&](const Entry& entry) { return entry.handle == handle; });
				if (it != record.entries.end()) {
					owner = &record;
					found = it;
					break;
				}
			}
			if (owner == nullptr) {
				return Result::NotFound;
			}
			if (!(owner->key == use.Snapshot().key)) {
				return Result::OwnerMismatch;
			}
			refresh = found->strings && found->state == RegistrationState::Active;
			owner->bytes -= found->bytes ? found->bytes->size() : 0;
			owner->entries.erase(found);
		}
		if (refresh) {
			Hooks().RefreshStringsAfterRemoval();
		}
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

Result ResourceServiceProvider::GetInfo(const D2RL::PluginContext* context, RegistrationHandle handle,
                                        R::RegistrationInfo* info) noexcept {
	if (context == nullptr || handle == R::InvalidHandle) {
		return Result::InvalidArgument;
	}
	try {
		OwnerUse use = AcquireOwner(context, AcquirePolicy::IncludeTeardown);
		if (!use) {
			return Result::OwnerInactive;
		}
		if (info == nullptr || info->structSize < R::RegistrationInfoRequiredSize) {
			return Result::InvalidArgument;
		}
		std::lock_guard lock(mutex_);
		for (const auto& record : records_) {
			for (const auto& entry : record.entries) {
				if (entry.handle != handle) {
					continue;
				}
				if (!(record.key == use.Snapshot().key)) {
					return Result::OwnerMismatch;
				}
				R::RegistrationInfo value {};
				value.structSize      = R::RegistrationInfoSize;
				value.flags           = 0;
				value.handle          = entry.handle;
				value.ownerGeneration = record.key.generation;
				value.byteCount       = entry.bytes ? entry.bytes->size() : 0;
				value.state           = entry.state;
				value.reserved        = 0;
				std::memcpy(info, &value, std::min<size_t>(info->structSize, sizeof(value)));
				return Result::Success;
			}
		}
		return Result::NotFound;
	} catch (...) {
		return Result::Unavailable;
	}
}

bool ResourceServiceProvider::PublishOwner(const core::OwnerKey& owner) noexcept {
	try {
		{
			std::lock_guard lock(mutex_);
			OwnerRecord*    record = FindRecordLocked(owner);
			if (record == nullptr) {
				return true;
			}
			if (record->state != RecordState::Staged) {
				return false;
			}
			record->state = RecordState::Published;
			for (auto& entry : record->entries) {
				entry.state = RegistrationState::Active;
			}
		}
		return Hooks().RefreshStrings();
	} catch (...) {
		return false;
	}
}

void ResourceServiceProvider::QuiesceOwner(const core::OwnerKey& owner) noexcept {
	{
		std::lock_guard lock(mutex_);
		OwnerRecord*    record = FindRecordLocked(owner);
		if (record == nullptr) {
			return;
		}
		record->state = RecordState::Quiesced;
		for (auto& entry : record->entries) {
			entry.state = RegistrationState::Closing;
		}
	}
	Hooks().RefreshStringsAfterRemoval();
}

void ResourceServiceProvider::FinalizeOwner(const core::OwnerKey& owner) noexcept {
	std::lock_guard lock(mutex_);
	records_.remove_if([&](const OwnerRecord& record) { return record.key == owner; });
}

ResourceServiceProvider::Bytes ResourceServiceProvider::Resolve(std::string_view raw, D2RL::LoadScope* foundScope,
                                                                std::string* foundPluginId) {
	const std::string path = resources::NormalizePath(raw.substr(0, std::min(raw.size(), MaxPathBytes + 1)));
	if (path.empty()) {
		return nullptr;
	}
	const std::string pluginId = resources::PathPluginId(path);
	if (pluginId.empty()) {
		return nullptr;
	}
	std::lock_guard lock(mutex_);
	for (const D2RL::LoadScope scope : {D2RL::LoadScope::Mod, D2RL::LoadScope::Global}) {
		Bytes found;
		int   matches = 0;
		for (const auto& record : records_) {
			if (record.state != RecordState::Published || record.scope != scope || record.pluginId != pluginId) {
				continue;
			}
			for (const auto& entry : record.entries) {
				if (entry.state == RegistrationState::Active && entry.path == path) {
					found = entry.bytes;
					++matches;
				}
			}
		}
		if (matches > 1) {
			Log(core::LogLevel::Warn, Format("Ambiguous same-scope plugin resource was rejected: %.*s.",
			                                 static_cast<int>(path.size()), path.data()));
			return nullptr;
		}
		if (found) {
			if (foundScope != nullptr) {
				*foundScope = scope;
			}
			if (foundPluginId != nullptr) {
				*foundPluginId = pluginId;
			}
			return found;
		}
	}
	return nullptr;
}

void ResourceServiceProvider::SetHostVfs(HostVfsFn fn) {
	std::lock_guard lock(mutex_);
	hostVfs_ = std::move(fn);
}

void ResourceServiceProvider::SetDataDirectory(std::filesystem::path directory) {
	std::lock_guard lock(mutex_);
	dataDirectory_ = std::move(directory);
}

ResourceServiceProvider::ReadStatus ResourceServiceProvider::ReadVirtual(std::string_view raw, std::vector<uint8_t>& out) {
	out.clear();
	const std::string path = resources::NormalizePath(raw.substr(0, std::min(raw.size(), MaxPathBytes + 1)));
	if (path.empty()) {
		return ReadStatus::InvalidPath;
	}
	HostVfsFn             vfs;
	std::filesystem::path directory;
	{
		std::lock_guard lock(mutex_);
		vfs       = hostVfs_;
		directory = dataDirectory_;
	}
	bool vfsNotFound = false;
	bool unavailable = false;
	if (vfs) {
		// Precedence: active mod (host VFS) before plugin resources (mod then global) and plain data files.
		for (int attempt = 0; attempt < 3; ++attempt) {
			size_t     size   = 0;
			const auto status = static_cast<int32_t>(vfs(path.c_str(), nullptr, 0, &size));
			if (status == OL_ERR_NOT_FOUND) {
				vfsNotFound = true;
				break;
			}
			if (status == OL_ERR_UNAVAILABLE) {
				unavailable = true;
				break;
			}
			if (status != OL_OK && status != OL_ERR_BUFFER_TOO_SMALL) {
				return ReadStatus::Failed;
			}
			if (size > MaxResourceBytes) {
				return ReadStatus::TooLarge;
			}
			out.resize(size);
			size_t     read = 0;
			const auto got  = static_cast<int32_t>(vfs(path.c_str(), out.data(), out.size(), &read));
			if (got == OL_OK) {
				out.resize(read);
				return ReadStatus::Ok;
			}
			out.clear();
			if (got == OL_ERR_NOT_FOUND) {
				vfsNotFound = true;
				break;
			}
			if (got == OL_ERR_UNAVAILABLE) {
				unavailable = true;
				break;
			}
			if (got != OL_ERR_BUFFER_TOO_SMALL) {
				return ReadStatus::Failed;
			}
		}
		if (!vfsNotFound && !unavailable) {
			return ReadStatus::Failed;
		}
	}
	if (const Bytes registered = Resolve(path)) {
		out = *registered;
		return ReadStatus::Ok;
	}
	if (vfsNotFound) {
		return ReadStatus::NotFound;
	}
	// Plain file: "data/a/b" under the data directory is <directory>/a/b.
	if (directory.empty()) {
		return ReadStatus::NotFound;
	}
	const std::filesystem::path file = directory / std::filesystem::path(path.substr(5));
	std::error_code             error;
	const auto                  size = std::filesystem::file_size(file, error);
	if (error) {
		return ReadStatus::NotFound;
	}
	if (size > MaxResourceBytes) {
		return ReadStatus::TooLarge;
	}
	out.resize(static_cast<size_t>(size));
	std::ifstream in(file, std::ios::binary);
	in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
	if (!in || static_cast<uintmax_t>(in.gcount()) != size) {
		out.clear();
		return ReadStatus::Failed;
	}
	return ReadStatus::Ok;
}

std::vector<ResourceServiceProvider::StringsInput> ResourceServiceProvider::CollectStrings() const {
	std::vector<StringsInput> inputs;
	std::lock_guard           lock(mutex_);
	for (const auto& record : records_) {
		if (record.state != RecordState::Published) {
			continue;
		}
		for (const auto& entry : record.entries) {
			if (entry.strings && entry.state == RegistrationState::Active) {
				inputs.push_back(StringsInput {record.pluginId, entry.path, entry.bytes});
			}
		}
	}
	return inputs;
}

size_t ResourceServiceProvider::EntryCount() const {
	std::lock_guard lock(mutex_);
	size_t          count = 0;
	for (const auto& record : records_) {
		count += record.entries.size();
	}
	return count;
}

}
