// The WinHTTP transport behind HttpService, following the worker at
// and its helpers (status, headers, body).
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>

#include <openloader/frontend/http.h>

#include <algorithm>
#include <array>

namespace openloader::frontend {

using D2RL::Http::Result;

Result MapWinHttpError(uint32_t error) noexcept {
	switch (error) {
	case ERROR_WINHTTP_TIMEOUT: // 12002
		return Result::Timeout;
	case ERROR_WINHTTP_SECURE_CERT_DATE_INVALID:   // 12037
	case ERROR_WINHTTP_SECURE_CERT_CN_INVALID:     // 12038
	case ERROR_WINHTTP_CLIENT_AUTH_CERT_NEEDED:    // 12044
	case ERROR_WINHTTP_SECURE_INVALID_CA:          // 12045
	case ERROR_WINHTTP_SECURE_CERT_REV_FAILED:     // 12057
	case ERROR_WINHTTP_SECURE_CHANNEL_ERROR:       // 12157
	case ERROR_WINHTTP_SECURE_INVALID_CERT:        // 12169
	case ERROR_WINHTTP_SECURE_CERT_REVOKED:        // 12170
	case ERROR_WINHTTP_SECURE_FAILURE:             // 12175
	case ERROR_WINHTTP_SECURE_CERT_WRONG_USAGE:    // 12179
		return Result::TlsError;
	default:
		return Result::NetworkError;
	}
}

namespace {

std::string Narrow(std::wstring_view text) {
	if (text.empty()) {
		return {};
	}
	const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0,
	                                     nullptr, nullptr);
	if (size <= 0) {
		return {};
	}
	std::string out(static_cast<size_t>(size), '\0');
	WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr,
	                    nullptr);
	return out;
}

std::wstring_view Trim(std::wstring_view text) {
	while (!text.empty() && (text.front() == L' ' || text.front() == L'\t')) {
		text.remove_prefix(1);
	}
	while (!text.empty() && (text.back() == L' ' || text.back() == L'\t')) {
		text.remove_suffix(1);
	}
	return text;
}

struct InternetHandle {
	HINTERNET handle = nullptr;
	explicit InternetHandle(HINTERNET value = nullptr) noexcept : handle(value) {}
	InternetHandle(const InternetHandle&)            = delete;
	InternetHandle& operator=(const InternetHandle&) = delete;
	~InternetHandle() { Close(); }
	void Close() noexcept {
		if (handle != nullptr) {
			WinHttpCloseHandle(handle);
			handle = nullptr;
		}
	}
	explicit operator bool() const noexcept { return handle != nullptr; }
};

Result LastError() noexcept {
	return MapWinHttpError(GetLastError());
}

// verbs for Method 1..6.
constexpr std::array<const wchar_t*, 6> Verbs {L"GET", L"POST", L"PUT", L"PATCH", L"DELETE", L"HEAD"};

class WinHttpTransport final : public HttpTransport {
public:
	explicit WinHttpTransport(WinHttpTransportOptions options) : options_(std::move(options)) {}

	bool Execute(const HttpTransportRequest& request, HttpCall& call, HttpTransportResponse& response) noexcept override {
		try {
			return Run(request, call, response);
		} catch (...) {
			response.result = Result::Unavailable;
			return !call.Cancelled();
		}
	}

private:
	bool Run(const HttpTransportRequest& request, HttpCall& call, HttpTransportResponse& response) {
		response = {};
		InternetHandle session(WinHttpOpen(options_.userAgent.empty() ? DefaultUserAgent : options_.userAgent.c_str(),
		                                   WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
		                                   WINHTTP_NO_PROXY_BYPASS, 0));
		if (!session) {
			response.result = LastError();
			return true;
		}
		const int timeout = static_cast<int>(request.timeoutMs);
		if (!WinHttpSetTimeouts(session.handle, timeout, timeout, timeout, timeout)) {
			response.result = LastError();
			return true;
		}
		InternetHandle connection(WinHttpConnect(session.handle, request.host.c_str(), request.port, 0));
		if (!connection) {
			response.result = LastError();
			return true;
		}
		const auto   method = static_cast<uint32_t>(request.method);
		const wchar_t* verb = method >= 1 && method <= Verbs.size() ? Verbs[method - 1] : nullptr;
		DWORD        flags  = WINHTTP_FLAG_REFRESH | WINHTTP_FLAG_SECURE;
		if (options_.plainHttpForTests) {
			flags &= ~static_cast<DWORD>(WINHTTP_FLAG_SECURE);
		}
		HINTERNET raw = WinHttpOpenRequest(connection.handle, verb, request.path.c_str(), nullptr, WINHTTP_NO_REFERER,
		                                   WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
		if (raw == nullptr) {
			response.result = LastError();
			return true;
		}
		// The record owns the request handle from here; cancel closes it.
		if (!call.Arm([raw] { WinHttpCloseHandle(raw); })) {
			WinHttpCloseHandle(raw);
			return false;
		}
		DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
		if (!WinHttpSetOption(raw, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy))) {
			response.result = LastError();
			call.Disarm();
			return !call.Cancelled();
		}
		const DWORD bodySize = static_cast<DWORD>(request.body.size());
		if (!WinHttpSendRequest(raw, request.headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : request.headers.c_str(),
		                        static_cast<DWORD>(request.headers.size()),
		                        request.body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<uint8_t*>(request.body.data()),
		                        bodySize, bodySize, 0) ||
		    !WinHttpReceiveResponse(raw, nullptr)) {
			const DWORD error = GetLastError();
			if (call.Cancelled()) {
				return false;
			}
			response.result = MapWinHttpError(error);
			call.Disarm();
			return true;
		}
		if (const Result status = QueryStatus(raw, response.statusCode); status != Result::Success) {
			response.result = status;
			call.Disarm();
			return !call.Cancelled();
		}
		if (const Result headers = QueryHeaders(raw, response.headers); headers != Result::Success) {
			response.result = headers;
			call.Disarm();
			return !call.Cancelled();
		}
		const bool deliver = ReadBody(raw, call, request.maxResponseSize, response);
		call.Disarm();
		return deliver;
	}

