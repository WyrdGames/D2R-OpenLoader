#include <openloader/core/multiplayer_ui.h>
#include <openloader/core/multiplayer_ui_layout.h>

#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <queue>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace {

int g_checks   = 0;
int g_failures = 0;

void Check(bool cond, const char* expr, int line) {
	++g_checks;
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

struct JsonValue {
	enum class Kind { Null, Bool, Number, String, Array, Object };
	Kind                              kind      = Kind::Null;
	bool                              boolVal   = false;
	double                            numVal    = 0.0;
	std::string                       strVal;
	std::vector<JsonValue>            arrVal;
	std::map<std::string, JsonValue>  objVal;

	const JsonValue* Find(std::string_view key) const {
		if (kind != Kind::Object) {
			return nullptr;
		}
		const auto it = objVal.find(std::string(key));
		return it == objVal.end() ? nullptr : &it->second;
	}
};

class StrictJsonParser {
public:
	explicit StrictJsonParser(std::string_view src) : src_(src) {}

	bool Parse(JsonValue& out) {
		SkipWs();
		if (!ParseValue(out)) {
			return false;
		}
		SkipWs();
		return pos_ == src_.size();
	}

private:
	void SkipWs() {
		while (pos_ < src_.size()) {
			const char c = src_[pos_];
			if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
				++pos_;
			} else {
				break;
			}
		}
	}

	bool Consume(char expected) {
		if (pos_ < src_.size() && src_[pos_] == expected) {
			++pos_;
			return true;
		}
		return false;
	}

	bool ParseValue(JsonValue& out) {
		SkipWs();
		if (pos_ >= src_.size()) {
			return false;
		}
		const char c = src_[pos_];
		if (c == '{') {
			return ParseObject(out);
		}
		if (c == '[') {
			return ParseArray(out);
		}
		if (c == '"') {
			out      = {};
			out.kind = JsonValue::Kind::String;
			return ParseString(out.strVal);
		}
		if (c == 't' && src_.substr(pos_, 4) == "true") {
			pos_ += 4;
			out         = {};
			out.kind    = JsonValue::Kind::Bool;
			out.boolVal = true;
			return true;
		}
		if (c == 'f' && src_.substr(pos_, 5) == "false") {
			pos_ += 5;
			out         = {};
			out.kind    = JsonValue::Kind::Bool;
			out.boolVal = false;
			return true;
		}
		if (c == 'n' && src_.substr(pos_, 4) == "null") {
			pos_ += 4;
			out      = {};
			out.kind = JsonValue::Kind::Null;
			return true;
		}
		if (c == '-' || (c >= '0' && c <= '9')) {
			return ParseNumber(out);
		}
		return false;
	}

	bool ParseString(std::string& out) {
		if (!Consume('"')) {
			return false;
		}
		out.clear();
		while (pos_ < src_.size()) {
			const unsigned char c = static_cast<unsigned char>(src_[pos_++]);
			if (c == '"') {
				return true;
			}
			if (c < 0x20u) {
				return false;
			}
			if (c == '\\') {
				if (pos_ >= src_.size()) {
					return false;
				}
				const char esc = src_[pos_++];
				switch (esc) {
				case '"': out.push_back('"'); break;
				case '\\': out.push_back('\\'); break;
				case '/': out.push_back('/'); break;
				case 'b': out.push_back('\b'); break;
				case 'f': out.push_back('\f'); break;
				case 'n': out.push_back('\n'); break;
				case 'r': out.push_back('\r'); break;
				case 't': out.push_back('\t'); break;
				case 'u':
					if (pos_ + 4 > src_.size()) {
						return false;
					}
					for (size_t i = 0; i < 4; ++i) {
						if (!std::isxdigit(static_cast<unsigned char>(src_[pos_ + i]))) {
							return false;
						}
					}
					pos_ += 4;
					out.push_back('?');
					break;
				default: return false;
				}
			} else {
				out.push_back(static_cast<char>(c));
			}
		}
		return false;
	}

	bool ParseNumber(JsonValue& out) {
		const size_t start = pos_;
		if (src_[pos_] == '-') {
			++pos_;
		}
		if (pos_ >= src_.size()) {
			return false;
		}
		if (src_[pos_] == '0') {
			++pos_;
		} else if (src_[pos_] >= '1' && src_[pos_] <= '9') {
			while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') {
				++pos_;
			}
		} else {
			return false;
		}
		if (pos_ < src_.size() && src_[pos_] == '.') {
			++pos_;
			if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') {
				return false;
			}
			while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') {
				++pos_;
			}
		}
		if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
			++pos_;
			if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) {
				++pos_;
			}
			if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') {
				return false;
			}
			while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') {
				++pos_;
			}
		}
		const std::string token(src_.substr(start, pos_ - start));
		char*             endPtr = nullptr;
		out                      = {};
		out.kind                 = JsonValue::Kind::Number;
		out.numVal               = std::strtod(token.c_str(), &endPtr);
		return endPtr != nullptr && *endPtr == '\0';
	}

	bool ParseArray(JsonValue& out) {
		if (!Consume('[')) {
			return false;
		}
		out      = {};
		out.kind = JsonValue::Kind::Array;
		SkipWs();
		if (Consume(']')) {
			return true;
		}
		while (true) {
			JsonValue elem;
			if (!ParseValue(elem)) {
				return false;
			}
			out.arrVal.push_back(std::move(elem));
			SkipWs();
			if (Consume(']')) {
				return true;
			}
			if (!Consume(',')) {
				return false;
			}
		}
	}

	bool ParseObject(JsonValue& out) {
		if (!Consume('{')) {
			return false;
		}
		out      = {};
		out.kind = JsonValue::Kind::Object;
		SkipWs();
		if (Consume('}')) {
			return true;
		}
		while (true) {
			SkipWs();
			std::string key;
			if (!ParseString(key)) {
				return false;
			}
			SkipWs();
			if (!Consume(':')) {
				return false;
			}
			JsonValue val;
			if (!ParseValue(val)) {
				return false;
			}
			if (out.objVal.find(key) != out.objVal.end()) {
				return false;
			}
			out.objVal.emplace(std::move(key), std::move(val));
			SkipWs();
			if (Consume('}')) {
				return true;
			}
			if (!Consume(',')) {
				return false;
			}
		}
	}

	std::string_view src_;
	size_t           pos_ = 0;
};

