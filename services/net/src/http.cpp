#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>

#include <openloader/core/fault.h>
#include <openloader/frontend/http.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cstring>
#include <system_error>
#include <thread>

namespace openloader::frontend {

namespace {

using D2RL::Http::Result;

std::atomic<HttpProvider*> g_provider {nullptr};

// UTF-8 -> UTF-16. Fails on invalid UTF-8 or an empty result.
bool Widen(std::string_view text, std::wstring& out) {
	out.clear();
	if (text.empty()) {
		return true;
	}
	if (text.size() > static_cast<size_t>(INT_MAX)) {
		return false;
	}
	const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
	if (size <= 0) {
		return false;
	}
	out.resize(static_cast<size_t>(size));
	return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), out.data(), size) == size;
}

// strnlen bounded by max; null or unterminated within max
// is InvalidArgument.
bool BoundedLength(const char* text, size_t max, size_t& length) noexcept {
	if (text == nullptr) {
		return false;
	}
	length = strnlen(text, max);
	return length != max;
}

bool IsTokenChar(unsigned char c) noexcept {
	if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) {
		return true;
	}
	switch (c) {
	case '!': case '#': case '$': case '%': case '&': case '\'': case '*': case '+':
	case '-': case '.': case '^': case '_': case '`': case '|': case '~':
		return true;
	default:
		return false;
	}
}

// The SEH frame around the plugin callback. No C++ objects
// may live in this function.
bool InvokeResponseCallback(D2RL::Http::ResponseCallback callback, const D2RL::PluginContext* context,
                            const D2RL::Http::Response* response, void* userData, api::FaultCapture* fault) noexcept {
	__try {
		callback(context, response, userData);
		return true;
	} __except (core::CaptureFault(GetExceptionInformation(), fault)) {
		return false;
	}
}

Result __cdecl SendEntry(const D2RL::PluginContext* context, const D2RL::Http::Request* request,
                         D2RL::Http::ResponseCallback callback, void* userData, D2RL::Http::RequestHandle* handle) noexcept {
	HttpProvider* provider = g_provider.load(std::memory_order_acquire);
	if (provider == nullptr) {
		if (handle != nullptr) {
			*handle = D2RL::Http::InvalidRequestHandle;
		}
		return Result::Unavailable;
	}
	return provider->Send(context, request, callback, userData, handle);
}

Result __cdecl CancelEntry(const D2RL::PluginContext* context, D2RL::Http::RequestHandle handle) noexcept {
	HttpProvider* provider = g_provider.load(std::memory_order_acquire);
	return provider != nullptr ? provider->Cancel(context, handle) : Result::Unavailable;
}

const D2RL::HttpService Table {
	.serviceSize    = D2RL::HttpServiceSize,
	.serviceVersion = D2RL::HttpService::AbiVersion,
	.send           = SendEntry,
	.cancel         = CancelEntry,
};

static_assert(sizeof(D2RL::HttpService) == 0x18);
static_assert(D2RL::Http::RequestSize == 0x38);
static_assert(D2RL::Http::ResponseSize == 0x30);

}

Result ParseHttpsUrl(const char* url, HttpTransportRequest& request) {
	size_t length = 0;
	if (!BoundedLength(url, D2RL::Http::MaxUrlSize + 1, length) || length == 0) {
		return Result::InvalidArgument;
	}
	std::wstring wide;
	if (!Widen(std::string_view(url, length), wide) || wide.empty()) {
		return Result::Unsupported;
	}
	URL_COMPONENTS parts {};
	parts.dwStructSize      = sizeof(parts);
	parts.dwSchemeLength    = static_cast<DWORD>(-1);
	parts.dwHostNameLength  = static_cast<DWORD>(-1);
	parts.dwUserNameLength  = static_cast<DWORD>(-1);
	parts.dwPasswordLength  = static_cast<DWORD>(-1);
	parts.dwUrlPathLength   = static_cast<DWORD>(-1);
	parts.dwExtraInfoLength = static_cast<DWORD>(-1);
	if (!WinHttpCrackUrl(wide.c_str(), static_cast<DWORD>(wide.size()), 0, &parts)) {
		return Result::Unsupported;
	}
	if (parts.nScheme != INTERNET_SCHEME_HTTPS || parts.lpszHostName == nullptr || parts.dwHostNameLength == 0 ||
	    parts.dwUserNameLength != 0 || parts.dwPasswordLength != 0) {
		return Result::Unsupported;
	}
	request.host.assign(parts.lpszHostName, parts.dwHostNameLength);
	request.port = parts.nPort;
	if (parts.dwUrlPathLength == 0 || parts.lpszUrlPath == nullptr) {
		request.path = L"/";
	} else {
		request.path.assign(parts.lpszUrlPath, parts.dwUrlPathLength);
	}
	if (parts.dwExtraInfoLength != 0 && parts.lpszExtraInfo != nullptr) {
		request.path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
	}
	// Wine 9 leaves #fragment in lpszUrlPath instead of lpszExtraInfo; strip from the combined path.
	if (const size_t hash = request.path.find(L'#'); hash != std::wstring::npos) {
		request.path.resize(hash);
	}
	if (request.path.empty()) {
		request.path = L"/";
	}
	if (request.host.empty() || request.path.empty() || request.port == 0) {
		return Result::Unsupported;
	}
	return Result::Success;
}

