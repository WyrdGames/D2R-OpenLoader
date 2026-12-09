// HttpService tests. Service logic runs against FakeTransport; the WinHTTP
// transport runs against a plain HTTP loopback server in this process, with
// the test-only plainHttpForTests option (the service still sees https://).
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winhttp.h>

#include "frontend_test.h"

#include <openloader/frontend/http.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include FIXTURE_PATHS_HEADER

using namespace openloader::frontend;
using namespace openloader::frontend::test;
using openloader::core::OwnerState;
using D2RL::Http::Result;
namespace Http = D2RL::Http;

namespace {

using namespace std::chrono_literals;

template <typename Predicate>
bool WaitFor(Predicate predicate, std::chrono::milliseconds timeout = 10s) {
	const auto deadline = std::chrono::steady_clock::now() + timeout;
	while (!predicate()) {
		if (std::chrono::steady_clock::now() > deadline) {
			return false;
		}
		std::this_thread::sleep_for(5ms);
	}
	return true;
}

// Scripted transport. Blocking requests wait until Release or until the
// record aborts them through the armed close routine.
struct FakeTransport final : HttpTransport {
	std::mutex                         mutex;
	std::condition_variable            changed;
	std::vector<HttpTransportRequest>  requests;
	bool                               block    = false;
	bool                               released = false;
	size_t                             aborted  = 0;
	size_t                             running  = 0;
	HttpTransportResponse              canned;

	FakeTransport() {
		canned.result     = Result::Success;
		canned.statusCode = 200;
		canned.headers    = {{"Content-Type", "text/plain"}, {"X-Test", "yes"}};
		canned.body       = {'h', 'e', 'l', 'l', 'o'};
	}

	bool Execute(const HttpTransportRequest& request, HttpCall& call, HttpTransportResponse& response) noexcept override {
		std::unique_lock lock(mutex);
		requests.push_back(request);
		++running;
		changed.notify_all();
		if (block) {
			auto abortFlag = std::make_shared<bool>(false);
			lock.unlock();
			const bool armed = call.Arm([this, abortFlag] {
				std::lock_guard inner(mutex);
				*abortFlag = true;
				changed.notify_all();
			});
			lock.lock();
			if (!armed) {
				--running;
				return false;
			}
			changed.wait(lock, [&] { return released || *abortFlag; });
			if (*abortFlag) {
				++aborted;
				--running;
				changed.notify_all();
				return false;
			}
		}
		response = canned;
		--running;
		changed.notify_all();
		return true;
	}

	void Release() {
		std::lock_guard lock(mutex);
		released = true;
		changed.notify_all();
	}
	size_t Running() {
		std::lock_guard lock(mutex);
		return running;
	}
	size_t Aborted() {
		std::lock_guard lock(mutex);
		return aborted;
	}
	size_t Count() {
		std::lock_guard lock(mutex);
		return requests.size();
	}
};

// Collects callback invocations.
struct Responses {
	struct Entry {
		Http::RequestHandle                              request = 0;
		Result                                           result  = Result::Unavailable;
		uint32_t                                         status  = 0;
		uint32_t                                         size    = 0;
		std::vector<std::pair<std::string, std::string>> headers;
		std::string                                      body;
		DWORD                                            thread  = 0;
		const D2RL::PluginContext*                       context = nullptr;
	};
	std::mutex         mutex;
	std::vector<Entry> entries;
	std::atomic<int>   sleepMs {0};
	std::atomic<int>   entered {0}; // callbacks that started (before their sleep)

	size_t Count() {
		std::lock_guard lock(mutex);
		return entries.size();
	}
	Entry At(size_t index) {
		std::lock_guard lock(mutex);
		return entries.at(index);
	}

	static void __cdecl Callback(const D2RL::PluginContext* context, const Http::Response* response, void* userData) noexcept {
		auto* self = static_cast<Responses*>(userData);
		self->entered.fetch_add(1);
		if (const int delay = self->sleepMs.load(); delay > 0) {
			std::this_thread::sleep_for(std::chrono::milliseconds(delay));
		}
		Entry entry;
		entry.request = response->request;
		entry.result  = response->result;
		entry.status  = response->statusCode;
		entry.size    = response->structSize;
		for (uint32_t i = 0; i < response->headerCount; ++i) {
			entry.headers.emplace_back(response->headers[i].name, response->headers[i].value);
		}
		if (response->bodySize != 0) {
			entry.body.assign(static_cast<const char*>(response->body), response->bodySize);
		}
		entry.thread  = GetCurrentThreadId();
		entry.context = context;
		std::lock_guard lock(self->mutex);
		self->entries.push_back(std::move(entry));
	}

	static void __cdecl Faulting(const D2RL::PluginContext*, const Http::Response*, void*) noexcept {
		*static_cast<volatile int*>(nullptr) = 1;
	}
};

Http::Request MakeRequest(const char* url, Http::Method method = Http::Method::Get) {
	return Http::Request {
		.structSize      = Http::RequestSize,
		.flags           = 0,
		.method          = method,
		.timeoutMs       = 0,
		.url             = url,
		.headerCount     = 0,
		.bodySize        = 0,
		.headers         = nullptr,
		.body            = nullptr,
		.maxResponseSize = 0,
		.reserved        = 0,
	};
}

const D2RL::HttpService& QueryTable(openloader::core::Core& core, const D2RL::PluginContext* context) {
	const void* table = nullptr;
	CHECK(core.Services().Query(context, D2RL::ServiceId::Http, 1, &table) == D2RL::ServiceQueryResult::Success);
	CHECK(table != nullptr);
	return *static_cast<const D2RL::HttpService*>(table);
}

// One-request-per-connection HTTP/1.1 server on 127.0.0.1.
class LoopbackServer {
public:
	struct Seen {
		std::string method;
		std::string path;
		std::map<std::string, std::string> headers;
		std::string body;
	};

