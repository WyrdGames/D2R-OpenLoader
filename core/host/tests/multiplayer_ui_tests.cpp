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

void TestKeyEditTranslationAndBufferEditing() {
	using namespace openloader::core::multiplayer_ui;

	KeyEdit edit {};
	CHECK(TranslateVirtualKeyToEdit(0x08u, false, false, edit) && edit.kind == KeyEdit::Kind::Backspace);
	CHECK(TranslateVirtualKeyToEdit(0x2Eu, false, false, edit) && edit.kind == KeyEdit::Kind::Backspace);
	CHECK(TranslateVirtualKeyToEdit('V', false, true, edit) && edit.kind == KeyEdit::Kind::Paste);
	CHECK(!TranslateVirtualKeyToEdit('C', false, true, edit));
	CHECK(TranslateVirtualKeyToEdit('4', false, false, edit) && edit.kind == KeyEdit::Kind::Char && edit.ch == '4');
	CHECK(!TranslateVirtualKeyToEdit('4', true, false, edit));
	CHECK(TranslateVirtualKeyToEdit(0x60u + 2u, false, false, edit) && edit.kind == KeyEdit::Kind::Char && edit.ch == '2');
	CHECK(TranslateVirtualKeyToEdit(0xBEu, false, false, edit) && edit.kind == KeyEdit::Kind::Char && edit.ch == '.');
	CHECK(TranslateVirtualKeyToEdit(0x6Eu, false, false, edit) && edit.kind == KeyEdit::Kind::Char && edit.ch == '.');
	CHECK(TranslateVirtualKeyToEdit(0xBAu, true, false, edit) && edit.kind == KeyEdit::Kind::Char && edit.ch == ':');
	CHECK(!TranslateVirtualKeyToEdit(0xBAu, false, false, edit));
	CHECK(TranslateVirtualKeyToEdit(0xBDu, false, false, edit) && edit.kind == KeyEdit::Kind::Char && edit.ch == '-');
	CHECK(TranslateVirtualKeyToEdit('A', false, false, edit) && edit.kind == KeyEdit::Kind::Char && edit.ch == 'a');
	CHECK(TranslateVirtualKeyToEdit('A', true, false, edit) && edit.kind == KeyEdit::Kind::Char && edit.ch == 'A');

	CHECK(TranslateCharToEdit(':', edit) && edit.kind == KeyEdit::Kind::Char && edit.ch == ':');
	CHECK(TranslateCharToEdit('9', edit) && edit.kind == KeyEdit::Kind::Char && edit.ch == '9');
	CHECK(!TranslateCharToEdit(0x08u, edit));
	CHECK(!TranslateCharToEdit(0x0Du, edit));
	CHECK(!TranslateCharToEdit(0x1Bu, edit));
	CHECK(!TranslateCharToEdit('/', edit));

	// Simulate rapid BackSpace x4 + "4012" on Port field (digits only, max 5).
	std::array<char, 16> portBuf {};
	std::memcpy(portBuf.data(), "4000", 5);
	std::vector<KeyEdit> portEdits;
	for (int i = 0; i < 4; ++i) {
		KeyEdit bs {};
		CHECK(TranslateVirtualKeyToEdit(0x08u, false, false, bs));
		portEdits.push_back(bs);
	}
	for (char c : std::string_view("4012")) {
		KeyEdit ch {};
		CHECK(TranslateVirtualKeyToEdit(static_cast<uint32_t>(c), false, false, ch));
		portEdits.push_back(ch);
	}
	// Non-digits should be ignored in digits-only mode.
	portEdits.push_back({KeyEdit::Kind::Char, '.'});
	portEdits.push_back({KeyEdit::Kind::Char, ':'});
	CHECK(ApplyKeyEditsToBuffer(portBuf, portEdits, true, 5u, [] { return std::string {}; }));
	CHECK(std::string(portBuf.data()) == "4012");
	uint16_t parsedPort = 0;
	CHECK(ParsePort(portBuf.data(), parsedPort) && parsedPort == 4012u);

	// Simulate editing Join IP with Backspace x4 + Shift+; + "4012" and Ctrl+V paste.
	std::array<char, 64> joinBuf {};
	std::memcpy(joinBuf.data(), "127.0.0.1:4000", 15);
	std::vector<KeyEdit> joinEdits;
	for (int i = 0; i < 5; ++i) {
		joinEdits.push_back({KeyEdit::Kind::Backspace, '\0'});
	}
	KeyEdit colon {};
	CHECK(TranslateVirtualKeyToEdit(0xBAu, true, false, colon));
	joinEdits.push_back(colon);
	for (char c : std::string_view("4012")) {
		joinEdits.push_back({KeyEdit::Kind::Char, c});
	}
	CHECK(ApplyKeyEditsToBuffer(joinBuf, joinEdits, false, kMaxEndpointInputLen, [] { return std::string {}; }));
	CHECK(std::string(joinBuf.data()) == "127.0.0.1:4012");

	// Paste filters disallowed chars and respects maxLen.
	joinBuf.fill('\0');
	const std::array<KeyEdit, 1> pasteEdit {{{KeyEdit::Kind::Paste, '\0'}}};
	CHECK(ApplyKeyEditsToBuffer(joinBuf, pasteEdit, false, kMaxEndpointInputLen,
	                            [] { return std::string(" 192.168.1.5:4012/bad "); }));
	CHECK(std::string(joinBuf.data()) == "192.168.1.5:4012bad");
}