Result AppendRequestHeader(const char* name, const char* value, size_t& total, std::wstring& headers) {
	size_t nameLength  = 0;
	size_t valueLength = 0;
	if (!BoundedLength(name, D2RL::Http::MaxHeaderNameSize + 1, nameLength) || nameLength == 0) {
		return Result::InvalidArgument;
	}
	if (!BoundedLength(value, D2RL::Http::MaxHeaderValueSize + 1, valueLength)) {
		return Result::InvalidArgument;
	}
	for (size_t i = 0; i < nameLength; ++i) {
		if (!IsTokenChar(static_cast<unsigned char>(name[i]))) {
			return Result::InvalidArgument;
		}
	}
	for (size_t i = 0; i < valueLength; ++i) {
		if (value[i] == '\r' || value[i] == '\n') {
			return Result::InvalidArgument;
		}
	}
	if (nameLength > D2RL::Http::MaxRequestHeaderSize - total) {
		return Result::InvalidArgument;
	}
	total += nameLength;
	if (valueLength + 4 > D2RL::Http::MaxRequestHeaderSize - total) {
		return Result::InvalidArgument;
	}
	total += valueLength + 4;
	std::wstring wideName;
	std::wstring wideValue;
	if (!Widen(std::string_view(name, nameLength), wideName) || wideName.empty() ||
	    !Widen(std::string_view(value, valueLength), wideValue) || (valueLength != 0 && wideValue.empty())) {
		return Result::InvalidArgument;
	}
	headers.append(wideName).append(L": ").append(wideValue).append(L"\r\n");
	return Result::Success;
}

// RequestRecord state byte:
// 0 pending, 1 callback running, 2 cancelled, 3 finished. The WinHTTP request
// handle is what cancel closes.
struct HttpProvider::Record final : HttpCall {
	enum class State : uint8_t { Pending = 0, Delivering = 1, Cancelled = 2, Finished = 3 };

	core::OwnerKey               owner;
	D2RL::Http::RequestHandle    handle   = D2RL::Http::InvalidRequestHandle;
	D2RL::Http::ResponseCallback callback = nullptr;
	void*                        userData = nullptr;
	HttpTransportRequest         request;

	mutable std::mutex    mutex;
	State                 state = State::Pending;
	std::function<void()> close;

	bool Arm(std::function<void()> routine) override {
		std::lock_guard lock(mutex);
		if (state != State::Pending) {
			return false;
		}
		close = std::move(routine);
		return true;
	}

	void Disarm() override {
		std::function<void()> routine;
		{
			std::lock_guard lock(mutex);
			routine.swap(close);
		}
		if (routine) {
			routine();
		}
	}

	bool Cancelled() const override {
		std::lock_guard lock(mutex);
		return state == State::Cancelled;
	}
};

HttpProvider::HttpProvider(HttpTransport& transport) : transport_(transport) {}

HttpProvider::~HttpProvider() {
	Detach();
	// Requests sent while detached cannot exist, but stop any stragglers.
	OnDetach();
}

const void* HttpProvider::Table() const noexcept {
	return &openloader::frontend::Table;
}

void HttpProvider::OnAttach() noexcept {
	g_provider.store(this, std::memory_order_release);
}

void HttpProvider::OnDetach() noexcept {
	HttpProvider* expected = this;
	g_provider.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
	try {
		for (const auto& record : Collect(nullptr, false)) {
			CancelRecord(*record);
		}
	} catch (...) {
	}
	std::unique_lock lock(mutex_);
	workersIdle_.wait(lock, [this] { return workers_ == 0; });
}

size_t HttpProvider::RecordCount() const {
	std::lock_guard lock(mutex_);
	return records_.size();
}