bool ParseStrictJson(std::string_view src, JsonValue& out) {
	StrictJsonParser parser(src);
	return parser.Parse(out);
}

void CollectWidgets(const JsonValue& node, std::unordered_map<std::string, const JsonValue*>& byName,
                    bool& duplicateFound) {
	const JsonValue* nameVal = node.Find("name");
	if (nameVal != nullptr && nameVal->kind == JsonValue::Kind::String) {
		if (!byName.emplace(nameVal->strVal, &node).second) {
			duplicateFound = true;
		}
	}
	const JsonValue* children = node.Find("children");
	if (children != nullptr && children->kind == JsonValue::Kind::Array) {
		for (const JsonValue& child : children->arrVal) {
			CollectWidgets(child, byName, duplicateFound);
		}
	}
}

std::set<std::string> CollectReachableNavNodes(const std::unordered_map<std::string, const JsonValue*>& widgets,
                                               const std::string& startName) {
	std::set<std::string>   visited;
	std::queue<std::string> pending;
	if (widgets.find(startName) == widgets.end()) {
		return visited;
	}
	visited.insert(startName);
	pending.push(startName);
	while (!pending.empty()) {
		const std::string curr = pending.front();
		pending.pop();
		const auto it = widgets.find(curr);
		if (it == widgets.end()) {
			continue;
		}
		const JsonValue* fields = it->second->Find("fields");
		const JsonValue* nav    = fields != nullptr ? fields->Find("navigation") : nullptr;
		if (nav == nullptr || nav->kind != JsonValue::Kind::Object) {
			continue;
		}
		for (const auto& [dir, targetObj] : nav->objVal) {
			(void)dir;
			const JsonValue* targetName = targetObj.Find("name");
			if (targetName != nullptr && targetName->kind == JsonValue::Kind::String
			    && visited.insert(targetName->strVal).second) {
				pending.push(targetName->strVal);
			}
		}
	}
	return visited;
}