	LoopbackServer() {
		WSADATA data {};
		CHECK(WSAStartup(MAKEWORD(2, 2), &data) == 0);
		listener_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		CHECK(listener_ != INVALID_SOCKET);
		sockaddr_in address {};
		address.sin_family      = AF_INET;
		address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		address.sin_port        = 0;
		CHECK(bind(listener_, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
		int length = sizeof(address);
		CHECK(getsockname(listener_, reinterpret_cast<sockaddr*>(&address), &length) == 0);
		port_ = ntohs(address.sin_port);
		CHECK(listen(listener_, 64) == 0);
		thread_ = std::thread([this] { Serve(); });
	}

	~LoopbackServer() {
		Stop();
		WSACleanup();
	}

	void Stop() {
		if (stopping_.exchange(true)) {
			return;
		}
		{
			std::lock_guard lock(mutex_);
			releaseHold_ = true;
			changed_.notify_all();
		}
		closesocket(listener_);
		thread_.join();
		for (auto& worker : workers_) {
			worker.join();
		}
	}

	[[nodiscard]] uint16_t Port() const { return port_; }
	[[nodiscard]] std::string Url(const std::string& path) const {
		return "https://127.0.0.1:" + std::to_string(port_) + path;
	}
	std::vector<Seen> Requests() {
		std::lock_guard lock(mutex_);
		return seen_;
	}
	bool WaitForHold(size_t count) {
		std::unique_lock lock(mutex_);
		return changed_.wait_for(lock, 10s, [&] { return holding_ >= count; });
	}
	void ReleaseHold() {
		std::lock_guard lock(mutex_);
		releaseHold_ = true;
		changed_.notify_all();
	}

private:
	void Serve() {
		for (;;) {
			SOCKET client = accept(listener_, nullptr, nullptr);
			if (client == INVALID_SOCKET) {
				return;
			}
			workers_.emplace_back([this, client] { Handle(client); });
		}
	}

	static bool ReadRequest(SOCKET client, Seen& seen) {
		std::string data;
		char        buffer[4096];
		size_t      headerEnd = std::string::npos;
		while ((headerEnd = data.find("\r\n\r\n")) == std::string::npos) {
			const int received = recv(client, buffer, sizeof(buffer), 0);
			if (received <= 0) {
				return false;
			}
			data.append(buffer, static_cast<size_t>(received));
		}
		const std::string head = data.substr(0, headerEnd);
		std::string       body = data.substr(headerEnd + 4);
		size_t            lineEnd = head.find("\r\n");
		const std::string requestLine = head.substr(0, lineEnd);
		const size_t      space1      = requestLine.find(' ');
		const size_t      space2      = requestLine.find(' ', space1 + 1);
		seen.method = requestLine.substr(0, space1);
		seen.path   = requestLine.substr(space1 + 1, space2 - space1 - 1);
		size_t position = lineEnd == std::string::npos ? head.size() : lineEnd + 2;
		while (position < head.size()) {
			size_t      next = head.find("\r\n", position);
			std::string line = head.substr(position, next == std::string::npos ? std::string::npos : next - position);
			position         = next == std::string::npos ? head.size() : next + 2;
			const size_t colon = line.find(':');
			if (colon == std::string::npos) {
				continue;
			}
			std::string name = line.substr(0, colon);
			for (auto& c : name) {
				c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
			}
			std::string value = line.substr(colon + 1);
			while (!value.empty() && value.front() == ' ') {
				value.erase(0, 1);
			}
			seen.headers[name] = value;
		}
		const auto   lengthHeader = seen.headers.find("content-length");
		const size_t length       = lengthHeader != seen.headers.end() ? std::stoul(lengthHeader->second) : 0;
		while (body.size() < length) {
			const int received = recv(client, buffer, sizeof(buffer), 0);
			if (received <= 0) {
				return false;
			}
			body.append(buffer, static_cast<size_t>(received));
		}
		seen.body = body;
		return true;
	}

	static void Write(SOCKET client, int status, const char* reason, const std::string& body,
	                  const std::string& extraHeaders = {}) {
		std::string response = "HTTP/1.1 " + std::to_string(status) + " " + reason + "\r\n";
		response += "Content-Length: " + std::to_string(body.size()) + "\r\n";
		response += "Connection: close\r\n" + extraHeaders + "\r\n" + body;
		send(client, response.data(), static_cast<int>(response.size()), 0);
	}

	void HoldUntilClientCloses(SOCKET client) {
		for (;;) {
			{
				std::lock_guard lock(mutex_);
				if (releaseHold_) {
					return;
				}
			}
			fd_set readable;
			FD_ZERO(&readable);
			FD_SET(client, &readable);
			timeval wait {0, 100 * 1000};
			const int ready = select(0, &readable, nullptr, nullptr, &wait);
			if (ready < 0) {
				return;
			}
			if (ready > 0) {
				char      byte     = 0;
				const int received = recv(client, &byte, 1, 0);
				if (received <= 0) {
					return;
				}
			}
		}
	}

	void Handle(SOCKET client) {
		Seen seen;
		if (ReadRequest(client, seen)) {
			{
				std::lock_guard lock(mutex_);
				seen_.push_back(seen);
			}
			if (seen.path == "/get") {
				Write(client, 200, "OK", "hello", "X-Test:   padded value  \r\nX-Second: 2\r\n");
			} else if (seen.path == "/echo") {
				Write(client, 201, "Created", seen.body, "X-Method: " + seen.method + "\r\n");
			} else if (seen.path == "/missing") {
				Write(client, 404, "Not Found", "nope");
			} else if (seen.path == "/big") {
				Write(client, 200, "OK", std::string(40000, 'b'));
			} else if (seen.path == "/slow") {
				// Never answers: holds the connection until the client closes
				// it (WinHTTP gives up on its receive timeout) or the server stops.
				HoldUntilClientCloses(client);
			} else if (seen.path == "/redirect") {
				Write(client, 302, "Found", "", "Location: http://127.0.0.1:" + std::to_string(port_) + "/get\r\n");
			} else if (seen.path == "/hold") {
				std::unique_lock lock(mutex_);
				++holding_;
				changed_.notify_all();
				changed_.wait(lock, [this] { return releaseHold_; });
				lock.unlock();
				Write(client, 200, "OK", "held");
			} else {
				Write(client, 500, "Error", "unknown");
			}
		}
		shutdown(client, SD_SEND);
		closesocket(client);
	}

	SOCKET                   listener_ = INVALID_SOCKET;
	uint16_t                 port_     = 0;
	std::thread              thread_;
	std::vector<std::thread> workers_;
	std::atomic<bool>        stopping_ {false};
	std::mutex               mutex_;
	std::condition_variable  changed_;
	std::vector<Seen>        seen_;
	size_t                   holding_     = 0;
	bool                     releaseHold_ = false;
};

const std::string* FindHeader(const std::vector<std::pair<std::string, std::string>>& headers, const char* name) {
	for (const auto& [key, value] : headers) {
		if (_stricmp(key.c_str(), name) == 0) {
			return &value;
		}
	}
	return nullptr;
}

}

FRONTEND_TEST(http_table) {
	Host          host;
	FakeTransport transport;
	HttpProvider  provider(transport);
	CHECK(provider.AttachTo(*host.core));
	FakeOwner owner(*host.core, "http.table");
	const auto& table = QueryTable(*host.core, &owner.context);
	CHECK(table.serviceSize == 0x18);
	CHECK(table.serviceVersion == 1);
	CHECK(D2RL::HasHttpServiceField(&table, D2RL::HttpServiceRequiredSize));
	CHECK(table.send != nullptr && table.cancel != nullptr);
	const void* other = nullptr;
	CHECK(host.core->Services().Query(&owner.context, D2RL::ServiceId::Http, 2, &other) ==
	      D2RL::ServiceQueryResult::UnsupportedVersion);
	provider.Detach();
	CHECK(host.core->Services().Query(&owner.context, D2RL::ServiceId::Http, 1, &other) == D2RL::ServiceQueryResult::Unavailable);
	// A table captured earlier answers Unavailable once detached.
	Http::RequestHandle handle = 7;
	const auto          request = MakeRequest("https://example.invalid/");
	CHECK(table.send(&owner.context, &request, Responses::Callback, nullptr, &handle) == Result::Unavailable);
	CHECK(handle == 0);
}

FRONTEND_TEST(http_send_validation) {
	Host          host;
	FakeTransport transport;
	HttpProvider  provider(transport);
	CHECK(provider.AttachTo(*host.core));
	FakeOwner   owner(*host.core, "http.validation");
	const auto& table = QueryTable(*host.core, &owner.context);
	Responses   responses;
	const auto  ctx = &owner.context;
	auto        cb  = Responses::Callback;

	Http::RequestHandle handle  = 99;
	auto                request = MakeRequest("https://example.test/a");
	CHECK(table.send(nullptr, &request, cb, &responses, &handle) == Result::InvalidArgument && handle == 99);
	CHECK(table.send(ctx, nullptr, cb, &responses, &handle) == Result::InvalidArgument);
	CHECK(table.send(ctx, &request, nullptr, &responses, &handle) == Result::InvalidArgument);
	CHECK(table.send(ctx, &request, cb, &responses, nullptr) == Result::InvalidArgument);
	CHECK(handle == 99);

	auto expect = [&](Http::Request value, Result result) {
		handle = 99;
		CHECK(table.send(ctx, &value, cb, &responses, &handle) == result);
		CHECK(handle == 0);
	};
	auto r = request;
	r.structSize = Http::RequestSize - 1;
	expect(r, Result::InvalidArgument);
	r = request, r.flags = 1;
	expect(r, Result::Unsupported);
	r = request, r.reserved = 1;
	expect(r, Result::Unsupported);
	// flags are checked before the method.
	r = request, r.flags = 1, r.method = static_cast<Http::Method>(0);
	expect(r, Result::Unsupported);
	r = request, r.method = static_cast<Http::Method>(0);
	expect(r, Result::InvalidArgument);
	r = request, r.method = static_cast<Http::Method>(7);
	expect(r, Result::InvalidArgument);
	r = request, r.timeoutMs = 0x80000000U;
	expect(r, Result::InvalidArgument);
	r = request, r.maxResponseSize = Http::MaxResponseSize + 1;
	expect(r, Result::InvalidArgument);
	r = request, r.bodySize = Http::MaxRequestBodySize + 1, r.body = "x";
	expect(r, Result::InvalidArgument);
	r = request, r.headerCount = Http::MaxHeaderCount + 1;
	expect(r, Result::InvalidArgument);
	r = request, r.headerCount = 1, r.headers = nullptr;
	expect(r, Result::InvalidArgument);
	r = request, r.bodySize = 1, r.body = nullptr;
	expect(r, Result::InvalidArgument);
	r = request, r.url = nullptr;
	expect(r, Result::InvalidArgument);
	r = request, r.url = "";
	expect(r, Result::InvalidArgument);
	r = request, r.url = "http://example.test/";
	expect(r, Result::Unsupported);
	const Http::Header bad {"Bad Name", "v"};
	r = request, r.headerCount = 1, r.headers = &bad;
	expect(r, Result::InvalidArgument);
	CHECK(transport.Count() == 0);

	// Limits at the edge are accepted, and zero selects the defaults.
	const Http::Header good {"X-Ok", ""};
	r = request, r.timeoutMs = 0x7fffffff, r.maxResponseSize = Http::MaxResponseSize, r.headerCount = 1, r.headers = &good;
	r.method = Http::Method::Head;
	handle   = 0;
	CHECK(table.send(ctx, &r, cb, &responses, &handle) == Result::Success && handle != 0);
	CHECK(WaitFor([&] { return responses.Count() == 1; }));
	CHECK(table.send(ctx, &request, cb, &responses, &handle) == Result::Success);
	CHECK(WaitFor([&] { return responses.Count() == 2; }));
	CHECK(transport.requests[0].timeoutMs == 0x7fffffffU);
	CHECK(transport.requests[0].maxResponseSize == Http::MaxResponseSize);
	CHECK(transport.requests[0].headers == L"X-Ok: \r\n");
	CHECK(transport.requests[0].method == Http::Method::Head);
	CHECK(transport.requests[1].timeoutMs == Http::DefaultTimeoutMs);
	CHECK(transport.requests[1].maxResponseSize == Http::DefaultMaxResponseSize);
	CHECK(transport.requests[1].host == L"example.test" && transport.requests[1].port == 443);
	CHECK(transport.requests[1].path == L"/a");
}

FRONTEND_TEST(http_url_rules) {
	HttpTransportRequest out;
	CHECK(ParseHttpsUrl(nullptr, out) == Result::InvalidArgument);
	CHECK(ParseHttpsUrl("", out) == Result::InvalidArgument);
	std::string longest = "https://h/" + std::string(Http::MaxUrlSize - 10, 'a');
	CHECK(longest.size() == Http::MaxUrlSize);
	CHECK(ParseHttpsUrl(longest.c_str(), out) == Result::Success);
	longest += 'a';
	CHECK(ParseHttpsUrl(longest.c_str(), out) == Result::InvalidArgument);
	CHECK(ParseHttpsUrl("http://example.test/", out) == Result::Unsupported);
	CHECK(ParseHttpsUrl("ftp://example.test/", out) == Result::Unsupported);
	CHECK(ParseHttpsUrl("not a url", out) == Result::Unsupported);
	CHECK(ParseHttpsUrl("https://user:pw@example.test/", out) == Result::Unsupported);
	CHECK(ParseHttpsUrl("https://user@example.test/", out) == Result::Unsupported);
	CHECK(ParseHttpsUrl("https:///path", out) == Result::Unsupported);
	CHECK(ParseHttpsUrl("https://example.test:0/", out) == Result::Unsupported);
	CHECK(ParseHttpsUrl("https://\xff\xfe/", out) == Result::Unsupported);

	out = {};
	CHECK(ParseHttpsUrl("https://example.test", out) == Result::Success);
	CHECK(out.host == L"example.test" && out.port == 443 && out.path == L"/");
	out = {};
	CHECK(ParseHttpsUrl("https://Example.test:8443/a/b?x=1&y=2#frag", out) == Result::Success);
	CHECK(out.port == 8443 && out.path == L"/a/b?x=1&y=2");
	out = {};
	CHECK(ParseHttpsUrl("HTTPS://example.test/#only", out) == Result::Success);
	CHECK(out.path == L"/");
}

FRONTEND_TEST(http_header_rules) {
	size_t       total = 0;
	std::wstring headers;
	CHECK(AppendRequestHeader(nullptr, "v", total, headers) == Result::InvalidArgument);
	CHECK(AppendRequestHeader("", "v", total, headers) == Result::InvalidArgument);
	CHECK(AppendRequestHeader("X", nullptr, total, headers) == Result::InvalidArgument);
	const std::string name256(256, 'n');
	const std::string name257(257, 'n');
	CHECK(AppendRequestHeader(name257.c_str(), "v", total, headers) == Result::InvalidArgument);
	const std::string value16k(Http::MaxHeaderValueSize, 'v');
	const std::string value16k1(Http::MaxHeaderValueSize + 1, 'v');
	CHECK(AppendRequestHeader("X", value16k1.c_str(), total, headers) == Result::InvalidArgument);
	for (const char* invalid : {"A B", "A:B", "A\"", "A(", "A/", "A@", "\xc3\xa9"}) {
		CHECK(AppendRequestHeader(invalid, "v", total, headers) == Result::InvalidArgument);
	}
	CHECK(AppendRequestHeader("X", "a\rb", total, headers) == Result::InvalidArgument);
	CHECK(AppendRequestHeader("X", "a\nb", total, headers) == Result::InvalidArgument);
	CHECK(total == 0 && headers.empty());

	CHECK(AppendRequestHeader("!#$%&'*+-.^_`|~09azAZ", "x", total, headers) == Result::Success);
	CHECK(total == 21 + 1 + 4);
	total   = 0;
	headers = L"";
	CHECK(AppendRequestHeader(name256.c_str(), value16k.c_str(), total, headers) == Result::Success);
	CHECK(AppendRequestHeader("U", "caf\xc3\xa9", total, headers) == Result::Success);
	CHECK(headers.ends_with(L"U: café\r\n"));
	CHECK(AppendRequestHeader("U", "\xff", total, headers) == Result::InvalidArgument);

	// 1 MiB covers name + value + 4 per header.
	total = 0;
	headers.clear();
	const std::string value(Http::MaxHeaderValueSize, 'v');
	size_t accepted = 0;
	while (AppendRequestHeader("X", value.c_str(), total, headers) == Result::Success) {
		++accepted;
	}
	CHECK(accepted == Http::MaxRequestHeaderSize / (1 + Http::MaxHeaderValueSize + 4));

	// Through send: the 64th 16 KiB header crosses the limit.
	Host          host;
	FakeTransport transport;
	HttpProvider  provider(transport);
	CHECK(provider.AttachTo(*host.core));
	FakeOwner                 owner(*host.core, "http.headers");
	const auto&               table = QueryTable(*host.core, &owner.context);
	std::vector<Http::Header> many(Http::MaxHeaderCount, Http::Header {"X", value.c_str()});
	auto                      request = MakeRequest("https://example.test/");
	request.headers                   = many.data();
	request.headerCount               = static_cast<uint32_t>(accepted);
	Http::RequestHandle handle        = 0;
	Responses           responses;
	CHECK(table.send(&owner.context, &request, Responses::Callback, &responses, &handle) == Result::Success);
	request.headerCount = static_cast<uint32_t>(accepted + 1);
	CHECK(table.send(&owner.context, &request, Responses::Callback, &responses, &handle) == Result::InvalidArgument);
	CHECK(WaitFor([&] { return responses.Count() == 1; }));
}

FRONTEND_TEST(http_owner_state) {
	Host          host;
	FakeTransport transport;
	HttpProvider  provider(transport);
	CHECK(provider.AttachTo(*host.core));
	FakeOwner   loading(*host.core, "http.loading", false);
	FakeOwner   published(*host.core, "http.published");
	const auto& table   = QueryTable(*host.core, &published.context);
	auto        request = MakeRequest("https://example.test/");
	Responses   responses;

	Http::RequestHandle handle = 5;
	// Loading owners cannot send; the owner check comes before request checks.
	auto broken       = request;
	broken.structSize = 0;
	CHECK(table.send(&loading.context, &broken, Responses::Callback, &responses, &handle) == Result::OwnerInactive);
	CHECK(handle == 0);
	D2RL::PluginContext stranger = published.context;
	CHECK(table.send(&stranger, &request, Responses::Callback, &responses, &handle) == Result::OwnerInactive);

	CHECK(table.send(&published.context, &request, Responses::Callback, &responses, &handle) == Result::Success);
	CHECK(WaitFor([&] { return responses.Count() == 1; }));

	// A quiesced owner cannot send, but cancel still resolves it.
	CHECK(host.core->Owners().QuiescePublished(published.key));
	CHECK(table.send(&published.context, &request, Responses::Callback, &responses, &handle) == Result::OwnerInactive);
	CHECK(table.cancel(&published.context, 12345) == Result::NotFound);
	CHECK(table.cancel(&stranger, 12345) == Result::OwnerInactive);
	CHECK(table.cancel(nullptr, 1) == Result::InvalidArgument);
	CHECK(table.cancel(&published.context, 0) == Result::InvalidArgument);
}

FRONTEND_TEST(http_delivery) {
	Host          host;
	FakeTransport transport;
	HttpProvider  provider(transport);
	CHECK(provider.AttachTo(*host.core));
	FakeOwner   owner(*host.core, "http.delivery");
	const auto& table = QueryTable(*host.core, &owner.context);
	Responses   responses;

	const char         body[] = {'a', '\0', 'b'};
	const Http::Header headers[] {{"Accept", "text/plain"}, {"X-Value", ""}};
	auto               request = MakeRequest("https://example.test/upload?q=1", Http::Method::Post);
	request.body               = body;
	request.bodySize           = sizeof(body);
	request.headers            = headers;
	request.headerCount        = 2;
	Http::RequestHandle first  = 0;
	Http::RequestHandle second = 0;
	CHECK(table.send(&owner.context, &request, Responses::Callback, &responses, &first) == Result::Success);
	CHECK(table.send(&owner.context, &request, Responses::Callback, &responses, &second) == Result::Success);
	CHECK(first != 0 && second > first);
	CHECK(WaitFor([&] { return responses.Count() == 2; }));
	CHECK(provider.WaitForWorkers(5000));
	CHECK(provider.RecordCount() == 0);

	const auto entry = responses.At(0);
	CHECK(entry.size == Http::ResponseSize);
	CHECK(entry.request == first || entry.request == second);
	CHECK(entry.result == Result::Success && entry.status == 200);
	CHECK(entry.body == "hello");
	CHECK(entry.headers.size() == 2 && *FindHeader(entry.headers, "X-Test") == "yes");
	CHECK(entry.thread != GetCurrentThreadId());
	CHECK(entry.context == &owner.context);
	CHECK(transport.requests[0].body == std::vector<uint8_t>({'a', '\0', 'b'}));
	CHECK(transport.requests[0].headers == L"Accept: text/plain\r\nX-Value: \r\n");
	CHECK(transport.requests[0].method == Http::Method::Post);
	CHECK(transport.requests[0].path == L"/upload?q=1");

	// A finished request is gone.
	CHECK(table.cancel(&owner.context, first) == Result::NotFound);

	// Empty headers and body arrive as null pointers with zero counts.
	transport.canned.headers.clear();
	transport.canned.body.clear();
	transport.canned.result     = Result::NetworkError;
	transport.canned.statusCode = 0;
	CHECK(table.send(&owner.context, &request, Responses::Callback, &responses, &first) == Result::Success);
	CHECK(WaitFor([&] { return responses.Count() == 3; }));
	const auto failed = responses.At(2);
	CHECK(failed.result == Result::NetworkError && failed.headers.empty() && failed.body.empty());
}

FRONTEND_TEST(http_cancel) {
	Host          host;
	FakeTransport transport;
	transport.block = true;
	HttpProvider provider(transport);
	CHECK(provider.AttachTo(*host.core));
	FakeOwner   owner(*host.core, "http.cancel");
	FakeOwner   other(*host.core, "http.other");
	const auto& table   = QueryTable(*host.core, &owner.context);
	auto        request = MakeRequest("https://example.test/");
	Responses   responses;

	Http::RequestHandle handle = 0;
	CHECK(table.send(&owner.context, &request, Responses::Callback, &responses, &handle) == Result::Success);
	CHECK(WaitFor([&] { return transport.Running() == 1; }));
	CHECK(table.cancel(&other.context, handle) == Result::OwnerMismatch);
	CHECK(table.cancel(&owner.context, handle + 1000) == Result::NotFound);
	CHECK(table.cancel(&owner.context, handle) == Result::Success);
	CHECK(WaitFor([&] { return transport.Aborted() == 1; }));
	CHECK(provider.WaitForWorkers(5000));
	CHECK(table.cancel(&owner.context, handle) == Result::NotFound);
	CHECK(responses.Count() == 0);
	CHECK(provider.RecordCount() == 0);
}

FRONTEND_TEST(http_cancel_busy_during_callback) {
	Host          host;
	FakeTransport transport;
	HttpProvider  provider(transport);
	CHECK(provider.AttachTo(*host.core));
	FakeOwner   owner(*host.core, "http.busy");
	const auto& table   = QueryTable(*host.core, &owner.context);
	auto        request = MakeRequest("https://example.test/");
	Responses   responses;
	responses.sleepMs = 500;

	Http::RequestHandle handle = 0;
	CHECK(table.send(&owner.context, &request, Responses::Callback, &responses, &handle) == Result::Success);
	CHECK(WaitFor([&] { return transport.Count() == 1; }));
	CHECK(WaitFor([&] { return table.cancel(&owner.context, handle) == Result::Busy; }));
	CHECK(WaitFor([&] { return responses.Count() == 1; }));
	CHECK(provider.WaitForWorkers(5000));
	CHECK(table.cancel(&owner.context, handle) == Result::NotFound);
}

FRONTEND_TEST(http_limits) {
	Host          host;
	FakeTransport transport;
	transport.block = true;
	HttpProvider provider(transport);
	CHECK(provider.AttachTo(*host.core));
	std::vector<std::unique_ptr<FakeOwner>> owners;
	for (int i = 0; i < 9; ++i) {
		owners.push_back(std::make_unique<FakeOwner>(*host.core, "http.limit" + std::to_string(i)));
	}
	const auto& table   = QueryTable(*host.core, &owners[0]->context);
	auto        request = MakeRequest("https://example.test/");
	Responses   responses;
	Http::RequestHandle handle = 0;
	for (size_t i = 0; i < HttpProvider::MaxRequestsPerOwner; ++i) {
		CHECK(table.send(&owners[0]->context, &request, Responses::Callback, &responses, &handle) == Result::Success);
	}
	handle = 3;
	CHECK(table.send(&owners[0]->context, &request, Responses::Callback, &responses, &handle) == Result::Busy);
	CHECK(handle == 0);
	for (int o = 1; o < 8; ++o) {
		for (size_t i = 0; i < HttpProvider::MaxRequestsPerOwner; ++i) {
			CHECK(table.send(&owners[o]->context, &request, Responses::Callback, &responses, &handle) == Result::Success);
		}
	}
	CHECK(provider.RecordCount() == HttpProvider::MaxRequests);
	CHECK(table.send(&owners[8]->context, &request, Responses::Callback, &responses, &handle) == Result::Busy);
	transport.Release();
	CHECK(WaitFor([&] { return responses.Count() == HttpProvider::MaxRequests; }, 30s));
	CHECK(provider.WaitForWorkers(10000));
	CHECK(table.send(&owners[8]->context, &request, Responses::Callback, &responses, &handle) == Result::Success);
	CHECK(WaitFor([&] { return responses.Count() == HttpProvider::MaxRequests + 1; }));
}

FRONTEND_TEST(http_owner_quiesce) {
	Host          host;
	FakeTransport transport;
	transport.block = true;
	HttpProvider provider(transport);
	CHECK(provider.AttachTo(*host.core));
	FakeOwner   owner(*host.core, "http.quiesce");
	FakeOwner   bystander(*host.core, "http.bystander");
	const auto& table   = QueryTable(*host.core, &owner.context);
	auto        request = MakeRequest("https://example.test/");
	Responses   responses;
	Http::RequestHandle handle = 0;
	CHECK(table.send(&owner.context, &request, Responses::Callback, &responses, &handle) == Result::Success);
	CHECK(table.send(&owner.context, &request, Responses::Callback, &responses, &handle) == Result::Success);
	CHECK(table.send(&bystander.context, &request, Responses::Callback, &responses, &handle) == Result::Success);
	CHECK(WaitFor([&] { return transport.Running() == 3; }));

	// Quiesce cancels the owner's requests but keeps their records until the
	// workers finish; the bystander is untouched.
	CHECK(host.core->Owners().QuiescePublished(owner.key));
	CHECK(WaitFor([&] { return transport.Aborted() == 2; }));
	CHECK(transport.Running() == 1);
	transport.Release();
	CHECK(WaitFor([&] { return responses.Count() == 1; }));
	CHECK(provider.WaitForWorkers(5000));
	CHECK(responses.At(0).context == &bystander.context);
	CHECK(provider.RecordCount() == 0);
}

FRONTEND_TEST(http_owner_finalize_waits_for_callback) {
	Host          host;
	FakeTransport transport;
	transport.block = true;
	HttpProvider provider(transport);
	CHECK(provider.AttachTo(*host.core));
	FakeOwner   owner(*host.core, "http.finalize");
	const auto& table   = QueryTable(*host.core, &owner.context);
	auto        request = MakeRequest("https://example.test/");
	Responses   responses;
	responses.sleepMs          = 400;
	Http::RequestHandle handle = 0;
	CHECK(table.send(&owner.context, &request, Responses::Callback, &responses, &handle) == Result::Success);
	CHECK(table.send(&owner.context, &request, Responses::Callback, &responses, &handle) == Result::Success);
	CHECK(WaitFor([&] { return transport.Running() == 2; }));
	// Release one request into its callback, then tear the owner down: drain
	// waits for the callback's owner use, and the other request never calls back.
	{
		std::lock_guard lock(transport.mutex);
		transport.block    = false;
		transport.released = true;
		transport.changed.notify_all();
	}
	CHECK(WaitFor([&] { return transport.Running() == 0; }));
	// Drain only once a callback is inside the plugin (holding its owner use).
	// Draining as soon as the transports returned raced the workers: on a busy
	// runner drain could win before any callback began, and none was delivered.
	CHECK(WaitFor([&] { return responses.entered.load() >= 1; }));
	CHECK(host.core->Owners().Drain(owner.key));
	CHECK(host.core->Owners().Finalize(owner.key));
	// Drain waited for the started callback (it sleeps 400 ms) to return.
	CHECK(responses.Count() >= 1);
	CHECK(responses.Count() == static_cast<size_t>(responses.entered.load()));
	CHECK(provider.WaitForWorkers(5000));
	CHECK(provider.RecordCount() == 0);
	// Both requests ran their transport; at most the callbacks already started
	// before drain were delivered, never after finalize.
	const size_t delivered = responses.Count();
	std::this_thread::sleep_for(100ms);
	CHECK(responses.Count() == delivered);
}

FRONTEND_TEST(http_callback_fault) {
	Host          host;
	FakeTransport transport;
	HttpProvider  provider(transport);
	CHECK(provider.AttachTo(*host.core));
	FakeOwner   owner(*host.core, "http.fault");
	const auto& table   = QueryTable(*host.core, &owner.context);
	auto        request = MakeRequest("https://example.test/");
	Http::RequestHandle handle = 0;
	CHECK(table.send(&owner.context, &request, Responses::Faulting, nullptr, &handle) == Result::Success);
	CHECK(WaitFor([&] { return host.log.Contains("Plugin 'http.fault' HTTPS response callback raised a structured exception."); }));
	CHECK(WaitFor([&] { return host.log.Contains("faulted in an HTTPS response callback"); }));
	CHECK(provider.WaitForWorkers(5000));
}

FRONTEND_TEST(http_detach_stops_workers) {
	Host          host;
	FakeTransport transport;
	transport.block = true;
	FakeOwner owner(*host.core, "http.detach");
	{
		HttpProvider provider(transport);
		CHECK(provider.AttachTo(*host.core));
		const auto& table   = QueryTable(*host.core, &owner.context);
		auto        request = MakeRequest("https://example.test/");
		Responses   responses;
		Http::RequestHandle handle = 0;
		for (int i = 0; i < 4; ++i) {
			CHECK(table.send(&owner.context, &request, Responses::Callback, &responses, &handle) == Result::Success);
		}
		CHECK(WaitFor([&] { return transport.Running() == 4; }));
	}
	CHECK(transport.Aborted() == 4);
	CHECK(transport.Running() == 0);
}

FRONTEND_TEST(http_error_mapping) {
	CHECK(MapWinHttpError(ERROR_WINHTTP_TIMEOUT) == Result::Timeout);
	for (uint32_t tls : {12037U, 12038U, 12044U, 12045U, 12057U, 12157U, 12169U, 12170U, 12175U, 12179U}) {
		CHECK(MapWinHttpError(tls) == Result::TlsError);
	}
	for (uint32_t net : {12007U, 12029U, 12030U, 12017U, 12039U, 12158U, 0U, 5U}) {
		CHECK(MapWinHttpError(net) == Result::NetworkError);
	}
}

FRONTEND_TEST(http_response_header_parsing) {
	std::vector<std::pair<std::string, std::string>> headers;
	CHECK(ParseRawResponseHeaders(
	          L"HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nX-Pad: \t a b \t\r\n:novalue\r\nX-Empty:\r\nbroken line\r\n\r\n",
	          headers) == Result::Success);
	CHECK(headers.size() == 3);
	CHECK(headers[0].first == "Content-Type" && headers[0].second == "text/html");
	CHECK(headers[1].first == "X-Pad" && headers[1].second == "a b");
	CHECK(headers[2].first == "X-Empty" && headers[2].second.empty());
}

// Response headers: the name keeps leading blanks, a trailing NUL is dropped, and a
// blank name or invalid UTF-16 fails the whole response with NetworkError.
FRONTEND_TEST(http_response_header_parsing_reference) {
	std::vector<std::pair<std::string, std::string>> headers;
	CHECK(ParseRawResponseHeaders(std::wstring_view(L" Lead \t: x \r\nB:y\0", 17), headers) == Result::Success);
	CHECK(headers.size() == 2);
	CHECK(headers[0].first == " Lead" && headers[0].second == "x");
	CHECK(headers[1].first == "B" && headers[1].second == "y");

	headers.clear();
	CHECK(ParseRawResponseHeaders(L"A: 1\r\n \t: x\r\nC: 3\r\n", headers) == Result::NetworkError);
	CHECK(headers.size() == 1 && headers[0].first == "A");

	headers.clear();
	CHECK(ParseRawResponseHeaders(L"A: \xd800\r\n", headers) == Result::NetworkError);
	CHECK(headers.empty());

	headers.clear();
	CHECK(ParseRawResponseHeaders(L"\xdc00: x\r\n", headers) == Result::NetworkError);
}

namespace {

struct WinHttpFixture {
	LoopbackServer                 server;
	std::unique_ptr<HttpTransport> transport;
	Host                           host;
	HttpProvider                   provider;
	FakeOwner                      owner {*host.core, "http.loopback"};
	Responses                      responses;

