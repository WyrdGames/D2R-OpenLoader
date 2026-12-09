/* SPDX-License-Identifier: MIT
 *
 * Contract tests: OL_SERVICE_CHAT (client v1.1 chat.h) [CH-01..CH-08].
 *
 * The service runs over the fakegame chat sites (tests/fakegame/sites/chat):
 * the game's chat path with detour slots and the test host's ol_chat_backend.
 * Every check is an always-on CHECK (also under -DNDEBUG). One case per
 * argv[1]; no argument runs every case.
 */
#include <openloader/chat/chat_service.h>

#include "chat_site.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

using openloader::chat::ChatService;
namespace site = fakegame::chat;

static int g_failures = 0;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            std::fprintf(stderr, "%s(%d): CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                                                \
        }                                                                                \
    } while (0)

namespace {

constexpr ol_plugin kA{1};
constexpr ol_plugin kB{2};
constexpr ol_chat_tab kMainLog{0};

ol_unit MakeUnit(uint32_t type, uint32_t id) {
    return ol_unit{(uint64_t{0xAB} << 56) | (uint64_t{type} << 32) | id};
}

struct Fixture {
    ChatService svc;
    std::vector<std::string> logs;
    std::vector<ol_event_chat_input> inputEvents;
    uint32_t threadMask = OL_THREAD_UI | OL_THREAD_GAME;
    bool runsGame = true;
    uint64_t clock = 1000;
    std::map<std::string, std::string> strings{{"greet", "Hello {0}, you have {1} gold {{ok}}"},
                                               {"bye", "Bye {0}"}};

    explicit Fixture(bool bind = true) {
        site::Reset();
        ChatService::Config c;
        c.threadMask = [this] { return threadMask; };
        c.unitToRef = [](ol_unit u, ol_unit_ref* out) {
            if ((u.value >> 56) != 0xAB) return false;
            out->type = static_cast<uint32_t>((u.value >> 32) & 0xFFFFFF);
            out->id = static_cast<uint32_t>(u.value);
            return true;
        };
        c.refToUnit = [](ol_unit_ref r) { return MakeUnit(r.type, r.id); };
        c.pluginId = [](ol_plugin p) { return p.value == 1 ? std::string("plugin.a") : std::string("plugin.b"); };
        c.playerString = [this](uint32_t playerId, const char* key, std::string* text) -> ol_result {
            auto it = strings.find(key);
            if (it == strings.end()) return OL_ERR_NOT_FOUND;
            *text = (playerId == 2 ? "[de] " : "") + it->second;
            return OL_OK;
        };
        c.runsGame = [this] { return runsGame; };
        c.emitEvent = [this](const ol_event* e) {
            if (e->eventId == OL_EVENT_CHAT_INPUT && e->structSize == sizeof(ol_event_chat_input))
                inputEvents.push_back(*reinterpret_cast<const ol_event_chat_input*>(e));
        };
        c.log = [this](const char* line) { logs.emplace_back(line); };
        c.clockMs = [this] { return clock++; };
        svc.SetConfig(std::move(c));
        if (bind) CHECK(svc.SetBackend(site::Backend(), nullptr) == OL_OK);
    }
    ~Fixture() { site::Reset(); }
    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;

    const ol_chat_api* api() const { return svc.Table(); }

    std::vector<ol_chat_history_entry> History(ol_plugin p, ol_chat_tab tab) {
        uint32_t count = 0;
        api()->enumHistory(p, tab, nullptr, 0, &count);
        std::vector<ol_chat_history_entry> out(count ? count : 1);
        out[0].structSize = sizeof(ol_chat_history_entry);
        uint32_t got = 0;
        const ol_result r = api()->enumHistory(p, tab, out.data(), count, &got);
        CHECK(r == OL_OK);
        out.resize(got);
        return out;
    }
};

bool Contains(const std::vector<std::string>& v, const std::string& s) {
    for (const auto& x : v)
        if (x == s) return true;
    return false;
}

/* A plugin-side sink for getHistoryText and the like. */
struct PluginSink {
    std::string text;
    ol_uix_text_sink view{};
    PluginSink() {
        view.structSize = OL_UIX_TEXT_SINK_V1_SIZE;
        view.maxBytes = 65536;
        view.context = this;
        view.append = [](void* c, const char* t, size_t n) noexcept -> ol_result {
            if (n == OL_TEXT_NUL_TERMINATED) n = std::strlen(t);
            static_cast<PluginSink*>(c)->text.append(t, n);
            return OL_OK;
        };
    }
};

/* ---- Filter and listener helpers ---------------------------------------- */

struct Recorder {
    std::vector<std::string> calls;
    uint32_t decision = OL_DECIDE_PASS;
    std::string rewrite;
    std::string tag;
    ol_chat_message last{};
    std::string lastText;
};

uint32_t OL_CALL RecordingFilter(const ol_chat_message* m, const ol_uix_text_sink* rewrite, void* ud) noexcept {
    auto* r = static_cast<Recorder*>(ud);
    r->calls.push_back(r->tag + ":" + m->text);
    r->last = *m;
    r->lastText = m->text;
    if (!r->rewrite.empty()) rewrite->append(rewrite->context, r->rewrite.c_str(), OL_TEXT_NUL_TERMINATED);
    return r->decision;
}

/* ---- CH-01 --------------------------------------------------------------- */

void test_table_layout() {
    Fixture f;
    const ol_chat_api* t = f.api();
    CHECK(t->structSize == OL_CHAT_API_V1_SIZE);
    CHECK(t->version == OL_CHAT_VERSION);
    CHECK(t->postLine && t->sendPlayerLine && t->send && t->addFilter && t->addTab && t->removeTab &&
          t->appendToTab && t->enumHistory && t->getHistoryText && t->getInputState && t->insertItemLink &&
          t->addItemLinkListener && t->showItemLinkTooltip && t->registerCommand && t->removeHook);
    CHECK(OL_STRUCT_HAS_FIELD(t, ol_chat_api, removeHook));
}

void test_ch01_post_line() {
    Fixture f;
    CHECK(f.api()->postLine(kA, OL_CHAT_LINE_SUCCESS, 0xFF00FF00u, "plugin says hi") == OL_OK);
    CHECK(Contains(site::LogTexts(), "plugin says hi"));
    auto h = f.History(kA, kMainLog);
    CHECK(h.size() == 1);
    if (h.size() == 1) {
        CHECK(h[0].channel == OL_CHAT_CH_PLUGIN);
        CHECK(h[0].lineType == OL_CHAT_LINE_SUCCESS);
        CHECK(h[0].color == 0xFF00FF00u);
        CHECK(std::strcmp(h[0].text, "plugin says hi") == 0);
    }
    CHECK(f.api()->postLine(kA, 99, 0, "x") == OL_ERR_INVALID_ARG);
    CHECK(f.api()->postLine(kA, 0, 0, nullptr) == OL_ERR_INVALID_ARG);
    CHECK(f.api()->postLine(kA, 0, 0, "two\nlines") == OL_ERR_INVALID_ARG);
    CHECK(f.api()->postLine(kA, 0, 0, "\xC0\xAF") == OL_ERR_INVALID_ARG); /* overlong */
    f.threadMask = OL_THREAD_GAME;
    CHECK(f.api()->postLine(kA, 0, 0, "wrong thread") == OL_ERR_WRONG_THREAD);
    CHECK(!Contains(site::LogTexts(), "wrong thread"));
}

void test_ch01_unbound_is_unsupported() {
    Fixture f(false);
    CHECK(f.api()->postLine(kA, 0, 0, "x") == OL_ERR_UNSUPPORTED);
    CHECK(f.api()->send(kA, OL_CHAT_CH_SAY, nullptr, "x") == OL_ERR_UNSUPPORTED);
    ol_chat_input_state s{};
    s.structSize = sizeof(s);
    CHECK(f.api()->getInputState(kA, &s) == OL_ERR_UNSUPPORTED);
}

/* ---- CH-02 --------------------------------------------------------------- */

void test_ch02_send_player_line() {
    Fixture f;
    const char* args[] = {"Ann", "42"};
    CHECK(f.api()->sendPlayerLine(kA, 1, OL_CHAT_LINE_INFO, "greet", args, 2) == OL_OK);
    auto lines = site::PlayerLines(1);
    CHECK(lines.size() == 1 && lines[0] == "Hello Ann, you have 42 gold {ok}");
    /* In that player's language. */
    CHECK(f.api()->sendPlayerLine(kA, 2, OL_CHAT_LINE_INFO, "bye", args, 1) == OL_OK);
    lines = site::PlayerLines(2);
    CHECK(lines.size() == 1 && lines[0] == "[de] Bye Ann");
    /* Missing args are empty. */
    CHECK(f.api()->sendPlayerLine(kA, 3, OL_CHAT_LINE_INFO, "greet", nullptr, 0) == OL_OK);
    CHECK(site::PlayerLines(3).size() == 1 && site::PlayerLines(3)[0] == "Hello , you have  gold {ok}");
    CHECK(f.api()->sendPlayerLine(kA, 1, 0, "nope", nullptr, 0) == OL_ERR_NOT_FOUND);
    const char* nine[9] = {"a", "b", "c", "d", "e", "f", "g", "h", "i"};
    CHECK(f.api()->sendPlayerLine(kA, 1, 0, "greet", nine, 9) == OL_ERR_INVALID_ARG);
    CHECK(f.api()->sendPlayerLine(kA, 1, 0, "greet", nullptr, 1) == OL_ERR_INVALID_ARG);
    CHECK(f.api()->sendPlayerLine(kA, 1, 0, nullptr, nullptr, 0) == OL_ERR_INVALID_ARG);
    /* Game thread only. */
    f.threadMask = OL_THREAD_UI;
    CHECK(f.api()->sendPlayerLine(kA, 1, 0, "greet", args, 2) == OL_ERR_WRONG_THREAD);
    f.threadMask = OL_THREAD_GAME;
    /* A joined client does not run the game. */
    f.runsGame = false;
    CHECK(f.api()->sendPlayerLine(kA, 1, 0, "greet", args, 2) == OL_ERR_UNSUPPORTED);
}

void test_ch02_queued_around_npc_speech() {
    Fixture f;
    const char* a1[] = {"first"};
    const char* a2[] = {"second"};
    f.svc.SetPlayerInSpeech(1, true);
    CHECK(f.api()->sendPlayerLine(kA, 1, 0, "bye", a1, 1) == OL_OK);
    CHECK(f.api()->sendPlayerLine(kA, 1, 0, "bye", a2, 1) == OL_OK);
    CHECK(f.api()->sendPlayerLine(kA, 4, 0, "bye", a2, 1) == OL_OK); /* another player is not talking */
    CHECK(site::PlayerLines(1).empty());
    CHECK(site::PlayerLines(4).size() == 1);
    f.svc.SetPlayerInSpeech(1, false);
    auto lines = site::PlayerLines(1);
    CHECK(lines.size() == 2 && lines[0] == "Bye first" && lines[1] == "Bye second");
    /* The queue is bounded. */
    f.svc.SetPlayerInSpeech(5, true);
    ol_result last = OL_OK;
    for (int i = 0; i < 70 && last == OL_OK; ++i) last = f.api()->sendPlayerLine(kA, 5, 0, "bye", a1, 1);
    CHECK(last == OL_ERR_LIMIT);
}

/* ---- CH-03 --------------------------------------------------------------- */

struct SeqEntry {
    std::vector<std::string>* log;
    const char* name;
};

uint32_t OL_CALL SequenceFilter(const ol_chat_message*, const ol_uix_text_sink*, void* ud) noexcept {
    auto* e = static_cast<SeqEntry*>(ud);
    e->log->push_back(e->name);
    return OL_DECIDE_PASS;
}

void test_ch03_filter_priority_order() {
    Fixture f;
    std::vector<std::string> seq;
    SeqEntry late{&seq, "late"}, early{&seq, "early"}, tieA{&seq, "tieA"}, tieB{&seq, "tieB"};
    ol_chat_hook h{};
    CHECK(f.api()->addFilter(kA, OL_CHAT_DIR_INCOMING, 100, SequenceFilter, &late, &h) == OL_OK);
    CHECK(f.api()->addFilter(kA, OL_CHAT_DIR_INCOMING, -100, SequenceFilter, &early, &h) == OL_OK);
    CHECK(f.api()->addFilter(kB, OL_CHAT_DIR_INCOMING, 7, SequenceFilter, &tieA, &h) == OL_OK);
    CHECK(f.api()->addFilter(kA, OL_CHAT_DIR_INCOMING, 7, SequenceFilter, &tieB, &h) == OL_OK);
    site::Receive(OL_CHAT_CH_SAY, "Bob", "hello");
    /* Lower priority first; ties in registration order; PASS runs the whole chain. */
    CHECK((seq == std::vector<std::string>{"early", "tieA", "tieB", "late"}));
    CHECK(Contains(site::LogTexts(), "hello"));
}

void test_ch03_consume_rewrite_and_message_fields() {
    Fixture f;
    Recorder r;
    ol_chat_hook h{};
    CHECK(f.api()->addFilter(kA, OL_CHAT_DIR_INCOMING, 0, RecordingFilter, &r, &h) == OL_OK);
    site::Receive(OL_CHAT_CH_PARTY, "Bob", "plain");
    CHECK(r.last.structSize == sizeof(ol_chat_message));
    CHECK(r.last.direction == OL_CHAT_DIR_INCOMING);
    CHECK(r.last.channel == OL_CHAT_CH_PARTY);
    CHECK(std::strcmp(r.last.senderName, "Bob") == 0);
    CHECK(r.lastText == "plain");

    r.decision = OL_DECIDE_CONSUME;
    site::Receive(OL_CHAT_CH_SAY, "Bob", "spam");
    CHECK(!Contains(site::LogTexts(), "spam"));

    r.decision = OL_DECIDE_HANDLED;
    r.rewrite = "clean words";
    site::Receive(OL_CHAT_CH_SAY, "Bob", "bad words");
    CHECK(Contains(site::LogTexts(), "clean words"));
    CHECK(!Contains(site::LogTexts(), "bad words"));
    auto hist = f.History(kA, kMainLog);
    CHECK(!hist.empty() && std::strcmp(hist.back().text, "clean words") == 0);
    const size_t before = hist.size();

    /* An empty rewrite counts as CONSUME. */
    r.rewrite.clear();
    site::Receive(OL_CHAT_CH_SAY, "Bob", "vanish");
    CHECK(!Contains(site::LogTexts(), "vanish"));
    CHECK(f.History(kA, kMainLog).size() == before);

    /* An unknown decision counts as PASS and logs one line. */
    r.decision = 77;
    const size_t logs = f.logs.size();
    site::Receive(OL_CHAT_CH_SAY, "Bob", "odd");
    CHECK(Contains(site::LogTexts(), "odd"));
    CHECK(f.logs.size() == logs + 1);
}

void test_ch03_outgoing_and_direction_mask() {
    Fixture f;
    Recorder in, out;
    in.tag = "in";
    out.tag = "out";
    ol_chat_hook h{};
    CHECK(f.api()->addFilter(kA, OL_CHAT_DIR_INCOMING, 0, RecordingFilter, &in, &h) == OL_OK);
    CHECK(f.api()->addFilter(kA, OL_CHAT_DIR_OUTGOING, 0, RecordingFilter, &out, &h) == OL_OK);
    site::Type(OL_CHAT_CH_SAY, "", "typed by player");
    CHECK(in.calls.empty());
    CHECK(out.calls.size() == 1 && out.last.direction == OL_CHAT_DIR_OUTGOING);
    CHECK(Contains(site::WireTexts(), "typed by player"));
    out.decision = OL_DECIDE_CONSUME;
    site::Type(OL_CHAT_CH_SAY, "", "never sent");
    CHECK(!Contains(site::WireTexts(), "never sent"));
    out.decision = OL_DECIDE_HANDLED;
    out.rewrite = "polite";
    site::Type(OL_CHAT_CH_WHISPER, "Ann", "rude");
    CHECK(Contains(site::WireTexts(), "polite"));
    CHECK(std::strcmp(out.last.target, "Ann") == 0);
    /* Outgoing lines are not filed in the log history. */
    CHECK(f.History(kA, kMainLog).empty());
    CHECK(f.api()->addFilter(kA, 0, 0, RecordingFilter, &in, &h) == OL_ERR_INVALID_ARG);
    CHECK(f.api()->addFilter(kA, 0x4, 0, RecordingFilter, &in, &h) == OL_ERR_INVALID_ARG);
    CHECK(f.api()->addFilter(kA, OL_CHAT_DIR_INCOMING, 0, nullptr, &in, &h) == OL_ERR_INVALID_ARG);
    CHECK(f.api()->addFilter(kA, OL_CHAT_DIR_INCOMING, 0, RecordingFilter, &in, nullptr) == OL_ERR_INVALID_ARG);
}

/* ---- CH-04 --------------------------------------------------------------- */

ol_chat_tab_desc TabDesc(const char* name, uint32_t mask) {
    ol_chat_tab_desc d{};
    d.structSize = OL_CHAT_TAB_DESC_V1_SIZE;
    d.channelMask = mask;
    d.name = name;
    d.label = "Tab";
    return d;
}

uint32_t OL_CALL MatchLoot(const ol_chat_message* m, const ol_uix_text_sink*, void*) noexcept {
    return std::strstr(m->text, "rune") ? OL_DECIDE_HANDLED : OL_DECIDE_PASS;
}

void test_ch04_tabs() {
    Fixture f;
    ol_chat_tab party{}, loot{}, other{};
    auto d = TabDesc("plugin.a.party", 1u << OL_CHAT_CH_PARTY);
    CHECK(f.api()->addTab(kA, &d, &party) == OL_OK);
    auto dl = TabDesc("plugin.a.loot", 0);
    dl.match = MatchLoot;
    CHECK(f.api()->addTab(kA, &dl, &loot) == OL_OK);
    CHECK(site::TabIds().size() == 2);
    /* Unique names, plugin id prefix, valid mask, reserved 0. */
    CHECK(f.api()->addTab(kB, &d, &other) == OL_ERR_INVALID_ARG); /* not plugin.b.* */
    auto dup = TabDesc("plugin.a.party", 0);
    CHECK(f.api()->addTab(kA, &dup, &other) == OL_ERR_CONFLICT);
    auto badMask = TabDesc("plugin.a.x", 0x40);
    CHECK(f.api()->addTab(kA, &badMask, &other) == OL_ERR_INVALID_ARG);
    auto badRes = TabDesc("plugin.a.y", 0);
    badRes.reserved = 1;
    CHECK(f.api()->addTab(kA, &badRes, &other) == OL_ERR_INVALID_ARG);
    auto noName = TabDesc("", 0);
    CHECK(f.api()->addTab(kA, &noName, &other) == OL_ERR_INVALID_ARG);

    site::Receive(OL_CHAT_CH_PARTY, "Ann", "party line");
    site::Receive(OL_CHAT_CH_SAY, "Bob", "found a rune");
    site::Receive(OL_CHAT_CH_SAY, "Bob", "say line");
    auto ids = site::TabIds();
    CHECK(ids.size() == 2);
    if (ids.size() == 2) {
        CHECK((site::TabTexts(ids[0]) == std::vector<std::string>{"party line"}));
        CHECK((site::TabTexts(ids[1]) == std::vector<std::string>{"found a rune"}));
    }
    auto ph = f.History(kA, party);
    CHECK(ph.size() == 1 && std::strcmp(ph[0].senderName, "Ann") == 0);
    CHECK(f.History(kA, kMainLog).size() == 3);

    /* appendToTab: own tab only, not the main log. */
    CHECK(f.api()->appendToTab(kA, party, OL_CHAT_LINE_INFO, 0, "note") == OL_OK);
    CHECK(f.History(kA, party).size() == 2);
    CHECK(f.History(kA, kMainLog).size() == 3);
    CHECK(f.api()->appendToTab(kB, party, OL_CHAT_LINE_INFO, 0, "intruder") == OL_ERR_DENIED);
    uint32_t count = 0;
    CHECK(f.api()->enumHistory(kB, party, nullptr, 0, &count) == OL_ERR_DENIED);
    CHECK(f.api()->removeTab(kB, party) == OL_ERR_DENIED);
    CHECK(f.api()->removeTab(kA, party) == OL_OK);
    CHECK(site::TabIds().size() == 1);
    CHECK(f.api()->removeTab(kA, party) == OL_ERR_STALE_HANDLE);
    CHECK(f.api()->appendToTab(kA, party, 0, 0, "gone") == OL_ERR_STALE_HANDLE);
    CHECK(f.api()->removeTab(kA, ol_chat_tab{0}) == OL_ERR_INVALID_ARG);
    /* The name is free again. */
    CHECK(f.api()->addTab(kA, &d, &party) == OL_OK);
}

void test_ch04_history_copy_out() {
    Fixture f;
    std::string longText(600, 'x');
    longText += "END";
    site::Receive(OL_CHAT_CH_SAY, "Bob", "one");
    CHECK(f.api()->postLine(kA, 0, 0, longText.c_str()) == OL_OK);
    site::Receive(OL_CHAT_CH_SAY, "Bob", "three");

    uint32_t count = 0;
    CHECK(f.api()->enumHistory(kA, kMainLog, nullptr, 0, &count) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(count == 3);
    ol_chat_history_entry e[2]{};
    e[0].structSize = sizeof(ol_chat_history_entry);
    CHECK(f.api()->enumHistory(kA, kMainLog, e, 2, &count) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(count == 3);
    CHECK(std::strcmp(e[0].text, "one") == 0); /* oldest first */
    CHECK(std::strlen(e[1].text) == 511);
    CHECK(std::strcmp(e[1].text + 508, "...") == 0);
    CHECK(e[1].timeMs > e[0].timeMs);
    PluginSink full;
    CHECK(f.api()->getHistoryText(kA, kMainLog, 1, &full.view) == OL_OK);
    CHECK(full.text == longText);
    CHECK(f.api()->getHistoryText(kA, kMainLog, 3, &full.view) == OL_ERR_NOT_FOUND);
    PluginSink bad;
    bad.view.structSize = 8;
    CHECK(f.api()->getHistoryText(kA, kMainLog, 0, &bad.view) == OL_ERR_BAD_STRUCT_SIZE);
    CHECK(f.api()->getHistoryText(kA, kMainLog, 0, nullptr) == OL_ERR_INVALID_ARG);

    /* structSize as the stride of an older, smaller entry. */
    const uint32_t oldSize = static_cast<uint32_t>(offsetof(ol_chat_history_entry, senderName));
    std::vector<uint8_t> raw(oldSize * 3 + 16, 0xEE);
    std::memcpy(raw.data(), &oldSize, sizeof(oldSize));
    CHECK(f.api()->enumHistory(kA, kMainLog, reinterpret_cast<ol_chat_history_entry*>(raw.data()), 3, &count) == OL_OK);
    for (int i = 0; i < 3; ++i) {
        uint32_t s = 0;
        std::memcpy(&s, raw.data() + oldSize * i, sizeof(s));
        CHECK(s == oldSize);
    }
    CHECK(raw[oldSize * 3] == 0xEE); /* nothing written past the array */
    /* A newer caller's bigger stride: each element's tail is zero-filled. */
    const uint32_t newSize = static_cast<uint32_t>(sizeof(ol_chat_history_entry) + 24);
    std::vector<uint8_t> wide(newSize * 3, 0xCD);
    std::memcpy(wide.data(), &newSize, sizeof(newSize));
    CHECK(f.api()->enumHistory(kA, kMainLog, reinterpret_cast<ol_chat_history_entry*>(wide.data()), 3, &count) == OL_OK);
    for (uint32_t i = 0; i < 3; ++i) {
        const uint8_t* el = wide.data() + static_cast<size_t>(newSize) * i;
        uint32_t written = 0;
        std::memcpy(&written, el, sizeof(written));
        CHECK(written == sizeof(ol_chat_history_entry));
        CHECK(std::all_of(el + sizeof(ol_chat_history_entry), el + newSize, [](uint8_t b) { return b == 0; }));
    }
    ol_chat_history_entry zero{};
    CHECK(f.api()->enumHistory(kA, kMainLog, &zero, 1, &count) == OL_ERR_BAD_STRUCT_SIZE);
    CHECK(f.api()->enumHistory(kA, kMainLog, nullptr, 1, &count) == OL_ERR_INVALID_ARG);
    CHECK(f.api()->enumHistory(kA, kMainLog, e, 2, nullptr) == OL_ERR_INVALID_ARG);

    /* Per-tab history is bounded by historyLines. */
    ol_chat_tab t{};
    auto d = TabDesc("plugin.a.small", 1u << OL_CHAT_CH_SAY);
    d.historyLines = 3;
    CHECK(f.api()->addTab(kA, &d, &t) == OL_OK);
    for (int i = 0; i < 5; ++i) site::Receive(OL_CHAT_CH_SAY, "Bob", ("n" + std::to_string(i)).c_str());
    auto th = f.History(kA, t);
    CHECK(th.size() == 3 && std::strcmp(th[0].text, "n2") == 0 && std::strcmp(th[2].text, "n4") == 0);
}

/* ---- CH-05 --------------------------------------------------------------- */

void test_ch05_input_state() {
    Fixture f;
    site::SetInput(1, OL_CHAT_CH_PARTY);
    CHECK(f.inputEvents.size() == 1);
    if (!f.inputEvents.empty()) {
        CHECK(f.inputEvents[0].header.eventId == OL_EVENT_CHAT_INPUT);
        CHECK(f.inputEvents[0].open == 1 && f.inputEvents[0].channel == OL_CHAT_CH_PARTY);
    }
    ol_chat_input_state s{};
    s.structSize = sizeof(s);
    CHECK(f.api()->getInputState(kA, &s) == OL_OK);
    CHECK(s.structSize == sizeof(s) && s.open == 1 && s.channel == OL_CHAT_CH_PARTY && s.textLength == 0);
    /* An older caller's smaller struct: only what fits is written. */
    struct {
        ol_chat_input_state st;
        uint32_t guard;
    } small{};
    small.st.structSize = 8;
    small.st.channel = 0xDEADu;
    small.guard = 0xCAFEu;
    CHECK(f.api()->getInputState(kA, &small.st) == OL_OK);
    CHECK(small.st.structSize == 8 && small.st.open == 1 && small.st.channel == 0xDEADu && small.guard == 0xCAFEu);
    struct {
        ol_chat_input_state st;
        uint8_t future[12];
    } big{};
    std::memset(&big, 0xCD, sizeof(big));
    big.st.structSize = sizeof(big);
    CHECK(f.api()->getInputState(kA, &big.st) == OL_OK);
    CHECK(big.st.structSize == sizeof(ol_chat_input_state) && big.st.open == 1);
    CHECK(std::all_of(big.future, big.future + 12, [](uint8_t b) { return b == 0; }));
    ol_chat_input_state z{};
    CHECK(f.api()->getInputState(kA, &z) == OL_ERR_BAD_STRUCT_SIZE);
    CHECK(f.api()->getInputState(kA, nullptr) == OL_ERR_INVALID_ARG);
    site::SetInput(0, OL_CHAT_CH_SAY);
    CHECK(f.inputEvents.size() == 2 && f.inputEvents[1].open == 0);
}

/* ---- CH-06 --------------------------------------------------------------- */

struct LinkRec {
    std::vector<ol_item_link_event> events;
    uint32_t decision = OL_DECIDE_PASS;
};
uint32_t OL_CALL LinkListener(const ol_item_link_event* e, void* ud) noexcept {
    auto* r = static_cast<LinkRec*>(ud);
    r->events.push_back(*e);
    return r->decision;
}

void test_ch06_item_links() {
    Fixture f;
    CHECK(f.api()->insertItemLink(kA, MakeUnit(4, 77)) == OL_OK);
    CHECK(site::InputText() == "[item:4:77]");
    ol_chat_input_state s{};
    s.structSize = sizeof(s);
    CHECK(f.api()->getInputState(kA, &s) == OL_OK && s.open == 1 && s.textLength == 11);
    CHECK(f.api()->insertItemLink(kA, ol_unit{0}) == OL_ERR_INVALID_ARG);
    CHECK(f.api()->insertItemLink(kA, ol_unit{12345}) == OL_ERR_STALE_HANDLE);

    CHECK((site::ActiveHookMask() & 0x2u) == 0); /* nobody listens: the host skips the hook */
    LinkRec first, second;
    ol_chat_hook h1{}, h2{};
    CHECK(f.api()->addItemLinkListener(kA, 5, LinkListener, &second, &h2) == OL_OK);
    CHECK(f.api()->addItemLinkListener(kB, -5, LinkListener, &first, &h1) == OL_OK);
    CHECK((site::ActiveHookMask() & 0x2u) != 0);

    CHECK(site::Link(OL_LINK_EV_CLICK, 900, 4, 77, 1) == OL_DECIDE_PASS);
    CHECK(first.events.size() == 1 && second.events.size() == 1);
    if (!first.events.empty()) {
        const auto& e = first.events[0];
        CHECK(e.structSize == sizeof(ol_item_link_event) && e.kind == OL_LINK_EV_CLICK && e.linkId == 900 &&
              e.button == 1 && e.item.value == MakeUnit(4, 77).value);
    }
    /* HANDLED stops the chain. */
    first.decision = OL_DECIDE_HANDLED;
    CHECK(site::Link(OL_LINK_EV_CLICK, 901, 4, 77, 2) == OL_DECIDE_HANDLED);
    CHECK(first.events.size() == 2 && second.events.size() == 1);
    /* CONSUME stops the stock hover. */
    first.decision = OL_DECIDE_CONSUME;
    CHECK(site::Link(OL_LINK_EV_HOVER, 902, 0, 0, 0) == OL_DECIDE_CONSUME);
    CHECK(first.events.back().item.value == 0 && first.events.back().button == 0);

    CHECK(f.api()->showItemLinkTooltip(kA, 902, 10, 20) == OL_OK);
    CHECK(site::LastTooltipLink() == 902);
    CHECK(f.api()->showItemLinkTooltip(kA, 0, 10, 20) == OL_ERR_INVALID_ARG);

    CHECK(f.api()->removeHook(kA, h2) == OL_OK);
    CHECK(f.api()->removeHook(kB, h1) == OL_OK);
    CHECK((site::ActiveHookMask() & 0x2u) == 0);
    CHECK(f.api()->addItemLinkListener(kA, 0, nullptr, nullptr, &h1) == OL_ERR_INVALID_ARG);
}

/* ---- CH-07 --------------------------------------------------------------- */

struct CmdRec {
    std::vector<std::string> args;
    uint32_t decision = OL_DECIDE_HANDLED;
    std::string reply;
};
uint32_t OL_CALL CmdHandler(const char* args, const ol_uix_text_sink* reply, void* ud) noexcept {
    auto* r = static_cast<CmdRec*>(ud);
    r->args.emplace_back(args);
    if (!r->reply.empty()) reply->append(reply->context, r->reply.c_str(), r->reply.size());
    return r->decision;
}

ol_chat_command_desc CmdDesc(const char* name, CmdRec* rec, uint32_t flags = 0) {
    ol_chat_command_desc d{};
    d.structSize = OL_CHAT_COMMAND_DESC_V1_SIZE;
    d.flags = flags;
    d.name = name;
    d.help = "one line";
    d.handler = CmdHandler;
    d.userData = rec;
    return d;
}

void test_ch07_commands() {
    Fixture f;
    CmdRec roll;
    roll.reply = "rolled 4";
    ol_chat_hook h{};
    auto d = CmdDesc("roll", &roll);
    CHECK(f.api()->registerCommand(kA, &d, &h) == OL_OK);
    CHECK(Contains(site::Commands(), "roll"));
    CHECK(site::Command("/roll 1d6") == static_cast<int32_t>(OL_DECIDE_HANDLED));
    CHECK(roll.args.size() == 1 && roll.args[0] == "1d6");
    CHECK(site::LastCommandReply() == "rolled 4");

    ol_chat_hook other{};
    CmdRec dup;
    auto dd = CmdDesc("roll", &dup);
    CHECK(f.api()->registerCommand(kB, &dd, &other) == OL_ERR_CONFLICT);
    for (const char* bad : {"Roll", "", "a b", "/roll", "abcdefghijabcdefghijabcdefghijabc"}) {
        auto b = CmdDesc(bad, &dup);
        CHECK(f.api()->registerCommand(kA, &b, &other) == OL_ERR_INVALID_ARG);
    }
    auto flags = CmdDesc("flagged", &dup, 0x8);
    CHECK(f.api()->registerCommand(kA, &flags, &other) == OL_ERR_INVALID_ARG);
    auto small = CmdDesc("small", &dup);
    small.structSize = 16;
    CHECK(f.api()->registerCommand(kA, &small, &other) == OL_ERR_BAD_STRUCT_SIZE);
    auto noHandler = CmdDesc("nohandler", &dup);
    noHandler.handler = nullptr;
    CHECK(f.api()->registerCommand(kA, &noHandler, &other) == OL_ERR_INVALID_ARG);

    /* Stock commands: CONFLICT unless OVERRIDE_STOCK. */
    CmdRec help;
    help.decision = OL_DECIDE_PASS;
    auto hs = CmdDesc("help", &help);
    CHECK(f.api()->registerCommand(kA, &hs, &other) == OL_ERR_CONFLICT);
    hs.flags = OL_CHAT_CMD_OVERRIDE_STOCK;
    CHECK(f.api()->registerCommand(kA, &hs, &other) == OL_OK);
    /* PASS on an override lets the stock command run too. */
    CHECK(site::Command("/help") == 0);
    CHECK(help.args.size() == 1);
    CHECK(Contains(site::LogTexts(), "stock:/help"));
    help.decision = OL_DECIDE_HANDLED;
    const size_t logCount = site::LogTexts().size();
    CHECK(site::Command("/help") == static_cast<int32_t>(OL_DECIDE_HANDLED));
    CHECK(site::LogTexts().size() == logCount);

    CHECK(f.api()->removeHook(kA, h) == OL_OK);
    CHECK(!Contains(site::Commands(), "roll"));
    CHECK(site::Command("/roll 1d6") != static_cast<int32_t>(OL_DECIDE_HANDLED));
    CHECK(roll.args.size() == 1);
}

/* ---- CH-08 --------------------------------------------------------------- */

void test_ch08_send() {
    Fixture f;
    CHECK(f.api()->send(kA, OL_CHAT_CH_SAY, nullptr, "from plugin") == OL_OK);
    CHECK(Contains(site::WireTexts(), "from plugin"));
    CHECK(f.api()->send(kA, OL_CHAT_CH_PARTY, "ignored", "to party") == OL_OK);
    CHECK(f.api()->send(kA, OL_CHAT_CH_WHISPER, "Ann", "psst") == OL_OK);
    CHECK(Contains(site::WireTexts(), "psst"));
    CHECK(f.api()->send(kA, OL_CHAT_CH_WHISPER, nullptr, "psst") == OL_ERR_INVALID_ARG);
    CHECK(f.api()->send(kA, OL_CHAT_CH_WHISPER, "", "psst") == OL_ERR_INVALID_ARG);
    CHECK(f.api()->send(kA, OL_CHAT_CH_SYSTEM, nullptr, "x") == OL_ERR_INVALID_ARG);
    CHECK(f.api()->send(kA, OL_CHAT_CH_SERVER, nullptr, "x") == OL_ERR_INVALID_ARG);
    CHECK(f.api()->send(kA, OL_CHAT_CH_PLUGIN, nullptr, "x") == OL_ERR_INVALID_ARG);
    CHECK(f.api()->send(kA, OL_CHAT_CH_SAY, nullptr, "") == OL_ERR_INVALID_ARG);
    CHECK(f.api()->send(kA, OL_CHAT_CH_SAY, nullptr, "a\rb") == OL_ERR_INVALID_ARG);

    /* Outgoing filters see plugin-sent lines first. */
    Recorder out;
    out.decision = OL_DECIDE_CONSUME;
    ol_chat_hook h{};
    CHECK(f.api()->addFilter(kB, OL_CHAT_DIR_OUTGOING, 0, RecordingFilter, &out, &h) == OL_OK);
    CHECK(f.api()->send(kA, OL_CHAT_CH_SAY, nullptr, "blocked") == OL_OK);
    CHECK(out.calls.size() == 1);
    CHECK(!Contains(site::WireTexts(), "blocked"));
    f.threadMask = OL_THREAD_GAME;
    CHECK(f.api()->send(kA, OL_CHAT_CH_SAY, nullptr, "x") == OL_ERR_WRONG_THREAD);
}

/* ---- Re-entrancy --------------------------------------------------------- */

struct Reentrant {
    Fixture* f = nullptr;
    ol_chat_hook self{};
    ol_chat_hook added{};
    int calls = 0;
    ol_result inner = OL_OK;
    std::vector<ol_result> sends;
};

uint32_t OL_CALL SelfRemovingFilter(const ol_chat_message*, const ol_uix_text_sink*, void* ud) noexcept {
    auto* r = static_cast<Reentrant*>(ud);
    ++r->calls;
    r->inner = r->f->api()->removeHook(kA, r->self);
    r->f->api()->addFilter(kA, OL_CHAT_DIR_INCOMING, 0, SelfRemovingFilter, r, &r->added);
    return OL_DECIDE_PASS;
}

uint32_t OL_CALL ReplyingFilter(const ol_chat_message* m, const ol_uix_text_sink*, void* ud) noexcept {
    auto* r = static_cast<Reentrant*>(ud);
    ++r->calls;
    if (std::strcmp(m->text, "ping") == 0) r->sends.push_back(r->f->api()->send(kA, OL_CHAT_CH_SAY, nullptr, "pong"));
    return OL_DECIDE_PASS;
}

uint32_t OL_CALL EchoForeverFilter(const ol_chat_message* m, const ol_uix_text_sink*, void* ud) noexcept {
    auto* r = static_cast<Reentrant*>(ud);
    ++r->calls;
    r->sends.push_back(r->f->api()->send(kA, OL_CHAT_CH_SAY, nullptr, m->text));
    return OL_DECIDE_PASS;
}

uint32_t OL_CALL SelfRemovingListener(const ol_item_link_event*, void* ud) noexcept {
    auto* r = static_cast<Reentrant*>(ud);
    ++r->calls;
    r->inner = r->f->api()->removeHook(kA, r->self);
    return OL_DECIDE_PASS;
}

uint32_t OL_CALL CommandThatUnregisters(const char*, const ol_uix_text_sink* reply, void* ud) noexcept {
    auto* r = static_cast<Reentrant*>(ud);
    ++r->calls;
    r->inner = r->f->api()->removeHook(kA, r->self);
    r->f->api()->postLine(kA, 0, 0, "posted from a command");
    reply->append(reply->context, "bye", 3);
    return OL_DECIDE_HANDLED;
}

void test_reentrant_callbacks() {
    {
        Fixture f;
        Reentrant r;
        r.f = &f;
        CHECK(f.api()->addFilter(kA, OL_CHAT_DIR_INCOMING, 0, SelfRemovingFilter, &r, &r.self) == OL_OK);
        site::Receive(OL_CHAT_CH_SAY, "Bob", "x");
        CHECK(r.calls == 1); /* the filter added inside the chain is not run for this line */
        CHECK(r.inner == OL_OK);
        CHECK(f.api()->removeHook(kA, r.self) == OL_ERR_STALE_HANDLE);
        r.self = r.added;
        site::Receive(OL_CHAT_CH_SAY, "Bob", "y");
        CHECK(r.calls == 2);
        CHECK(Contains(site::LogTexts(), "y"));
    }
    {
        /* A filter that sends from inside an incoming line: the host calls
         * the outgoing decision point while the incoming one is running. */
        Fixture f;
        Reentrant r;
        r.f = &f;
        ol_chat_hook h{};
        CHECK(f.api()->addFilter(kA, OL_CHAT_DIR_INCOMING | OL_CHAT_DIR_OUTGOING, 0, ReplyingFilter, &r, &h) == OL_OK);
        site::Receive(OL_CHAT_CH_SAY, "Bob", "ping");
        CHECK(r.sends.size() == 1 && r.sends[0] == OL_OK);
        CHECK(r.calls == 2); /* incoming "ping", then outgoing "pong" */
        CHECK(Contains(site::WireTexts(), "pong"));
        CHECK(Contains(site::LogTexts(), "ping"));
    }
    {
        /* A filter that would loop forever is cut off at the depth limit. */
        Fixture f;
        Reentrant r;
        r.f = &f;
        ol_chat_hook h{};
        CHECK(f.api()->addFilter(kA, OL_CHAT_DIR_OUTGOING, 0, EchoForeverFilter, &r, &h) == OL_OK);
        CHECK(f.api()->send(kA, OL_CHAT_CH_SAY, nullptr, "echo") == OL_OK);
        CHECK(r.calls == static_cast<int>(ChatService::kMaxDepth));
        /* The innermost send is refused (it returns first); the outer ones went out. */
        CHECK(r.sends.size() == ChatService::kMaxDepth);
        CHECK(!r.sends.empty() && r.sends.front() == OL_ERR_LIMIT);
        CHECK(std::count(r.sends.begin(), r.sends.end(), OL_ERR_LIMIT) == 1);
    }
    {
        Fixture f;
        Reentrant r;
        r.f = &f;
        CHECK(f.api()->addItemLinkListener(kA, 0, SelfRemovingListener, &r, &r.self) == OL_OK);
        site::Link(OL_LINK_EV_CLICK, 5, 4, 1, 1);
        site::Link(OL_LINK_EV_CLICK, 5, 4, 1, 1);
        CHECK(r.calls == 1 && r.inner == OL_OK);
    }
    {
        Fixture f;
        Reentrant r;
        r.f = &f;
        ol_chat_command_desc d{};
        d.structSize = OL_CHAT_COMMAND_DESC_V1_SIZE;
        d.name = "once";
        d.handler = CommandThatUnregisters;
        d.userData = &r;
        CHECK(f.api()->registerCommand(kA, &d, &r.self) == OL_OK);
        CHECK(site::Command("/once") == static_cast<int32_t>(OL_DECIDE_HANDLED));
        CHECK(r.inner == OL_OK && site::LastCommandReply() == "bye");
        CHECK(Contains(site::LogTexts(), "posted from a command"));
        CHECK(site::Command("/once") == -7); /* unknown now */
    }
}

/* ---- Ownership, unload, struct sizes ------------------------------------ */

void test_hook_ownership() {
    Fixture f;
    Recorder r;
    ol_chat_hook h{};
    CHECK(f.api()->addFilter(kA, OL_CHAT_DIR_INCOMING, 0, RecordingFilter, &r, &h) == OL_OK);
    CHECK(h.value != 0);
    CHECK(f.api()->removeHook(kB, h) == OL_ERR_DENIED);
    CHECK(f.api()->removeHook(kA, ol_chat_hook{0}) == OL_ERR_INVALID_ARG);
    CHECK(f.api()->removeHook(kA, ol_chat_hook{999999}) == OL_ERR_STALE_HANDLE);
    CHECK(f.api()->removeHook(kA, h) == OL_OK);
    CHECK(f.api()->removeHook(kA, h) == OL_ERR_STALE_HANDLE);
    /* Handles are not reused. */
    ol_chat_hook h2{};
    CHECK(f.api()->addFilter(kA, OL_CHAT_DIR_INCOMING, 0, RecordingFilter, &r, &h2) == OL_OK);
    CHECK(h2.value != h.value);
}

void test_unload_cleanup() {
    Fixture f;
    Recorder ra, rb;
    ol_chat_hook h{};
    ol_chat_tab tab{};
    CHECK(f.api()->addFilter(kA, OL_CHAT_DIR_INCOMING, 0, RecordingFilter, &ra, &h) == OL_OK);
    CHECK(f.api()->addFilter(kB, OL_CHAT_DIR_INCOMING, 0, RecordingFilter, &rb, &h) == OL_OK);
    auto d = TabDesc("plugin.a.tab", 0x3F);
    CHECK(f.api()->addTab(kA, &d, &tab) == OL_OK);
    CmdRec cmd;
    auto cd = CmdDesc("acmd", &cmd);
    CHECK(f.api()->registerCommand(kA, &cd, &h) == OL_OK);
    LinkRec link;
    CHECK(f.api()->addItemLinkListener(kA, 0, LinkListener, &link, &h) == OL_OK);
    CHECK(site::ActiveHookMask() == 0x7u);

    f.svc.OnPluginUnload(kA);
    CHECK(site::TabIds().empty());
    CHECK(site::Commands().empty());
    CHECK(site::ActiveHookMask() == 0x1u);
    site::Receive(OL_CHAT_CH_SAY, "Bob", "after");
    CHECK(ra.calls.empty());
    CHECK(rb.calls.size() == 1);
    site::Link(OL_LINK_EV_CLICK, 1, 4, 1, 1);
    CHECK(link.events.empty());
    CHECK(f.api()->appendToTab(kA, tab, 0, 0, "x") == OL_ERR_STALE_HANDLE);
}

void test_struct_size_forward_compat() {
    Fixture f;
    /* A newer caller's bigger desc: the tail is ignored. */
    struct {
        ol_chat_tab_desc d;
        uint64_t futureField;
    } bigTab{};
    bigTab.d = TabDesc("plugin.a.big", 1u << OL_CHAT_CH_SAY);
    bigTab.d.structSize = sizeof(bigTab);
    bigTab.futureField = 0xFFFFFFFFFFFFFFFFull;
    ol_chat_tab t{};
    CHECK(f.api()->addTab(kA, &bigTab.d, &t) == OL_OK);
    auto small = TabDesc("plugin.a.small", 0);
    small.structSize = OL_CHAT_TAB_DESC_V1_SIZE - 1;
    CHECK(f.api()->addTab(kA, &small, &t) == OL_ERR_BAD_STRUCT_SIZE);

    CmdRec rec;
    struct {
        ol_chat_command_desc d;
        uint32_t future[4];
    } bigCmd{};
    bigCmd.d = CmdDesc("bigcmd", &rec);
    bigCmd.d.structSize = sizeof(bigCmd);
    ol_chat_hook h{};
    CHECK(f.api()->registerCommand(kA, &bigCmd.d, &h) == OL_OK);
}

void test_backend_and_hook_validation() {
    Fixture f(false);
    ol_chat_backend b = *site::Backend();
    b.structSize = OL_CHAT_BACKEND_V1_SIZE - 8;
    CHECK(f.svc.SetBackend(&b, nullptr) == OL_ERR_BAD_STRUCT_SIZE);
    b = *site::Backend();
    b.reserved = 1;
    CHECK(f.svc.SetBackend(&b, nullptr) == OL_ERR_BAD_STRUCT_SIZE);
    CHECK(f.svc.SetBackend(site::Backend(), nullptr) == OL_OK);
    CHECK(f.svc.ActiveHookMask() == 0x1u);

    /* The host's message hook ignores malformed lines (PASS). */
    Recorder r;
    ol_chat_hook h{};
    CHECK(f.api()->addFilter(kA, OL_CHAT_DIR_INCOMING, 0, RecordingFilter, &r, &h) == OL_OK);
    ol_chat_be_message m{};
    m.structSize = sizeof(m) - 8;
    m.direction = OL_CHAT_DIR_INCOMING;
    m.text = "short struct";
    CHECK(f.svc.OnMessage(&m, nullptr) == OL_DECIDE_PASS);
    m.structSize = sizeof(m);
    m.direction = OL_CHAT_DIR_INCOMING | OL_CHAT_DIR_OUTGOING;
    CHECK(f.svc.OnMessage(&m, nullptr) == OL_DECIDE_PASS);
    m.direction = OL_CHAT_DIR_INCOMING;
    m.text = nullptr;
    CHECK(f.svc.OnMessage(&m, nullptr) == OL_DECIDE_PASS);
    CHECK(f.svc.OnMessage(nullptr, nullptr) == OL_DECIDE_PASS);
    CHECK(r.calls.empty());
    /* A rewrite the host cannot take: the line passes unchanged. */
    r.decision = OL_DECIDE_HANDLED;
    r.rewrite = "new";
    m.text = "old";
    CHECK(f.svc.OnMessage(&m, nullptr) == OL_DECIDE_PASS);
    auto hist = f.History(kA, kMainLog);
    CHECK(!hist.empty() && std::strcmp(hist.back().text, "old") == 0);
    /* Long sender names are cut on a UTF-8 boundary. */
    std::string longName;
    for (int i = 0; i < 40; ++i) longName += "\xC3\xA9"; /* 80 bytes of 'é' */
    m.senderName = longName.c_str();
    r.decision = OL_DECIDE_PASS;
    r.rewrite.clear();
    CHECK(f.svc.OnMessage(&m, nullptr) == OL_DECIDE_PASS);
    CHECK(std::strlen(r.last.senderName) == 62);
}

struct Case {
    const char* name;
    void (*fn)();
};

const Case kCases[] = {
    {"table_layout", test_table_layout},
    {"ch01_post_line", test_ch01_post_line},
    {"ch01_unbound_is_unsupported", test_ch01_unbound_is_unsupported},
    {"ch02_send_player_line", test_ch02_send_player_line},
    {"ch02_queued_around_npc_speech", test_ch02_queued_around_npc_speech},
    {"ch03_filter_priority_order", test_ch03_filter_priority_order},
    {"ch03_consume_rewrite_and_message_fields", test_ch03_consume_rewrite_and_message_fields},
    {"ch03_outgoing_and_direction_mask", test_ch03_outgoing_and_direction_mask},
    {"ch04_tabs", test_ch04_tabs},
    {"ch04_history_copy_out", test_ch04_history_copy_out},
    {"ch05_input_state", test_ch05_input_state},
    {"ch06_item_links", test_ch06_item_links},
    {"ch07_commands", test_ch07_commands},
    {"ch08_send", test_ch08_send},
    {"reentrant_callbacks", test_reentrant_callbacks},
    {"hook_ownership", test_hook_ownership},
    {"unload_cleanup", test_unload_cleanup},
    {"struct_size_forward_compat", test_struct_size_forward_compat},
    {"backend_and_hook_validation", test_backend_and_hook_validation},
};

} // namespace

int main(int argc, char** argv) {
    int ran = 0;
    for (const Case& c : kCases) {
        if (argc > 1 && std::strcmp(argv[1], c.name) != 0) continue;
        const int before = g_failures;
        c.fn();
        std::printf("%s %s\n", g_failures == before ? "PASS" : "FAIL", c.name);
        ++ran;
    }
    if (ran == 0) {
        std::fprintf(stderr, "unknown case %s\n", argc > 1 ? argv[1] : "");
        return 2;
    }
    std::printf("chat contract: %d case(s), %d failure(s)\n", ran, g_failures);
    return g_failures == 0 ? 0 : 1;
}
