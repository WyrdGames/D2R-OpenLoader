#include <openloader/core/multiplayer_ui.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void Check(bool cond, const char* expr, int line) {
	if (!cond) {
		std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
		++g_failures;
	}
}

#define CHECK(expr) Check(static_cast<bool>(expr), #expr, __LINE__)

void TestParsePort() {
	using namespace openloader::core::multiplayer_ui;
	uint16_t port = 0;
	CHECK(ParsePort("1024", port) && port == 1024u);
	CHECK(ParsePort("4000", port) && port == 4000u);
	CHECK(ParsePort("65535", port) && port == 65535u);
	CHECK(ParsePort(" 4001 ", port) && port == 4001u);

	CHECK(!ParsePort("", port));
	CHECK(!ParsePort("   ", port));
	CHECK(!ParsePort("0", port));
	CHECK(!ParsePort("80", port));
	CHECK(!ParsePort("1023", port));
	CHECK(!ParsePort("65536", port));
	CHECK(!ParsePort("04000", port));
	CHECK(!ParsePort("4000a", port));
	CHECK(!ParsePort("-4000", port));
}

void TestParseTcpIpEndpoint() {
	using namespace openloader::core::multiplayer_ui;
	ParsedEndpoint ep;

	CHECK(ParseTcpIpEndpoint("127.0.0.1", ep));
	CHECK(ep.ipv4 == "127.0.0.1" && ep.port == 4000u);

	CHECK(ParseTcpIpEndpoint("192.168.1.5:4001", ep));
	CHECK(ep.ipv4 == "192.168.1.5" && ep.port == 4001u);
	CHECK(FormatEndpoint(ep) == "192.168.1.5:4001");

	CHECK(ParseTcpIpEndpoint("  10.0.0.42:65535  ", ep));
	CHECK(ep.ipv4 == "10.0.0.42" && ep.port == 65535u);

	CHECK(!ParseTcpIpEndpoint("", ep));
	CHECK(!ParseTcpIpEndpoint("   ", ep));
	CHECK(!ParseTcpIpEndpoint("127.0.0.1:", ep));
	CHECK(!ParseTcpIpEndpoint("127.0.0.1:0", ep));
	CHECK(!ParseTcpIpEndpoint("127.0.0.1:65536", ep));
	CHECK(!ParseTcpIpEndpoint("127.0.0.1:abc", ep));
	CHECK(!ParseTcpIpEndpoint("127.0.0.1:04000", ep));
	CHECK(!ParseTcpIpEndpoint("127.0.0.1:4000:1", ep));
	CHECK(!ParseTcpIpEndpoint("256.0.0.1", ep));
	CHECK(!ParseTcpIpEndpoint("127.0.0", ep));
	CHECK(!ParseTcpIpEndpoint("127.0.0.1.2", ep));
	CHECK(!ParseTcpIpEndpoint("127.00.0.1", ep));
	CHECK(!ParseTcpIpEndpoint("0.0.0.0", ep));
	CHECK(!ParseTcpIpEndpoint("255.255.255.255", ep));
	CHECK(!ParseTcpIpEndpoint("localhost:4000", ep));
	CHECK(!ParseTcpIpEndpoint("[::1]:4000", ep));
	CHECK(!ParseTcpIpEndpoint("127.0.0.1/path", ep));
}

void TestIsLoopbackOrPrivateIpv4() {
	using namespace openloader::core::multiplayer_ui;
	CHECK(IsLoopbackOrPrivateIpv4("127.0.0.1"));
	CHECK(IsLoopbackOrPrivateIpv4("127.255.255.254"));
	CHECK(IsLoopbackOrPrivateIpv4("10.0.0.1"));
	CHECK(IsLoopbackOrPrivateIpv4("10.255.255.254"));
	CHECK(IsLoopbackOrPrivateIpv4("172.16.0.1"));
	CHECK(IsLoopbackOrPrivateIpv4("172.31.255.254"));
	CHECK(IsLoopbackOrPrivateIpv4("192.168.0.1"));
	CHECK(IsLoopbackOrPrivateIpv4("192.168.1.42"));
	CHECK(IsLoopbackOrPrivateIpv4("169.254.1.1"));

	CHECK(!IsLoopbackOrPrivateIpv4("172.15.255.255"));
	CHECK(!IsLoopbackOrPrivateIpv4("172.32.0.1"));
	CHECK(!IsLoopbackOrPrivateIpv4("1.1.1.1"));
	CHECK(!IsLoopbackOrPrivateIpv4("8.8.8.8"));
	CHECK(!IsLoopbackOrPrivateIpv4("0.0.0.0"));
	CHECK(!IsLoopbackOrPrivateIpv4("224.0.0.1"));
	CHECK(!IsLoopbackOrPrivateIpv4("255.255.255.255"));
	CHECK(!IsLoopbackOrPrivateIpv4("not-an-ip"));
}

void TestRecentIps() {
	using namespace openloader::core::multiplayer_ui;

	std::vector<std::string> list = ParseRecentIps("127.0.0.1, 192.168.1.5:4001, bad, 127.0.0.1:4000");
	CHECK(list.size() == 2u);
	CHECK(list[0] == "127.0.0.1:4000");
	CHECK(list[1] == "192.168.1.5:4001");
	CHECK(SerializeRecentIps(list) == "127.0.0.1:4000,192.168.1.5:4001");

	// Adding an existing entry moves it to front without duplicating.
	CHECK(AddRecentIp(list, "192.168.1.5:4001"));
	CHECK(list.size() == 2u);
	CHECK(list[0] == "192.168.1.5:4001");
	CHECK(list[1] == "127.0.0.1:4000");

	// Invalid entry is rejected.
	CHECK(!AddRecentIp(list, "not-valid"));
	CHECK(list.size() == 2u);

	// Cap at 8 entries, keeping most recent.
	for (int i = 1; i <= 10; ++i) {
		CHECK(AddRecentIp(list, "10.0.0." + std::to_string(i)));
	}
	CHECK(list.size() == kMaxRecentIps);
	CHECK(list.front() == "10.0.0.10:4000");
	CHECK(list.back() == "10.0.0.3:4000");

	// Remove by normalized match or exact match.
	CHECK(RemoveRecentIp(list, "10.0.0.10"));
	CHECK(list.size() == kMaxRecentIps - 1u);
	CHECK(list.front() == "10.0.0.9:4000");
	CHECK(!RemoveRecentIp(list, "10.0.0.99:4000"));
}

} // namespace

int main() {
	TestParsePort();
	TestParseTcpIpEndpoint();
	TestIsLoopbackOrPrivateIpv4();
	TestRecentIps();
	if (g_failures != 0) {
		std::fprintf(stderr, "%d multiplayer_ui test(s) failed\n", g_failures);
		return EXIT_FAILURE;
	}
	std::puts("ol_multiplayer_ui_tests passed");
	return EXIT_SUCCESS;
}