	explicit WinHttpFixture(std::wstring userAgent = {})
	    : transport(MakeWinHttpTransport({.plainHttpForTests = true, .userAgent = std::move(userAgent)})), provider {*transport} {
		CHECK(provider.AttachTo(*host.core));
	}
	~WinHttpFixture() {
		server.ReleaseHold();
		provider.Detach();
	}

	Responses::Entry Run(Http::Request request) {
		const auto&         table  = QueryTable(*host.core, &owner.context);
		Http::RequestHandle handle = 0;
		const size_t        before = responses.Count();
		CHECK(table.send(&owner.context, &request, Responses::Callback, &responses, &handle) == Result::Success);
		CHECK(WaitFor([&] { return responses.Count() == before + 1; }, 20s));
		const auto entry = responses.At(before);
		CHECK(entry.request == handle);
		return entry;
	}
};

}

FRONTEND_TEST(http_winhttp_get) {
	WinHttpFixture f;
	const auto     url = f.server.Url("/get");
	const Http::Header header {"X-Client", "fixture"};
	auto           request = MakeRequest(url.c_str());
	request.headers        = &header;
	request.headerCount    = 1;
	const auto entry       = f.Run(request);
	CHECK(entry.result == Result::Success);
	CHECK(entry.status == 200);
	CHECK(entry.body == "hello");
	CHECK(FindHeader(entry.headers, "X-Test") != nullptr && *FindHeader(entry.headers, "X-Test") == "padded value");
	CHECK(*FindHeader(entry.headers, "X-Second") == "2");
	CHECK(*FindHeader(entry.headers, "Content-Length") == "5");
	const auto seen = f.server.Requests();
	CHECK(seen.size() == 1 && seen[0].method == "GET" && seen[0].path == "/get");
	CHECK(seen[0].headers.at("x-client") == "fixture");
	CHECK(seen[0].headers.at("user-agent") == "D2R-OpenLoader/0.1");
	// WINHTTP_FLAG_REFRESH sends no-cache.
	CHECK(seen[0].headers.count("pragma") == 1 || seen[0].headers.count("cache-control") == 1);
}

FRONTEND_TEST(http_winhttp_user_agent_override) {
	WinHttpFixture f(L"Legacy-Agent/4");
	const auto     url   = f.server.Url("/get");
	const auto     entry = f.Run(MakeRequest(url.c_str()));
	CHECK(entry.result == Result::Success && entry.status == 200);
	const auto seen = f.server.Requests();
	CHECK(seen.size() == 1 && seen[0].headers.at("user-agent") == "Legacy-Agent/4");
}

FRONTEND_TEST(http_winhttp_post) {
	WinHttpFixture f;
	const auto     url = f.server.Url("/echo");
	std::string    body(70000, 'p');
	body[3]         = '\0';
	auto request    = MakeRequest(url.c_str(), Http::Method::Post);
	request.body    = body.data();
	request.bodySize = static_cast<uint32_t>(body.size());
	auto entry       = f.Run(request);
	CHECK(entry.result == Result::Success && entry.status == 201);
	CHECK(entry.body == body);
	CHECK(*FindHeader(entry.headers, "X-Method") == "POST");
	for (auto method : {Http::Method::Put, Http::Method::Patch, Http::Method::Delete}) {
		request.method = method;
		entry          = f.Run(request);
		CHECK(entry.status == 201);
	}
	const auto seen = f.server.Requests();
	CHECK(seen.size() == 4);
	CHECK(seen[1].method == "PUT" && seen[2].method == "PATCH" && seen[3].method == "DELETE");
	CHECK(seen[0].body == body);
	const auto getUrl = f.server.Url("/get");
	auto head  = MakeRequest(getUrl.c_str(), Http::Method::Head);
	entry      = f.Run(head);
	CHECK(entry.status == 200 && entry.body.empty());
}

FRONTEND_TEST(http_winhttp_status) {
	WinHttpFixture f;
	const auto     url   = f.server.Url("/missing");
	const auto     entry = f.Run(MakeRequest(url.c_str()));
	// An HTTP error status is still a transport success.
	CHECK(entry.result == Result::Success && entry.status == 404 && entry.body == "nope");
}

FRONTEND_TEST(http_winhttp_size_limit) {
	WinHttpFixture f;
	const auto     url     = f.server.Url("/big");
	auto           request = MakeRequest(url.c_str());
	request.maxResponseSize = 40000;
	auto entry              = f.Run(request);
	CHECK(entry.result == Result::Success && entry.body.size() == 40000);
	request.maxResponseSize = 39999;
	entry                   = f.Run(request);
	CHECK(entry.result == Result::ResponseTooLarge);
	CHECK(entry.status == 200 && entry.body.size() == 39999);
	request.maxResponseSize = 100;
	entry                   = f.Run(request);
	CHECK(entry.result == Result::ResponseTooLarge && entry.body.size() == 100);
}

FRONTEND_TEST(http_winhttp_timeout) {
	WinHttpFixture f;
	const auto     url     = f.server.Url("/slow");
	auto           request = MakeRequest(url.c_str());
	request.timeoutMs      = 300;
	const auto     start   = std::chrono::steady_clock::now();
	const auto     entry   = f.Run(request);
	// WinHTTP reports ERROR_WINHTTP_TIMEOUT (12002) as Timeout. The server never
	// answers /slow, so the only way the request ends is the client timing out.
	// WinHTTP enforces the timeout coarsely on loopback, so the check is on the
	// result, not on timing.
	CHECK(entry.result == Result::Timeout);
	CHECK(entry.status == 0 && entry.body.empty());
	CHECK(std::chrono::steady_clock::now() - start < 10s);
}

FRONTEND_TEST(http_winhttp_redirect) {
	WinHttpFixture f;
	const auto     url   = f.server.Url("/redirect");
	const auto     entry = f.Run(MakeRequest(url.c_str()));
	// Redirects are followed (the policy only forbids HTTPS -> HTTP).
	CHECK(entry.result == Result::Success && entry.status == 200 && entry.body == "hello");
	const auto seen = f.server.Requests();
	CHECK(seen.size() == 2 && seen[0].path == "/redirect" && seen[1].path == "/get");
}

FRONTEND_TEST(http_winhttp_cancel_in_flight) {
	WinHttpFixture f;
	const auto     url     = f.server.Url("/hold");
	const auto&    table   = QueryTable(*f.host.core, &f.owner.context);
	auto           request = MakeRequest(url.c_str());
	Http::RequestHandle handle = 0;
	CHECK(table.send(&f.owner.context, &request, Responses::Callback, &f.responses, &handle) == Result::Success);
	CHECK(f.server.WaitForHold(1));
	CHECK(table.cancel(&f.owner.context, handle) == Result::Success);
	CHECK(f.provider.WaitForWorkers(5000));
	CHECK(f.responses.Count() == 0);
	CHECK(table.cancel(&f.owner.context, handle) == Result::NotFound);
}

namespace {

using FixtureSendFn = uint32_t(__cdecl*)(const char*);

FixtureSendFn LoadedSend(const std::filesystem::path& dll) {
	HMODULE module = GetModuleHandleW(dll.c_str());
	CHECK(module != nullptr);
	auto send = reinterpret_cast<FixtureSendFn>(reinterpret_cast<void*>(GetProcAddress(module, "FixtureHttpSend")));
	CHECK(send != nullptr);
	return send;
}

}

FRONTEND_TEST(http_plugin_send) {
	LoopbackServer server;
	auto           transport = MakeWinHttpTransport({.plainHttpForTests = true});
	Game           game(FIXTURE_WORK_DIR, "http_plugin_send");
	const auto     dll = game.Put(FIXTURE_DLL_http_plugin, D2RL::LoadScope::Mod, L"http_plugin.dll");
	Host           host;
	HttpProvider   provider(*transport);
	CHECK(provider.AttachTo(*host.core));
	host.core->LoadStartupPlugins(game.settings);
	CHECK(openloader::test::HasRecord("http.query:0:24:1"));
	// Sending from the load callback: the owner is not published yet.
	CHECK(openloader::test::HasRecord("http.loadsend:6:0"));
	const auto  loaded = FindLoaded(host.core->LoadedPlugins(), "http.plugin");
	CHECK(loaded.has_value());
	const auto  snapshot = host.core->Owners().Find(loaded->context);
	CHECK(snapshot.has_value() && snapshot->state == OwnerState::Published);

	const auto send = LoadedSend(dll);
	CHECK(send(server.Url("/get").c_str()) == 0);
	CHECK(openloader::test::HasRecord("http.send:0:1"));
	CHECK(WaitFor([] { return openloader::test::HasRecord("http.response:0:200:hello:1"); }));
	CHECK(send("http://127.0.0.1/") == static_cast<uint32_t>(Result::Unsupported));
	host.core->UnloadLoadedPlugins();
	CHECK(openloader::test::HasRecord("http.unload"));
	CHECK(provider.WaitForWorkers(5000));
}

FRONTEND_TEST(http_plugin_unload_in_flight) {
	LoopbackServer server;
	auto           transport = MakeWinHttpTransport({.plainHttpForTests = true});
	Game           game(FIXTURE_WORK_DIR, "http_plugin_unload_in_flight");
	const auto     dll = game.Put(FIXTURE_DLL_http_plugin, D2RL::LoadScope::Mod, L"http_plugin.dll");
	Host           host;
	HttpProvider   provider(*transport);
	CHECK(provider.AttachTo(*host.core));
	host.core->LoadStartupPlugins(game.settings);
	const auto send = LoadedSend(dll);
	CHECK(send(server.Url("/hold").c_str()) == 0);
	CHECK(send(server.Url("/hold").c_str()) == 0);
	CHECK(server.WaitForHold(2));
	CHECK(provider.RecordCount() == 2);

	host.core->UnloadLoadedPlugins();
	CHECK(openloader::test::HasRecord("http.unload"));
	// Drain cancelled both requests and closed their WinHTTP handles; finalize
	// erased the records. The workers end without calling the plugin back.
	CHECK(provider.RecordCount() == 0);
	CHECK(provider.WaitForWorkers(5000));
	server.ReleaseHold();
	std::this_thread::sleep_for(200ms);
	CHECK(openloader::test::FindRecord("http.response:") == -1);
}