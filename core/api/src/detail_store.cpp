#include <openloader/api/detail_store.h>

#include <algorithm>
#include <thread>

namespace openloader::api {

namespace {

uint64_t CurrentThreadId() noexcept {
	const auto id = std::this_thread::get_id();
	return std::hash<std::thread::id>{}(id);
}

} // namespace

void DetailStore::Record(ol_plugin self, ol_result code, uint32_t serviceId, const char* text) noexcept {
	try {
		const Key key {self.value, CurrentThreadId()};
		ol_detail detail {};
		detail.structSize = static_cast<uint32_t>(sizeof(ol_detail));
		detail.code = code;
		detail.serviceId = serviceId;
		detail.reserved = 0;
		if (text != nullptr) {
			const size_t len = std::min(std::strlen(text), static_cast<size_t>(OL_DETAIL_TEXT_MAX - 1));
			std::memcpy(detail.text, text, len);
			detail.text[len] = '\0';
		} else {
			detail.text[0] = '\0';
		}
		std::lock_guard lock(mutex_);
		details_[key] = detail;
	} catch (...) {}
}

ol_result DetailStore::GetLast(ol_plugin self, ol_detail* out) const noexcept {
	if (out == nullptr) {
		return OL_ERR_INVALID_ARG;
	}
	try {
		const Key key {self.value, CurrentThreadId()};
		std::lock_guard lock(mutex_);
		const auto it = details_.find(key);
		if (it == details_.end()) {
			return OL_ERR_NOT_FOUND;
		}
		const uint32_t callerSize = out->structSize;
		const uint32_t writeSize = std::min(callerSize, static_cast<uint32_t>(sizeof(ol_detail)));
		std::memset(out, 0, callerSize);
		std::memcpy(out, &it->second, writeSize);
		out->structSize = writeSize;
		return OL_OK;
	} catch (...) {
		return OL_ERR_INTERNAL;
	}
}

void DetailStore::ClearPlugin(ol_plugin self) noexcept {
	try {
		std::lock_guard lock(mutex_);
		std::erase_if(details_, [&](const auto& entry) { return entry.first.plugin == self.value; });
	} catch (...) {}
}

} // namespace openloader::api
