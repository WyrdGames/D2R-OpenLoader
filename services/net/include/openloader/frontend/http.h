#pragma once

// HttpService (id 16, version 1).
// send validates and
// copies the request, records it and starts one detached worker thread per
// request. The worker runs the transport and delivers the response callback
// on that worker thread. cancel marks a pending request cancelled and aborts the native request.

#include <openloader/frontend/common.h>

#include <D2RLPlugin/http.h>

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace openloader::frontend {

// The request after validation, in the form the WinHTTP calls take.
struct HttpTransportRequest {
	D2RL::Http::Method method = D2RL::Http::Method::Get;
	std::wstring       host;
	uint16_t           port = 443;
	std::wstring       path = L"/"; // path and query; the fragment is dropped
	std::wstring       headers;     // "Name: value\r\n" per request header
	std::vector<uint8_t> body;
	uint32_t           timeoutMs       = D2RL::Http::DefaultTimeoutMs;
	uint32_t           maxResponseSize = D2RL::Http::DefaultMaxResponseSize;
};

struct HttpTransportResponse {
	D2RL::Http::Result                               result     = D2RL::Http::Result::Unavailable;
	uint32_t                                         statusCode = 0;
	std::vector<std::pair<std::string, std::string>> headers;
	std::vector<uint8_t>                             body;
};

// The transport's view of one request record. Cancel and owner teardown abort
// the native request through the routine the transport arms here.
class HttpCall {
public:
	// Stores the routine that closes the native request handle. False when the
	// request was cancelled first; the transport then closes the handle itself
	// and stops without a response.
	virtual bool Arm(std::function<void()> close) = 0;
	// Takes the stored routine back and runs it, if cancel has not.
	virtual void Disarm() = 0;
	[[nodiscard]] virtual bool Cancelled() const = 0;

protected:
	~HttpCall() = default;
};

class HttpTransport {
public:
	virtual ~HttpTransport() = default;
	// Runs one request on the calling worker thread and fills the response.
	// Returns false when the request was cancelled; no callback follows.
	virtual bool Execute(const HttpTransportRequest& request, HttpCall& call, HttpTransportResponse& response) noexcept = 0;
};

struct WinHttpTransportOptions {
	// Test only: open requests without WINHTTP_FLAG_SECURE so a plain HTTP
	// loopback server can answer the https:// URLs the service accepts.
	bool plainHttpForTests = false;
	// Empty selects DefaultUserAgent; set it to send a different User-Agent (for example a legacy ABI 4 one).
	std::wstring userAgent;
};

inline constexpr wchar_t DefaultUserAgent[] = L"D2R-OpenLoader/0.1";

[[nodiscard]] std::unique_ptr<HttpTransport> MakeWinHttpTransport(WinHttpTransportOptions options = {});
// Process-lifetime WinHTTP transport.
[[nodiscard]] HttpTransport& DefaultHttpTransport();

// URL check and WinHttpCrackUrl step. Null, empty or
// longer than MaxUrlSize: InvalidArgument. Anything WinHttpCrackUrl rejects,
// a scheme other than https, user info, an empty host or port 0: Unsupported.
[[nodiscard]] D2RL::Http::Result ParseHttpsUrl(const char* url, HttpTransportRequest& request);
// Request header check. total counts name + value + 4 bytes per
// header against MaxRequestHeaderSize.
[[nodiscard]] D2RL::Http::Result AppendRequestHeader(const char* name, const char* value, size_t& total,
                                                     std::wstring& headers);
// WinHTTP error -> Timeout, TlsError or NetworkError.
[[nodiscard]] D2RL::Http::Result MapWinHttpError(uint32_t error) noexcept;
// Splits WINHTTP_QUERY_RAW_HEADERS_CRLF output into name/value pairs (the
// part of the response-header step after the query). One trailing NUL is dropped. Lines without
// a colon or starting with one are skipped. The name loses trailing spaces and
// tabs only, the value both sides. A name that ends up empty, or a name or
// value that is not valid UTF-16, fails the whole call with NetworkError;
// pairs parsed before that stay in headers.
[[nodiscard]] D2RL::Http::Result ParseRawResponseHeaders(std::wstring_view                                 raw,
                                                         std::vector<std::pair<std::string, std::string>>& headers);

class HttpProvider final : public ProviderBase {
public:
	static constexpr size_t MaxRequestsPerOwner = 32;  // per owner, in flight
	static constexpr size_t MaxRequests         = 256; // all owners

	explicit HttpProvider(HttpTransport& transport);
	~HttpProvider() override;

	[[nodiscard]] D2RL::ServiceId Id() const noexcept override { return D2RL::ServiceId::Http; }
	[[nodiscard]] uint32_t Version() const noexcept override { return D2RL::HttpService::AbiVersion; }
	[[nodiscard]] const void* Table() const noexcept override;

	// QuiesceOwnerHttpRequests: cancels the owner's requests and
	// keeps the records.
	void QuiesceOwner(const core::OwnerKey& owner) noexcept override;
	// FinalizeOwnerHttpRequests: erases the owner's records, then
	// cancels them.
	void FinalizeOwner(const core::OwnerKey& owner) noexcept override;

	D2RL::Http::Result Send(const D2RL::PluginContext* context, const D2RL::Http::Request* request,
	                        D2RL::Http::ResponseCallback callback, void* userData, D2RL::Http::RequestHandle* handle) noexcept;
	D2RL::Http::Result Cancel(const D2RL::PluginContext* context, D2RL::Http::RequestHandle handle) noexcept;

	// Records still in the registry (tests).
	[[nodiscard]] size_t RecordCount() const;
	// Blocks until no worker thread is running or the timeout passes.
	bool WaitForWorkers(uint32_t timeoutMs) const;

protected:
	void OnAttach() noexcept override;
	void OnDetach() noexcept override;

private:
	struct Record;

	void Worker(std::shared_ptr<Record> record) noexcept;
	void Deliver(Record& record, const HttpTransportResponse& response) noexcept;
	static D2RL::Http::Result CancelRecord(Record& record) noexcept;
	std::vector<std::shared_ptr<Record>> Collect(const core::OwnerKey* owner, bool erase);
	void Erase(const Record* record) noexcept;

	HttpTransport&                       transport_;
	mutable std::mutex                   mutex_;
	std::vector<std::shared_ptr<Record>> records_;
	uint64_t                             nextHandle_ = 1;
	mutable std::condition_variable      workersIdle_;
	size_t                               workers_ = 0;
};

}