void VerifyMultiplayerLayout(bool controllerMode) {
	using namespace openloader::core;

	const std::string jsonText = BuildOpenLoaderMultiplayerPanelJson(controllerMode);
	CHECK(!jsonText.empty());
	JsonValue root;
	CHECK(ParseStrictJson(jsonText, root));
	CHECK(root.kind == JsonValue::Kind::Object);

	const JsonValue* rootType = root.Find("type");
	const JsonValue* rootName = root.Find("name");
	const JsonValue* fields   = root.Find("fields");
	CHECK(rootType != nullptr && rootType->kind == JsonValue::Kind::String && rootType->strVal == "Modal");
	CHECK(rootName != nullptr && rootName->kind == JsonValue::Kind::String
	      && rootName->strVal == kMultiplayerPanelName);
	CHECK(fields != nullptr && fields->kind == JsonValue::Kind::Object);
	if (fields == nullptr) {
		return;
	}

	const JsonValue* priority      = fields->Find("priority");
	const JsonValue* fitToParent   = fields->Find("fitToParent");
	const JsonValue* isDismissable = fields->Find("isDismissable");
	const JsonValue* defaultWidget = fields->Find("defaultWidget");
	CHECK(priority != nullptr && priority->kind == JsonValue::Kind::Number && priority->numVal == 9005.0);
	CHECK(fitToParent != nullptr && fitToParent->kind == JsonValue::Kind::Bool && fitToParent->boolVal);
	CHECK(isDismissable != nullptr && isDismissable->kind == JsonValue::Kind::Bool && !isDismissable->boolVal);
	CHECK(defaultWidget != nullptr && defaultWidget->kind == JsonValue::Kind::String && !defaultWidget->strVal.empty());

	std::unordered_map<std::string, const JsonValue*> widgets;
	bool                                              duplicateFound = false;
	CollectWidgets(root, widgets, duplicateFound);
	CHECK(!duplicateFound);

	if (defaultWidget != nullptr && defaultWidget->kind == JsonValue::Kind::String) {
		const auto defIt = widgets.find(defaultWidget->strVal);
		CHECK(defIt != widgets.end());
		if (defIt != widgets.end()) {
			const JsonValue* defType = defIt->second->Find("type");
			CHECK(defType != nullptr && defType->kind == JsonValue::Kind::String && defType->strVal == "ButtonWidget");
		}
	}

	// Verify native TabBarWidget replaces stacked ModeTabs buttons.
	CHECK(widgets.find("ModeTabs") == widgets.end());
	CHECK(widgets.find("MpTabHostActive") == widgets.end());
	CHECK(widgets.find("MpTabJoinActive") == widgets.end());
	const auto tabsIt = widgets.find("MpModeTabs");
	CHECK(tabsIt != widgets.end());
	if (tabsIt != widgets.end()) {
		const JsonValue* tabsType   = tabsIt->second->Find("type");
		const JsonValue* tabsFields = tabsIt->second->Find("fields");
		CHECK(tabsType != nullptr && tabsType->kind == JsonValue::Kind::String && tabsType->strVal == "TabBarWidget");
		CHECK(tabsFields != nullptr && tabsFields->kind == JsonValue::Kind::Object);
		if (tabsFields != nullptr) {
			const JsonValue* tabCount  = tabsFields->Find("tabCount");
			const JsonValue* switchEn  = tabsFields->Find("enableControllerTabSwitching");
			const JsonValue* autoInd   = tabsFields->Find("automaticallyPositionIndicators");
			const JsonValue* textStrs  = tabsFields->Find("textStrings");
			const JsonValue* tabMsgs   = tabsFields->Find("tabMessages");
			CHECK(tabCount != nullptr && tabCount->kind == JsonValue::Kind::Number && tabCount->numVal == 2.0);
			CHECK(switchEn != nullptr && switchEn->kind == JsonValue::Kind::Bool && switchEn->boolVal);
			CHECK(autoInd != nullptr && autoInd->kind == JsonValue::Kind::Bool && autoInd->boolVal);
			CHECK(textStrs != nullptr && textStrs->kind == JsonValue::Kind::Array && textStrs->arrVal.size() == 2u
			      && textStrs->arrVal[0].strVal == "HOST GAME" && textStrs->arrVal[1].strVal == "JOIN GAME");
			CHECK(tabMsgs != nullptr && tabMsgs->kind == JsonValue::Kind::Array && tabMsgs->arrVal.size() == 2u
			      && tabMsgs->arrVal[0].strVal == "PanelManager:OpenPanel:OLMultiplayer:TabHost"
			      && tabMsgs->arrVal[1].strVal == "PanelManager:OpenPanel:OLMultiplayer:TabJoin");
		}
	}

	const auto closeIt = widgets.find("CloseButton");
	CHECK(closeIt != widgets.end());
	if (closeIt != widgets.end()) {
		const JsonValue* closeFields = closeIt->second->Find("fields");
		const JsonValue* esc         = closeFields != nullptr ? closeFields->Find("acceptsEscKeyEverywhere") : nullptr;
		const JsonValue* msg         = closeFields != nullptr ? closeFields->Find("onClickMessage") : nullptr;
		CHECK(esc != nullptr && esc->kind == JsonValue::Kind::Bool && esc->boolVal);
		CHECK(msg != nullptr && msg->kind == JsonValue::Kind::String
		      && msg->strVal == "PanelManager:OpenPanel:OLMultiplayer:Close");
	}

	const auto checkButtonMsg = [&](const char* btnName, const char* expectedMsg) {
		const auto it = widgets.find(btnName);
		CHECK(it != widgets.end());
		if (it != widgets.end()) {
			const JsonValue* t   = it->second->Find("type");
			const JsonValue* f   = it->second->Find("fields");
			const JsonValue* msg = f != nullptr ? f->Find("onClickMessage") : nullptr;
			CHECK(t != nullptr && t->kind == JsonValue::Kind::String && t->strVal == "ButtonWidget");
			CHECK(msg != nullptr && msg->kind == JsonValue::Kind::String && msg->strVal == expectedMsg);
		}
	};
	checkButtonMsg("MpPortDecBtn", "PanelManager:OpenPanel:OLMultiplayer:PortDec");
	checkButtonMsg("MpPortIncBtn", "PanelManager:OpenPanel:OLMultiplayer:PortInc");
	checkButtonMsg("MpPasteIpBtn", "PanelManager:OpenPanel:OLMultiplayer:PasteJoinIp");

	struct WidgetRect {
		double x      = 0.0;
		double y      = 0.0;
		double width  = 0.0;
		double height = 0.0;
	};
	const auto readRect = [&](const char* widgetName, bool requireSize, WidgetRect& out) -> bool {
		const auto it = widgets.find(widgetName);
		if (it == widgets.end()) {
			return false;
		}
		const JsonValue* f    = it->second->Find("fields");
		const JsonValue* rect = f != nullptr ? f->Find("rect") : nullptr;
		if (rect == nullptr || rect->kind != JsonValue::Kind::Object) {
			return false;
		}
		const JsonValue* x = rect->Find("x");
		const JsonValue* y = rect->Find("y");
		if (x == nullptr || x->kind != JsonValue::Kind::Number || y == nullptr || y->kind != JsonValue::Kind::Number) {
			return false;
		}
		out.x = x->numVal;
		out.y = y->numVal;
		const JsonValue* w = rect->Find("width");
		const JsonValue* h = rect->Find("height");
		if (requireSize) {
			if (w == nullptr || w->kind != JsonValue::Kind::Number || h == nullptr
			    || h->kind != JsonValue::Kind::Number) {
				return false;
			}
			out.width  = w->numVal;
			out.height = h->numVal;
		} else {
			out.width  = (w != nullptr && w->kind == JsonValue::Kind::Number) ? w->numVal : 0.0;
			out.height = (h != nullptr && h->kind == JsonValue::Kind::Number) ? h->numVal : 0.0;
		}
		return true;
	};

	WidgetRect hostTabRect {}, portLabelRect {}, portDecRect {}, portBgRect {}, portFocusRect {}, portTextRect {};
	WidgetRect portIncRect {}, lanBgRect {}, lanTextRect {};
	CHECK(readRect("HostTabContent", true, hostTabRect));
	CHECK(readRect("MpPortLabel", true, portLabelRect));
	CHECK(readRect("MpPortDecBtn", false, portDecRect));
	CHECK(readRect("MpPortBg", true, portBgRect));
	CHECK(readRect("MpPortFocusBtn", true, portFocusRect));
	CHECK(readRect("MpPortText", true, portTextRect));
	CHECK(readRect("MpPortIncBtn", false, portIncRect));
	CHECK(readRect("MpLanBg", true, lanBgRect));
	CHECK(readRect("MpLanAddressText", true, lanTextRect));

	// Arrow stepper buttons use PauseMenu\LeftArrow and RightArrow (54px wide); verify Port row has no overlap.
	constexpr double kArrowButtonWidth = 54.0;
	CHECK(hostTabRect.width == 1730.0);
	CHECK(portLabelRect.x + portLabelRect.width < portDecRect.x);
	CHECK(portDecRect.x + kArrowButtonWidth < portBgRect.x);
	CHECK(portBgRect.width == 612.0 && portBgRect.height == 131.0);
	CHECK(portFocusRect.x == portBgRect.x && portFocusRect.y == portBgRect.y && portFocusRect.width == portBgRect.width
	      && portFocusRect.height == portBgRect.height);
	CHECK(portTextRect.x >= portBgRect.x && portTextRect.x + portTextRect.width <= portBgRect.x + portBgRect.width);
	CHECK(portTextRect.y >= portBgRect.y && portTextRect.y + portTextRect.height <= portBgRect.y + portBgRect.height);
	CHECK(portBgRect.x + portBgRect.width < portIncRect.x);
	CHECK(portIncRect.x + kArrowButtonWidth <= hostTabRect.width);

	CHECK(lanBgRect.width == 568.0 && lanBgRect.height == 85.0);
	CHECK(lanBgRect.y > portBgRect.y + portBgRect.height);
	CHECK(lanBgRect.x + lanBgRect.width / 2.0 == portBgRect.x + portBgRect.width / 2.0);
	CHECK(lanTextRect.x >= lanBgRect.x && lanTextRect.x + lanTextRect.width <= lanBgRect.x + lanBgRect.width);
	CHECK(lanTextRect.y >= lanBgRect.y && lanTextRect.y + lanTextRect.height <= lanBgRect.y + lanBgRect.height);

	// Every ButtonWidget must have a focusIndicatorFilename, and every navigation target must resolve to a ButtonWidget.
	for (const auto& [name, node] : widgets) {
		const JsonValue* nodeType   = node->Find("type");
		const JsonValue* nodeFields = node->Find("fields");
		if (nodeType != nullptr && nodeType->kind == JsonValue::Kind::String && nodeType->strVal == "ButtonWidget") {
			const JsonValue* focusImg = nodeFields != nullptr ? nodeFields->Find("focusIndicatorFilename") : nullptr;
			CHECK(focusImg != nullptr && focusImg->kind == JsonValue::Kind::String && !focusImg->strVal.empty());
		}
		const JsonValue* nav = nodeFields != nullptr ? nodeFields->Find("navigation") : nullptr;
		if (nav != nullptr) {
			CHECK(nav->kind == JsonValue::Kind::Object);
			for (const auto& [dir, targetObj] : nav->objVal) {
				CHECK(dir == "up" || dir == "down" || dir == "left" || dir == "right");
				CHECK(targetObj.kind == JsonValue::Kind::Object);
				const JsonValue* targetName = targetObj.Find("name");
				const JsonValue* boundary   = targetObj.Find("panelBoundary");
				CHECK((targetName != nullptr) != (boundary != nullptr));
				if (targetName != nullptr) {
					CHECK(targetName->kind == JsonValue::Kind::String && targetName->strVal != name);
					const auto targetIt = widgets.find(targetName->strVal);
					CHECK(targetIt != widgets.end());
					if (targetIt != widgets.end()) {
						const JsonValue* targetType = targetIt->second->Find("type");
						CHECK(targetType != nullptr && targetType->kind == JsonValue::Kind::String
						      && targetType->strVal == "ButtonWidget");
					}
				} else if (boundary != nullptr) {
					CHECK(boundary->kind == JsonValue::Kind::Bool && boundary->boolVal);
				}
			}
		}
	}

	const std::set<std::string> hostReachable =
		CollectReachableNavNodes(widgets, defaultWidget != nullptr ? defaultWidget->strVal : std::string {});
	for (const char* hostBtn : {"MpDiffLeft", "MpDiffRight", "MpPortDecBtn", "MpPortFocusBtn", "MpPortIncBtn",
	                            "MpCopyLanBtn", "MpHostActionBtn"}) {
		CHECK(hostReachable.find(hostBtn) != hostReachable.end());
	}

	const std::set<std::string> joinReachable = CollectReachableNavNodes(widgets, "MpJoinActionBtn");
	for (const char* joinBtn : {"MpJoinIpFocusBtn", "MpPasteIpBtn", "MpJoinActionBtn", "MpRecentBtn0", "MpRecentDel0",
	                            "MpRecentBtn1", "MpRecentDel1", "MpRecentBtn2", "MpRecentDel2", "MpRecentBtn3",
	                            "MpRecentDel3", "MpRecentBtn4", "MpRecentDel4"}) {
		CHECK(joinReachable.find(joinBtn) != joinReachable.end());
	}

	const auto cancelIt = widgets.find("MpCancelConnectBtn");
	CHECK(cancelIt != widgets.end());
	if (cancelIt != widgets.end()) {
		const JsonValue* cancelFields = cancelIt->second->Find("fields");
		const JsonValue* cancelNav    = cancelFields != nullptr ? cancelFields->Find("navigation") : nullptr;
		CHECK(cancelNav != nullptr && cancelNav->kind == JsonValue::Kind::Object && cancelNav->objVal.size() == 4u);
		if (cancelNav != nullptr) {
			for (const char* dir : {"up", "down", "left", "right"}) {
				const JsonValue* entry    = cancelNav->Find(dir);
				const JsonValue* boundary = entry != nullptr ? entry->Find("panelBoundary") : nullptr;
				CHECK(boundary != nullptr && boundary->kind == JsonValue::Kind::Bool && boundary->boolVal);
			}
		}
	}

	const auto bgIt     = widgets.find("Background");
	const auto legendIt = widgets.find("Legend");
	CHECK(bgIt != widgets.end());
	if (bgIt != widgets.end()) {
		const JsonValue* bgFields = bgIt->second->Find("fields");
		const JsonValue* bgFile   = bgFields != nullptr ? bgFields->Find("filename") : nullptr;
		CHECK(bgFile != nullptr && bgFile->kind == JsonValue::Kind::String);
		if (bgFile != nullptr) {
			if (controllerMode) {
				CHECK(bgFile->strVal == "Controller/Panel/MainPanelBG_Options");
			} else {
				CHECK(bgFile->strVal == "\\PANEL\\Options\\FrontEndOptionsBG");
			}
		}
	}
	if (controllerMode) {
		CHECK(legendIt != widgets.end());
		if (legendIt != widgets.end()) {
			const JsonValue* legendType   = legendIt->second->Find("type");
			const JsonValue* legendFields = legendIt->second->Find("fields");
			const JsonValue* presets      = legendFields != nullptr ? legendFields->Find("presets") : nullptr;
			CHECK(legendType != nullptr && legendType->kind == JsonValue::Kind::String
			      && legendType->strVal == "ButtonLegendWidget");
			CHECK(presets != nullptr && presets->kind == JsonValue::Kind::Array && presets->arrVal.size() == 2u);
		}
	} else {
		CHECK(legendIt == widgets.end());
	}
}