bool HttpProvider::WaitForWorkers(uint32_t timeoutMs) const {
	std::unique_lock lock(mutex_);
	return workersIdle_.wait_for(lock, std::chrono::milliseconds(timeoutMs), [this] { return workers_ == 0; });
}

std::vector<std::shared_ptr<HttpProvider::Record>> HttpProvider::Collect(const core::OwnerKey* owner, bool erase) {
	std::vector<std::shared_ptr<Record>> taken;
	std::lock_guard lock(mutex_);
	for (const auto& record : records_) {
		if (owner == nullptr || record->owner == *owner) {
			taken.push_back(record);
		}
	}
	if (erase && owner != nullptr) {
		std::erase_if(records_, [owner](const std::shared_ptr<Record>& record) { return record->owner == *owner; });
	}
	return taken;
}

void HttpProvider::Erase(const Record* record) noexcept {
	std::lock_guard lock(mutex_);
	std::erase_if(records_, [record](const std::shared_ptr<Record>& entry) { return entry.get() == record; });
}

// CancelHttpRequestRecord.
Result HttpProvider::CancelRecord(Record& record) noexcept {
	std::function<void()> close;
	{
		std::lock_guard lock(record.mutex);
		if (record.state == Record::State::Delivering) {
			return Result::Busy;
		}
		if (record.state != Record::State::Pending) {
			return Result::NotFound;
		}
		record.state = Record::State::Cancelled;
		close.swap(record.close);
	}
	if (close) {
		close();
	}
	return Result::Success;
}

void HttpProvider::QuiesceOwner(const core::OwnerKey& owner) noexcept {
	try {
		for (const auto& record : Collect(&owner, false)) {
			CancelRecord(*record);
		}
	} catch (...) {
	}
}

void HttpProvider::FinalizeOwner(const core::OwnerKey& owner) noexcept {
	try {
		for (const auto& record : Collect(&owner, true)) {
			CancelRecord(*record);
		}
	} catch (...) {
	}
}

// SendHttpRequestImpl.
Result HttpProvider::Send(const D2RL::PluginContext* context, const D2RL::Http::Request* request,
                          D2RL::Http::ResponseCallback callback, void* userData, D2RL::Http::RequestHandle* handle) noexcept {
	if (context == nullptr || request == nullptr || callback == nullptr || handle == nullptr) {
		return Result::InvalidArgument;
	}
	*handle = D2RL::Http::InvalidRequestHandle;
	try {
		core::OwnerUse use = AcquireOwner(context, core::AcquirePolicy::Active);
		if (!use || use.Snapshot().state != core::OwnerState::Published) {
			return Result::OwnerInactive;
		}
		if (request->structSize < D2RL::Http::RequestRequiredSize) {
			return Result::InvalidArgument;
		}
		if (request->flags != 0 || request->reserved != 0) {
			return Result::Unsupported;
		}
		const auto method = static_cast<uint32_t>(request->method);
		if (method < 1 || method > 6 || request->timeoutMs > static_cast<uint32_t>(INT_MAX)) {
			return Result::InvalidArgument;
		}
		if (request->maxResponseSize > D2RL::Http::MaxResponseSize || request->bodySize > D2RL::Http::MaxRequestBodySize ||
		    request->headerCount > D2RL::Http::MaxHeaderCount || (request->headerCount != 0 && request->headers == nullptr)) {
			return Result::InvalidArgument;
		}
		if (request->bodySize != 0 && request->body == nullptr) {
			return Result::InvalidArgument;
		}

		auto record    = std::make_shared<Record>();
		auto& copy     = record->request;
		copy.method    = request->method;
		copy.timeoutMs = request->timeoutMs != 0 ? request->timeoutMs : D2RL::Http::DefaultTimeoutMs;
		copy.maxResponseSize = request->maxResponseSize != 0 ? request->maxResponseSize : D2RL::Http::DefaultMaxResponseSize;
		if (const Result parsed = ParseHttpsUrl(request->url, copy); parsed != Result::Success) {
			return parsed;
		}
		size_t total = 0;
		for (uint32_t i = 0; i < request->headerCount; ++i) {
			const Result header = AppendRequestHeader(request->headers[i].name, request->headers[i].value, total, copy.headers);
			if (header != Result::Success) {
				return header;
			}
		}
		if (request->bodySize != 0) {
			const auto* bytes = static_cast<const uint8_t*>(request->body);
			copy.body.assign(bytes, bytes + request->bodySize);
		}
		record->owner    = use.Snapshot().key;
		record->callback = callback;
		record->userData = userData;

		{
			std::lock_guard lock(mutex_);
			const size_t owned = static_cast<size_t>(std::count_if(records_.begin(), records_.end(),
			    [&](const std::shared_ptr<Record>& entry) { return entry->owner == record->owner; }));
			if (records_.size() >= MaxRequests || owned >= MaxRequestsPerOwner) {
				return Result::Busy;
			}
			record->handle = nextHandle_++;
			records_.push_back(record);
			++workers_;
		}
		*handle = record->handle;
		try {
			std::thread([this, record] { Worker(record); }).detach();
		} catch (...) {
			// Catch-all handler: the record is erased and the handle cleared.
			Erase(record.get());
			{
				std::lock_guard lock(mutex_);
				--workers_;
			}
			workersIdle_.notify_all();
			*handle = D2RL::Http::InvalidRequestHandle;
			return Result::Unavailable;
		}
		return Result::Success;
	} catch (...) {
		*handle = D2RL::Http::InvalidRequestHandle;
		return Result::Unavailable;
	}
}