void TestModalClosePreservesInFlightJoinOnCharSelectExit() {
	using namespace openloader::core::multiplayer_ui;

	constexpr uint32_t kLaunchGameTypeSinglePlayer = 0u;
	constexpr uint32_t kLaunchGameTypeTcpIp        = 2u;
	constexpr uint32_t kLaunchModeSinglePlayer     = 0u;
	constexpr uint32_t kLaunchModeTcpIpClient      = 8u;

	struct MockJoinState {
		bool     modalOpen       = true;
		bool     connecting      = true;
		uint32_t launchGameType  = kLaunchGameTypeTcpIp;
		uint32_t gameMode        = kLaunchModeTcpIpClient;
		int      disconnectCalls = 0;

		void CloseModal(ModalCloseReason reason) {
			const ModalCloseDecision decision = ResolveModalClose(modalOpen, connecting, reason);
			if (decision.cancelJoin) {
				++disconnectCalls;
				launchGameType = kLaunchGameTypeSinglePlayer;
				gameMode       = kLaunchModeSinglePlayer;
				connecting     = false;
			}
			if (decision.closeModal) {
				modalOpen = false;
			}
		}
	};

	// Leaving Character Select during an in-flight TCP/IP Join must close the modal without cancelling the join.
	{
		MockJoinState state {};
		CHECK(!ShouldCancelJoinOnModalClose(ModalCloseReason::LeftCharacterSelect));
		state.CloseModal(ModalCloseReason::LeftCharacterSelect);
		CHECK(!state.modalOpen);
		CHECK(state.launchGameType == kLaunchGameTypeTcpIp);
		CHECK(state.gameMode == kLaunchModeTcpIpClient);
		CHECK(state.disconnectCalls == 0);
	}

	// Shutdown and Connected transitions must likewise preserve launch state and avoid disconnecting.
	{
		MockJoinState shutdownState {};
		CHECK(!ShouldCancelJoinOnModalClose(ModalCloseReason::Shutdown));
		shutdownState.CloseModal(ModalCloseReason::Shutdown);
		CHECK(!shutdownState.modalOpen);
		CHECK(shutdownState.launchGameType == kLaunchGameTypeTcpIp);
		CHECK(shutdownState.gameMode == kLaunchModeTcpIpClient);
		CHECK(shutdownState.disconnectCalls == 0);

		MockJoinState connectedState {};
		CHECK(!ShouldCancelJoinOnModalClose(ModalCloseReason::Connected));
		connectedState.CloseModal(ModalCloseReason::Connected);
		CHECK(!connectedState.modalOpen);
		CHECK(connectedState.launchGameType == kLaunchGameTypeTcpIp);
		CHECK(connectedState.gameMode == kLaunchModeTcpIpClient);
		CHECK(connectedState.disconnectCalls == 0);
	}

	// Explicit user dismissal while connecting must cancel the join and reset launch state to Single Player.
	{
		MockJoinState state {};
		CHECK(ShouldCancelJoinOnModalClose(ModalCloseReason::UserDismiss));
		state.CloseModal(ModalCloseReason::UserDismiss);
		CHECK(!state.modalOpen);
		CHECK(!state.connecting);
		CHECK(state.launchGameType == kLaunchGameTypeSinglePlayer);
		CHECK(state.gameMode == kLaunchModeSinglePlayer);
		CHECK(state.disconnectCalls == 1);
	}

	// Explicit user dismissal when not connecting must close the modal without calling disconnect.
	{
		MockJoinState state {};
		state.connecting = false;
		state.CloseModal(ModalCloseReason::UserDismiss);
		CHECK(!state.modalOpen);
		CHECK(state.launchGameType == kLaunchGameTypeTcpIp);
		CHECK(state.gameMode == kLaunchModeTcpIpClient);
		CHECK(state.disconnectCalls == 0);
	}
}

} // namespace

int main() {
	TestParsePort();
	TestParseTcpIpEndpoint();
	TestIsLoopbackOrPrivateIpv4();
	TestRecentIps();
	TestKeyEditTranslationAndBufferEditing();
	TestModalClosePreservesInFlightJoinOnCharSelectExit();
	if (g_failures != 0) {
		std::fprintf(stderr, "%d multiplayer_ui test(s) failed\n", g_failures);
		return EXIT_FAILURE;
	}
	std::puts("ol_multiplayer_ui_tests passed");
	return EXIT_SUCCESS;
}