void TestMultiplayerPanelLayouts() {
	using namespace openloader::core;

	// Confirm the strict JSON parser rejects trailing commas before trusting layout parse results.
	JsonValue bad {};
	CHECK(!ParseStrictJson("{\"a\": 1,}", bad));

	CHECK(std::string_view(kMultiplayerPanelVirtualPath)
	      == "data/global/ui/layouts/openloadermultiplayerpanelhd.json");
	CHECK(std::string_view(kMultiplayerPanelControllerVirtualPath)
	      == "data/global/ui/layouts/controller/openloadermultiplayerpanelhd.json");
	CHECK(BuildOpenLoaderMultiplayerPanelJson() == BuildOpenLoaderMultiplayerPanelJson(false));
	CHECK(BuildOpenLoaderMultiplayerPanelJson(false) != BuildOpenLoaderMultiplayerPanelJson(true));

	VerifyMultiplayerLayout(false);
	VerifyMultiplayerLayout(true);
}

void TestPortStepperHelpers() {
	using namespace openloader::core::multiplayer_ui;

	CHECK(StepHostPort("4000", 1) == 4001u);
	CHECK(StepHostPort("4000", -1) == 3999u);
	CHECK(StepHostPort("1024", -1) == kMinHostPort);
	CHECK(StepHostPort("1025", -1) == kMinHostPort);
	CHECK(StepHostPort("1024", 1) == 1025u);
	CHECK(StepHostPort("65535", 1) == kMaxHostPort);
	CHECK(StepHostPort("65534", 1) == kMaxHostPort);
	CHECK(StepHostPort("65535", -1) == 65534u);
	CHECK(StepHostPort("", 1) == 4001u);
	CHECK(StepHostPort("", -1) == 3999u);
	CHECK(StepHostPort("80", 1) == 4001u);
	CHECK(StepHostPort("99999", -1) == 3999u);
	CHECK(StepHostPort("abc", 1) == 4001u);

	std::array<char, 16> portBuf {};
	std::memcpy(portBuf.data(), "4000", 5);
	CHECK(ApplyPortStepperCommand(portBuf, "PortInc"));
	CHECK(std::string(portBuf.data()) == "4001");
	CHECK(ApplyPortStepperCommand(portBuf, "PortDec"));
	CHECK(std::string(portBuf.data()) == "4000");

	std::memcpy(portBuf.data(), "1024", 5);
	CHECK(ApplyPortStepperCommand(portBuf, "PortDec"));
	CHECK(std::string(portBuf.data()) == "1024");

	std::memcpy(portBuf.data(), "65535", 6);
	CHECK(ApplyPortStepperCommand(portBuf, "PortInc"));
	CHECK(std::string(portBuf.data()) == "65535");

	portBuf.fill('\0');
	CHECK(ApplyPortStepperCommand(portBuf, "PortInc"));
	CHECK(std::string(portBuf.data()) == "4001");

	CHECK(!ApplyPortStepperCommand(portBuf, "PortReset"));
	CHECK(std::string(portBuf.data()) == "4001");
}