// CancelHttpRequestImpl.
Result HttpProvider::Cancel(const D2RL::PluginContext* context, D2RL::Http::RequestHandle handle) noexcept {
	if (context == nullptr || handle == D2RL::Http::InvalidRequestHandle) {
		return Result::InvalidArgument;
	}
	try {
		core::OwnerUse use = AcquireOwner(context, core::AcquirePolicy::IncludeTeardown);
		if (!use) {
			return Result::OwnerInactive;
		}
		std::shared_ptr<Record> record;
		{
			std::lock_guard lock(mutex_);
			for (const auto& entry : records_) {
				if (entry->handle == handle) {
					record = entry;
					break;
				}
			}
		}
		if (!record) {
			return Result::NotFound;
		}
		if (!(record->owner == use.Snapshot().key)) {
			return Result::OwnerMismatch;
		}
		return CancelRecord(*record);
	} catch (...) {
		return Result::Unavailable;
	}
}

// Worker thread body.
void HttpProvider::Worker(std::shared_ptr<Record> record) noexcept {
	try {
		HttpTransportResponse response;
		const bool deliver = transport_.Execute(record->request, *record, response);
		record->Disarm();
		if (deliver && !record->Cancelled()) {
			Deliver(*record, response);
		}
	} catch (...) {
	}
	{
		std::lock_guard lock(record->mutex);
		if (record->state != Record::State::Cancelled) {
			record->state = Record::State::Finished;
		}
	}
	Erase(record.get());
	record.reset();
	std::lock_guard lock(mutex_);
	--workers_;
	workersIdle_.notify_all();
}

// Response delivery.
void HttpProvider::Deliver(Record& record, const HttpTransportResponse& response) noexcept {
	try {
		core::Core* core = AttachedCore();
		if (core == nullptr) {
			return;
		}
		core::OwnerUse use = core->Owners().AcquirePublished(record.owner.context);
		if (!use || !(use.Snapshot().key == record.owner)) {
			return;
		}
		{
			std::lock_guard lock(record.mutex);
			if (record.state != Record::State::Pending) {
				return;
			}
			record.state = Record::State::Delivering;
		}
		std::vector<D2RL::Http::Header> headers;
		headers.reserve(response.headers.size());
		for (const auto& [name, value] : response.headers) {
			headers.push_back({name.c_str(), value.c_str()});
		}
		const D2RL::Http::Response view {
			.structSize  = D2RL::Http::ResponseSize,
			.flags       = 0,
			.request     = record.handle,
			.result      = response.result,
			.statusCode  = response.statusCode,
			.headerCount = static_cast<uint32_t>(headers.size()),
			.bodySize    = static_cast<uint32_t>(response.body.size()),
			.headers     = headers.empty() ? nullptr : headers.data(),
			.body        = response.body.empty() ? nullptr : response.body.data(),
		};
		api::FaultCapture fault;
		if (!InvokeResponseCallback(record.callback, record.owner.context, &view, record.userData, &fault)) {
			const char* id = record.owner.context->pluginId != nullptr ? record.owner.context->pluginId : "";
			char        line[256] {};
			std::snprintf(line, sizeof(line), "Plugin '%s' HTTPS response callback raised a structured exception.", id);
			Log(core::LogLevel::Error, line);
			core->HandleRuntimeFault(record.owner.context, "an HTTPS response callback", &fault);
		}
	} catch (...) {
	}
}

}
