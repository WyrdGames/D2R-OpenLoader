#pragma once

#include <openloader/api.h>

#include <cstring>
#include <mutex>
#include <unordered_map>

namespace openloader::api {

class DetailStore {
public:
	void Record(ol_plugin self, ol_result code, uint32_t serviceId, const char* text) noexcept;
	ol_result GetLast(ol_plugin self, ol_detail* out) const noexcept;
	void ClearPlugin(ol_plugin self) noexcept;

private:
	struct Key {
		uint64_t plugin;
		uint64_t thread;
		bool operator==(const Key&) const = default;
	};
	struct KeyHash {
		size_t operator()(const Key& k) const noexcept {
			return std::hash<uint64_t>{}(k.plugin) ^ (std::hash<uint64_t>{}(k.thread) * 2654435761u);
		}
	};
	mutable std::mutex mutex_;
	std::unordered_map<Key, ol_detail, KeyHash> details_;
};

} // namespace openloader::api