	static Result QueryStatus(HINTERNET request, uint32_t& status) {
		DWORD value = 0;
		DWORD size  = sizeof(value);
		if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
		                         &value, &size, WINHTTP_NO_HEADER_INDEX)) {
			return LastError();
		}
		status = value;
		return Result::Success;
	}

	static Result QueryHeaders(HINTERNET request, std::vector<std::pair<std::string, std::string>>& headers) {
		DWORD size = 0;
		WinHttpQueryHeaders(request, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, WINHTTP_NO_OUTPUT_BUFFER, &size,
		                    WINHTTP_NO_HEADER_INDEX);
		if (size < 2 || size > 0x100000) { // size - <
			return Result::NetworkError;
		}
		std::wstring buffer((size + 1) / 2, L'\0');
		if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, buffer.data(), &size,
		                         WINHTTP_NO_HEADER_INDEX)) {
			return LastError();
		}
		buffer.resize(size / 2);
		return ParseRawResponseHeaders(buffer, headers);
	}

	// Reads up to maxResponseSize + 1 bytes in chunks of at most
	// 0x4000. One byte too many keeps the first maxResponseSize bytes and
	// reports ResponseTooLarge. Returns false when the request was cancelled.
	static bool ReadBody(HINTERNET request, HttpCall& call, uint32_t maxResponseSize, HttpTransportResponse& response) {
		std::vector<uint8_t> chunk(0x4000);
		for (;;) {
			if (call.Cancelled()) {
				return false;
			}
			const size_t remaining = maxResponseSize > response.body.size() ? maxResponseSize - response.body.size() : 0;
			const DWORD  want      = static_cast<DWORD>(std::min<size_t>(remaining, 0x3fff) + 1);
			DWORD        read      = 0;
			if (!WinHttpReadData(request, chunk.data(), want, &read)) {
				const DWORD error = GetLastError();
				if (call.Cancelled()) {
					return false;
				}
				response.result = MapWinHttpError(error);
				return true;
			}
			if (read == 0) {
				response.result = Result::Success;
				return true;
			}
			if (read > remaining) {
				response.body.insert(response.body.end(), chunk.begin(), chunk.begin() + static_cast<ptrdiff_t>(remaining));
				response.result = Result::ResponseTooLarge;
				return true;
			}
			response.body.insert(response.body.end(), chunk.begin(), chunk.begin() + read);
		}
	}

	WinHttpTransportOptions options_;
};

}

Result ParseRawResponseHeaders(std::wstring_view raw, std::vector<std::pair<std::string, std::string>>& headers) {
	if (!raw.empty() && raw.back() == L'\0') {
		raw.remove_suffix(1);
	}
	while (!raw.empty()) {
		const size_t     end  = raw.find(L"\r\n");
		std::wstring_view line = raw.substr(0, end);
		raw.remove_prefix(end == std::wstring_view::npos ? raw.size() : end + 2);
		const size_t colon = line.find(L':');
		if (colon == std::wstring_view::npos || colon == 0) {
			continue; // status line, blank lines and lines starting with ':'
		}
		std::wstring_view name = line.substr(0, colon);
		while (!name.empty() && (name.back() == L' ' || name.back() == L'\t')) {
			name.remove_suffix(1); // the name is trimmed on the right only
		}
		const std::wstring_view value       = Trim(line.substr(colon + 1));
		std::string             narrowName  = Narrow(name);
		std::string             narrowValue = Narrow(value);
		if (narrowName.empty() || (!value.empty() && narrowValue.empty())) {
			return Result::NetworkError; // blank name or invalid UTF-16 fails the whole response
		}
		headers.emplace_back(std::move(narrowName), std::move(narrowValue));
	}
	return Result::Success;
}

std::unique_ptr<HttpTransport> MakeWinHttpTransport(WinHttpTransportOptions options) {
	return std::make_unique<WinHttpTransport>(std::move(options));
}

HttpTransport& DefaultHttpTransport() {
	static WinHttpTransport transport {WinHttpTransportOptions {}};
	return transport;
}

}