void TestJoinFailureFinal() {
	using namespace openloader::core::multiplayer_ui;
	using std::chrono::milliseconds;
	CHECK(!IsJoinFailureFinal(false, 4u, 4u, milliseconds(0)));
	CHECK(!IsJoinFailureFinal(false, 4u, 4u, milliseconds(2000)));
	CHECK(!IsJoinFailureFinal(false, 4u, 4u, milliseconds(14999)));
	CHECK(IsJoinFailureFinal(false, 4u, 4u, milliseconds(15000)));
	CHECK(IsJoinFailureFinal(false, 4u, 5u, milliseconds(0)));
	CHECK(IsJoinFailureFinal(false, 0xFFFFFFFFu, 0u, milliseconds(0)));
	CHECK(IsJoinFailureFinal(true, 4u, 4u, milliseconds(0)));
	CHECK(!IsJoinFailureFinal(false, std::nullopt, std::nullopt, milliseconds(2000)));
	CHECK(!IsJoinFailureFinal(false, std::nullopt, 1u, milliseconds(2000)));
	CHECK(IsJoinFailureFinal(false, std::nullopt, std::nullopt, milliseconds(15000)));
}

} // namespace

int main() {
	TestParsePort();
	TestParseTcpIpEndpoint();
	TestIsLoopbackOrPrivateIpv4();
	TestRecentIps();
	TestKeyEditTranslationAndBufferEditing();
	TestModalClosePreservesInFlightJoinOnCharSelectExit();
	TestMultiplayerPanelLayouts();
	TestPortStepperHelpers();
	TestJoinFailureFinal();
	if (g_failures != 0) {
		std::fprintf(stderr, "%d multiplayer_ui test(s) failed (%d checks)\n", g_failures, g_checks);
		return EXIT_FAILURE;
	}
	std::printf("ol_multiplayer_ui_tests passed (%d checks)\n", g_checks);
	return EXIT_SUCCESS;
}
