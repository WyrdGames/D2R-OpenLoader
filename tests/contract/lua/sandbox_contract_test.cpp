/* SPDX-License-Identifier: MIT
 * Contract test (W2-L7): the read-only UI sandbox of openloader-lua
 * (docs/design/lua-ui-push.md section 5): no escape to io/os/debug/package,
 * load, bytecode, string.dump, metatables of protected tables, rawset, __gc;
 * the instruction budget and heap cap (and that pcall cannot swallow them);
 * read-only server.constants; require between pushed modules; bindings that
 * only read and draw; lifetime on unload, RESET and the end of the join. */
#include "lua_test_support.hpp"

#include "ui_sandbox.hpp"

#include <chrono>
#include <map>

using namespace lua_test;
using namespace openloader::lua;

namespace {

struct FakeHost final : SandboxHost {
    std::vector<std::string> logs;
    std::map<uint32_t, std::string> overlays;
    std::map<uint32_t, std::vector<std::string>> drawn;
    std::map<uint32_t, std::string> markers;
    uint32_t next = 1;
    void log(std::string_view line) override { logs.emplace_back(line); }
    bool query(std::string_view key, SandboxValue& out) override {
        if (key == "player.life") { out = SandboxValue::ofNumber(42); return true; }
        if (key == "area.name") { out = SandboxValue::ofString("Rogue Camp"); return true; }
        return false;
    }
    uint32_t createOverlay(std::string_view module, std::string_view name) override {
        overlays[next] = std::string(module) + "." + std::string(name);
        return next++;
    }
    void drawText(uint32_t id, double, double, std::string_view text, uint32_t) override { drawn[id].emplace_back(text); }
    void clearOverlay(uint32_t id) override { drawn[id].clear(); }
    void destroyOverlay(uint32_t id) override { overlays.erase(id); drawn.erase(id); }
    uint32_t addMarker(std::string_view, double, double, std::string_view label) override {
        markers[next] = std::string(label);
        return next++;
    }
    void removeMarker(uint32_t id) override { markers.erase(id); }
    size_t logsContaining(const std::string& n) const {
        size_t c = 0;
        for (const auto& l : logs) c += l.find(n) != std::string::npos;
        return c;
    }
};

uint32_t g_update = 1;

PushedUpdate module(const std::string& name, const std::string& src, bool replace = false) {
    PushedUpdate u;
    u.op = OL_NET_UI_OP_MODULE;
    u.updateId = g_update++;
    u.flags = OL_UI_PUSH_SIGNED | OL_UI_PUSH_LISTED | (replace ? OL_UI_PUSH_REPLACE : 0u);
    u.name = name;
    u.payload.assign(src.begin(), src.end());
    openloader::olnet::sha256(u.payload.data(), u.payload.size(), u.sha256);
    return u;
}

std::unique_ptr<UiSandbox> make(FakeHost& h, uint32_t budget = 0, uint32_t kib = 0) {
    auto sb = UiSandbox::create(h, UiSandbox::limitsFor(budget, kib));
    CHECK(sb != nullptr);
    return sb;
}

/* Runs `expr` inside a pushed module and returns field "r" of its result. */
SandboxValue eval(UiSandbox& sb, const std::string& body) {
    static int n = 0;
    std::string name = "probe" + std::to_string(n++);
    bool ok = sb.apply(module(name, body));
    CHECK(ok);
    SandboxValue v;
    if (!sb.moduleField(name, "r", v)) v = SandboxValue();
    return v;
}

bool isTrue(const SandboxValue& v) { return v.kind == SandboxValue::Bool && v.boolean; }

/* ---- escapes ------------------------------------------------------------------- */

void test_dangerous_globals_absent() {
    FakeHost h;
    auto sb = make(h);
    for (const char* g : {"io", "os", "debug", "package", "load", "loadstring", "dofile", "loadfile", "coroutine",
                          "chat", "net", "http", "websocket", "config", "hooks", "research", "items", "input"}) {
        SandboxValue v = eval(*sb, std::string("return { r = (") + g + " == nil) }");
        CHECK(isTrue(v));
        if (!isTrue(v)) std::fprintf(stderr, "  global present: %s\n", g);
    }
    CHECK(isTrue(eval(*sb, "return { r = string.dump == nil }")));
    CHECK(isTrue(eval(*sb, "return { r = (\"\").dump == nil }")));
    /* collectgarbage: count only. */
    CHECK(isTrue(eval(*sb, "return { r = type(collectgarbage('count')) == 'number' }")));
    CHECK(isTrue(eval(*sb, "return { r = not pcall(collectgarbage) and not pcall(collectgarbage, 'stop') }")));
}

void test_bytecode_refused() {
    FakeHost h;
    auto sb = make(h);
    std::string bc = "\x1bLua";
    bc += std::string(20, '\0');
    CHECK(!sb->apply(module("bc", bc)));
    CHECK(sb->moduleDisabled("bc"));
    CHECK_EQ(h.logsContaining("reason=bytecode"), 1u);
}

void test_protected_tables() {
    FakeHost h;
    auto sb = make(h);
    /* Library tables are read-only proxies with locked metatables. */
    CHECK(isTrue(eval(*sb, "return { r = not pcall(function() string.rep = nil end) }")));
    CHECK(isTrue(eval(*sb, "return { r = not pcall(function() math.pi = 3 end) }")));
    CHECK(isTrue(eval(*sb, "return { r = not pcall(rawset, string, 'rep', print) }")));
    CHECK(isTrue(eval(*sb, "return { r = getmetatable(string) == false }")));
    CHECK(isTrue(eval(*sb, "return { r = getmetatable('') == false }")));
    CHECK(isTrue(eval(*sb, "return { r = not pcall(setmetatable, string, {}) }")));
    /* pairs works on a proxy but never hands out the hidden table. */
    CHECK(isTrue(eval(*sb, R"(
        local n, state = 0, select(2, pairs(math))
        for k, v in pairs(math) do n = n + 1 end
        return { r = n > 10 and state == math and not pcall(function() state.pi = 1 end) })")));
    /* A module cannot change what another module sees. */
    sb->apply(module("shadow", "_G.string = {} _G.math = nil return { }"));
    CHECK(isTrue(eval(*sb, "return { r = string.rep ~= nil and math.pi ~= nil }")));
    sb->apply(module("writer", "x_global = 1 return { }"));
    CHECK(isTrue(eval(*sb, "return { r = x_global == nil }")));
    /* setmetatable with __gc is refused (finalizers would run outside the budget). */
    CHECK(isTrue(eval(*sb, "return { r = not pcall(setmetatable, {}, { __gc = function() end }) }")));
    /* Own tables work normally. */
    CHECK(isTrue(eval(*sb, "local t = setmetatable({}, { __index = function() return 5 end }) "
                           "rawset(t, 'a', 1) return { r = t.a == 1 and t.b == 5 }")));
}

void test_load_and_require_paths() {
    FakeHost h;
    auto sb = make(h);
    CHECK(sb->apply(module("lib", "return { greet = function() return 'hi' end, v = 3 }")));
    CHECK(isTrue(eval(*sb, "local lib = require('lib') return { r = lib.greet() == 'hi' and lib.v == 3 }")));
    /* require only knows held modules: no file system, no C loaders. */
    CHECK(isTrue(eval(*sb, "return { r = not pcall(require, 'os') and not pcall(require, '../../evil') }")));
    sb->unload("lib");
    CHECK(isTrue(eval(*sb, "return { r = not pcall(require, 'lib') }")));
}

/* ---- limits --------------------------------------------------------------------- */

void test_instruction_budget() {
    FakeHost h;
    auto sb = make(h, 100000);
    /* An endless load-time loop: the module is disabled, the sandbox lives on. */
    CHECK(!sb->apply(module("spin", "while true do end")));
    CHECK(sb->moduleDisabled("spin"));
    CHECK_EQ(h.logsContaining("module=spin reason=instruction_budget"), 1u);
    /* pcall cannot swallow the budget. */
    CHECK(!sb->apply(module("sneaky", "while true do pcall(function() while true do end end) end")));
    CHECK(sb->moduleDisabled("sneaky"));
    CHECK(!sb->apply(module("sneaky2", "while true do xpcall(function() while true do end end, function() while true do end end) end")));
    CHECK(sb->moduleDisabled("sneaky2"));
    /* A listener that loops: disabled at dispatch, until its next update. */
    CHECK(sb->apply(module("ticker", "events.on('frame', function() while true do end end) return {}")));
    CHECK_EQ(sb->listenerCount(), 1u);
    sb->dispatch("frame", {});
    CHECK(sb->moduleDisabled("ticker"));
    CHECK_EQ(sb->listenerCount(), 0u);
    CHECK_EQ(h.logsContaining("ui_module_disabled module=ticker reason=instruction_budget"), 1u);
    /* The next update brings it back. */
    CHECK(sb->apply(module("ticker", "return { r = true }")));
    CHECK(sb->hasModule("ticker"));
    /* A message handler that loops also stops (it runs outside the hook). */
    CHECK(!sb->apply(module("handler", "xpcall(function() while true do end end, function() while true do end end)")));
    CHECK(sb->moduleDisabled("handler"));
    /* xpcall still behaves as xpcall for ordinary errors. */
    CHECK(isTrue(eval(*sb, R"(
        local ok, v = xpcall(function(a) error({ code = a }) end, function(e) return e.code + 1 end, 41)
        local ok2, a, b = xpcall(function(x, y) return x, y end, print, 1, 2)
        local ok3, m = xpcall(error, function() error('again') end, 'x')
        return { r = ok == false and v == 42 and ok2 and a == 1 and b == 2 and ok3 == false and m ~= nil })")));
    /* Normal work fits. */
    CHECK(isTrue(eval(*sb, "local s = 0 for i = 1, 1000 do s = s + i end return { r = s == 500500 }")));
}

void test_memory_cap() {
    FakeHost h;
    auto sb = make(h, 0, 1024); /* 1 MiB */
    CHECK(!sb->apply(module("hog", "local t = {} for i = 1, 1e7 do t[i] = string.rep('x', 64) .. i end return t")));
    CHECK(sb->moduleDisabled("hog"));
    CHECK_EQ(h.logsContaining("module=hog reason=memory"), 1u);
    CHECK(!sb->apply(module("rep", "return { s = string.rep('x', 64 * 1024 * 1024) }")));
    CHECK(!sb->apply(module("caught", "local ok = pcall(string.rep, 'x', 1 << 26) local t = {} for i = 1, 1e7 do t[i] = {} end return {}")));
    CHECK(sb->vm().memoryUsed() <= sb->vm().memoryLimit());
    /* After a collection, ordinary modules still load. */
    CHECK(isTrue(eval(*sb, "return { r = #string.rep('a', 1000) == 1000 }")));
}

void test_limits_clamp() {
    SandboxLimits l = UiSandbox::limitsFor(0, 0);
    CHECK_EQ(l.instructionBudget, UiSandbox::kDefaultInstructionBudget);
    CHECK_EQ(l.memoryBytes, (size_t)UiSandbox::kDefaultMemoryKiB * 1024u);
    l = UiSandbox::limitsFor(0xFFFFFFFFu, 0xFFFFFFFFu);
    CHECK_EQ(l.instructionBudget, UiSandbox::kMaxInstructionBudget); /* never above the client's maximum */
    CHECK_EQ(l.memoryBytes, (size_t)UiSandbox::kMaxMemoryKiB * 1024u);
    l = UiSandbox::limitsFor(5000, 512);
    CHECK_EQ(l.instructionBudget, 5000u);
    CHECK_EQ(l.memoryBytes, 512u * 1024u);
}

void test_pattern_bounds() {
    FakeHost h;
    auto sb = make(h);
    CHECK(isTrue(eval(*sb, "return { r = string.find('hello world', 'o w') == 5 and ('abc'):match('b') == 'b' }")));
    CHECK(isTrue(eval(*sb, "local s = string.rep('a', 70000) return { r = not pcall(string.find, s, 'a') }")));
    CHECK(isTrue(eval(*sb, "return { r = not pcall(string.gsub, 'x', string.rep('.', 600), '') }")));
}

/* ---- constants -------------------------------------------------------------------- */

void test_constants_read_only() {
    FakeHost h;
    auto sb = make(h);
    PushedUpdate c;
    c.op = OL_NET_UI_OP_CONSTANTS;
    c.name = "theme";
    Bytes v8;
    putU64(v8, 7);
    c.payload = buildConstants({{OL_NET_UI_CONST_INT, "gold", v8},
                                {OL_NET_UI_CONST_STRING, "title", bytesOf("Hello")},
                                {OL_NET_UI_CONST_BOOL, "on", {1}},
                                {OL_NET_UI_CONST_COLOR, "red", {0x00, 0x00, 0xFF, 0xFF}}});
    CHECK(sb->apply(c));
    CHECK(sb->hasConstants("theme"));
    CHECK(isTrue(eval(*sb, "local t = server.constants.theme return { r = t.gold == 7 and t.title == 'Hello' "
                           "and t.on == true and t.red == 0xFFFF0000 }")));
    CHECK(isTrue(eval(*sb, "return { r = not pcall(function() server.constants.theme.gold = 8 end) }")));
    CHECK(isTrue(eval(*sb, "return { r = not pcall(function() server.constants.other = {} end) }")));
    CHECK(isTrue(eval(*sb, "return { r = not pcall(function() server.constants = nil end) }")));
    CHECK(isTrue(eval(*sb, "return { r = not pcall(rawset, server.constants, 'x', 1) }")));
    CHECK(isTrue(eval(*sb, "return { r = server.constants.theme.gold == 7 }")));
    /* A new CONSTANTS replaces the whole group. */
    c.payload = buildConstants({{OL_NET_UI_CONST_BOOL, "on", {0}}});
    CHECK(sb->apply(c));
    CHECK(isTrue(eval(*sb, "local t = server.constants.theme return { r = t.gold == nil and t.on == false }")));
    sb->removeConstants("theme");
    CHECK(isTrue(eval(*sb, "return { r = server.constants.theme == nil }")));
}

/* ---- bindings and lifetime ---------------------------------------------------------- */

void test_bindings_read_and_draw() {
    FakeHost h;
    auto sb = make(h);
    CHECK(sb->apply(module("hud", R"(
        local o = ui.overlay('main')
        o:text(10, 20, 'Life: ' .. world.get('player.life'))
        local m = automap.marker(1, 2, 'Here')
        events.on('frame', function(n) o:clear() o:text(0, 0, world.get('area.name')) end)
        return { r = world.get('nope') == nil and m ~= nil }
    )")));
    SandboxValue v;
    CHECK(sb->moduleField("hud", "r", v) && isTrue(v));
    CHECK_EQ(h.overlays.size(), 1u);
    CHECK_EQ(h.markers.size(), 1u);
    CHECK(h.overlays.begin()->second == "hud.main");
    CHECK(h.drawn[h.overlays.begin()->first] == std::vector<std::string>({"Life: 42.0"}));
    sb->dispatch("frame", {SandboxValue::ofNumber(1)});
    CHECK(h.drawn[h.overlays.begin()->first] == std::vector<std::string>({"Rogue Camp"}));
    /* Handles are read-only. */
    CHECK(isTrue(eval(*sb, "local o = ui.overlay('x') return { r = not pcall(function() o.id = 99 end) }")));
    /* print is rate-limited and goes to the host log. */
    sb->apply(module("noisy", "for i = 1, 100 do print('line', i) end return {}"));
    CHECK_EQ(h.logsContaining("module=noisy print="), (size_t)UiSandbox::kPrintLinesPerCall);
}

void test_lifetime() {
    FakeHost h;
    {
        auto sb = make(h);
        CHECK(sb->apply(module("a", "ui.overlay('one') automap.marker(0, 0, 'm') events.on('frame', print) return {}")));
        CHECK(sb->apply(module("b", "ui.overlay('two') return {}")));
        CHECK_EQ(h.overlays.size(), 2u);
        /* UNLOAD removes what that module created. */
        sb->unload("a");
        CHECK_EQ(h.overlays.size(), 1u);
        CHECK_EQ(h.markers.size(), 0u);
        CHECK_EQ(sb->listenerCount(), 0u);
        /* A REPLACE swaps instances: the old one's objects go. */
        CHECK(sb->apply(module("b", "ui.overlay('three') return {}", true)));
        CHECK_EQ(h.overlays.size(), 1u);
        CHECK(h.overlays.begin()->second == "b.three");
        /* A failing REPLACE keeps the previous module and its objects. */
        CHECK(!sb->apply(module("b", "ui.overlay('four') error('boom')", true)));
        CHECK(sb->hasModule("b"));
        CHECK_EQ(h.overlays.size(), 1u);
        CHECK(h.overlays.begin()->second == "b.three");
        CHECK_EQ(h.logsContaining("module=b reason=runtime action=kept_previous"), 1u);
        /* RESET removes everything. */
        CHECK(sb->apply(module("c", "ui.overlay('five') return {}")));
        sb->reset();
        CHECK(h.overlays.empty());
        CHECK(sb->modules().empty());
        CHECK(sb->apply(module("d", "ui.overlay('six') return {}")));
    }
    /* The end of the join (sandbox destroyed) removes the rest. */
    CHECK(h.overlays.empty());
    CHECK(h.markers.empty());
}

void test_syntax_error_logged_once() {
    FakeHost h;
    auto sb = make(h);
    CHECK(!sb->apply(module("broken", "return {")));
    CHECK(sb->moduleDisabled("broken"));
    CHECK_EQ(h.logsContaining("event=ui_module_failed module=broken reason=syntax"), 1u);
    CHECK(!sb->apply(module("thrower", "error({})")));
    CHECK_EQ(h.logsContaining("(error object is a table value)"), 1u);
}

}

/* Work inside C string functions is charged to the instruction budget: a
 * backtracking pattern or a loop over large strings stops at the budget instead
 * of freezing the game thread (third_party/lua local patch, lua_vm.hpp). */
void test_c_string_work_is_budgeted() {
    static const char* const kPayloads[] = {
        "string.find(string.rep('a', 60000), '.-b')",
        "local s = string.rep('a', 60000) string.find(s, 'a*a*a*b')",
        "local s = string.rep('a', 65536) for i = 1, 1e6 do s:upper() end",
        "local s = string.rep('a', 65536) while true do pcall(string.find, s, 'a*a*a*b') end",
        "local s = string.rep('a', 60000) for i = 1, 1e6 do s:gsub('a-b', 'x') end",
        "local s = string.rep('ab', 30000) for i = 1, 1e6 do for w in s:gmatch('a.-b') do end end",
        "string.rep('x', 1 << 53)",
        "local s = string.rep('x', 65536) for i = 1, 1e6 do local t = { s, s } table.concat(t) end",
        "local s = string.rep('a', 65536) for i = 1, 1e6 do s:reverse() s:lower() s:byte(1, 64) "
        "string.format('%s', s) end",
    };
    for (uint32_t budget : {0u, UiSandbox::kMaxInstructionBudget}) {
        int i = 0;
        for (const char* payload : kPayloads) {
            FakeHost h;
            auto sb = make(h, budget);
            std::string name = "cpu" + std::to_string(i++);
            const auto t0 = std::chrono::steady_clock::now();
            const bool applied = sb->apply(module(name, std::string(payload) + " return {}"));
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now() - t0).count();
            CHECK(!applied);
            CHECK(sb->moduleDisabled(name));
            CHECK_EQ(h.logsContaining("module=" + name + " reason=instruction_budget"), 1u);
            if (budget == 0) {
                if (ms >= 1000) std::fprintf(stderr, "payload took %lld ms: %s\n", (long long)ms, payload);
                CHECK(ms < 1000);
            }
        }
    }
    /* Ordinary string work still fits the default budget. */
    FakeHost h;
    auto sb = make(h);
    CHECK(isTrue(eval(*sb, R"(
        local n = 0
        for i = 1, 200 do
            local line = string.format('%s: %d/%d', 'Life', i, 200)
            if line:find('^Life') and line:match('(%d+)/') == tostring(i) then n = n + 1 end
            line = line:upper():gsub('LIFE', 'HP')
        end
        return { r = n == 200 and string.rep('ab', 3, ',') == 'ab,ab,ab' })")));
}

/* A payload must stop at the budget (default limits) in well under a second. */
void expectBudgetStop(const char* payload, int index, uint32_t budget = 0, uint32_t kib = 0) {
    FakeHost h;
    auto sb = make(h, budget, kib);
    const std::string name = "stop" + std::to_string(index);
    const auto t0 = std::chrono::steady_clock::now();
    const bool applied = sb->apply(module(name, std::string(payload) + "\nreturn {}"));
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - t0).count();
    CHECK(!applied);
    CHECK(sb->moduleDisabled(name));
    const bool stopped = h.logsContaining("module=" + name + " reason=instruction_budget") == 1;
    CHECK(stopped);
    CHECK(ms < 1000);
    if (!stopped || ms >= 1000) {
        std::fprintf(stderr, "payload %d (%lld ms): %s\n", index, (long long)ms, payload);
        for (const auto& l : h.logs) std::fprintf(stderr, "  log: %s\n", l.c_str());
    }
}

/* Round 2 of the review: the C library and the Lua core charge all work that
 * grows with an operand, not only the string functions. */
void test_c_library_and_core_work_is_budgeted() {
    static const char* const kPayloads[] = {
        /* reported */
        "table.move({}, 1, 1 << 40, 1)",
        "local t = {} for i = 1, 1e5 do t[i] = i end "
        "for i = 1, 1e6 do table.insert(t, 1, 0) table.remove(t, 1) end",
        "local s = string.rep('a', 1 << 20) for i = 1, 1e6 do utf8.len(s) end",
        "local s = string.rep('(', 65536) for i = 1, 1e6 do string.find(s, '%b()') end",
        "string.rep('x', 2^53)",
        "string.rep('x', '9007199254740992')",
        /* the rest of the audit: library functions */
        "local s = string.rep('a', 1 << 20) for i = 1, 1e6 do utf8.offset(s, -1) end",
        "local s = string.rep('a', 1 << 20) for i = 1, 1e6 do pcall(utf8.codepoint, s, 1, -1) end",
        "local s = string.rep('1', 1 << 20) for i = 1, 1e6 do tonumber(s) end",
        "local t = {} for i = 1, 1e5 do t[i] = '' end for i = 1, 1e6 do table.concat(t) end",
        "table.unpack({}, 1, 1e8)",
        "local t = {} for i = 1, 1e5 do t[i] = (i * 7919) % 100003 end for i = 1, 1e6 do table.sort(t) end",
        "local s = string.rep('a', 65536) local p = string.rep('a', 500) .. 'b' "
        "for i = 1, 1e6 do string.find(s, p, 1, true) end",
        "local s = string.rep('a', 60000) local p = '[' .. string.rep('b', 500) .. ']' "
        "for i = 1, 1e6 do s:find(p) end",
        "local s = string.rep('ab', 30000) for i = 1, 1e6 do s:find('(a)%1') end",
        /* the rest of the audit: the Lua core */
        "local s = string.rep('a', 1 << 20) for i = 1, 1e6 do local x = s .. 'b' end",
        "local a = string.rep('a', 1 << 20) local b = a:upper():lower() for i = 1, 1e6 do local x = a == b end",
        "local a = string.rep('a', 1 << 20) local b = a:upper():lower() for i = 1, 1e6 do local x = a < b end",
        "local a = string.rep('a', 1 << 20) local b = a:upper():lower() local t = { [a] = 1 } "
        "for i = 1, 1e6 do local x = t[b] end",
        "local s = string.rep('1', 1 << 20) for i = 1, 1e6 do local x = s + 0 end",
        "local s = string.rep('1', 1 << 20) for i = 1, 1e6 do for j = 1, s do break end end",
        "local t = {} for i = 1, 20000 do t[i] = i end "
        "local function f(...) for i = 1, 1e6 do local n = select('#', ...) end end f(table.unpack(t))",
        "local t = {} for i = 1, 100000 do t[i] = i end "
        "local function f(...) return ... end for i = 1, 1e6 do f(table.unpack(t, 1, 1000)) end",
        "local t = {} for i = 1, 1900 do t = setmetatable({}, { __index = t }) end "
        "for i = 1, 1e6 do local x = t.missing end",
        "local t = {} for i = 1, 1 << 15 do t['k' .. i] = i end for i = 2, 1 << 15 do t['k' .. i] = nil end "
        "for i = 1, 1e6 do next(t, 'k1') end",
        "local t = {} for i = 1, (1 << 15) - 1 do t[-i] = i end for i = 1, 1e6 do t[i] = 1 t[i] = nil end",
    };
    int i = 0;
    for (const char* payload : kPayloads) expectBudgetStop(payload, i++);

    /* A long string constant compared in a loop (OP_EQK). */
    std::string eqk = "local s = string.rep('q', 30000) for i = 1, 1e6 do if s == '" + std::string(30000, 'q') +
                      "' then end end";
    expectBudgetStop(eqk.c_str(), i++);

    /* Hash-chain collisions (round 3): integer keys that are multiples of the
     * node count minus one share one chain, as do floats built to the same hash;
     * each lookup walks the chain in C. */
    expectBudgetStop("local M = (1 << 17) - 1 local t = {} for i = 1, 70000 do t[i * M] = true end "
                     "for j = 1, 1e6 do local _ = t[(j % 70000 + 1) * M] end", i++);
    expectBudgetStop("local M = (1 << 18) - 1 local t = {} for i = 1, 140000 do t[i * M] = true end "
                     "for j = 1, 1e6 do local _ = t[(j % 140000 + 1) * M] end",
                     i++, UiSandbox::kMaxInstructionBudget, UiSandbox::kMaxMemoryKiB);
    expectBudgetStop("local t = {} for j = 1, 6000 do t[(131100 + j) * 8191 / 1024] = true end "
                     "for i = 1, 1e6 do local _ = t[(131100 + i % 6000 + 1) * 8191 / 1024] end", i++);
    /* The lookup phase alone: a first module builds a table of 1000 colliding
     * keys (its build is charged too, and fits); a second module only reads it
     * and prints every 1000 lookups. Each lookup walks ~500 steps, so the
     * reader stops after a few thousand lookups (uncharged it would reach the
     * print limit of 32 lines). */
    {
        FakeHost h;
        auto sb = make(h);
        CHECK(sb->apply(module("keys", "local M = (1 << 10) - 1 local t = {} "
                                       "for i = 1, 1000 do t[i * M] = true end return { t = t, M = M }")));
        const auto t0 = std::chrono::steady_clock::now();
        CHECK(!sb->apply(module("reader", "local k = require('keys') local t, M = k.t, k.M "
                                          "for j = 1, 1e7 do local _ = t[(j % 1000 + 1) * M] "
                                          "if j % 1000 == 0 then print(j) end end return {}")));
        CHECK_EQ(h.logsContaining("module=reader reason=instruction_budget"), 1u);
        const size_t prints = h.logsContaining("module=reader print=");
        CHECK(prints <= 8);
        if (prints > 8) std::fprintf(stderr, "reader printed %zu lines\n", prints);
        CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(1000));
    }
    /* Ordinary tables never pay for their chains. */
    {
        FakeHost h;
        auto sb = make(h);
        CHECK(isTrue(eval(*sb, R"(
            local t, n = {}, 0
            for i = 1, 20000 do t['k' .. i] = i t[i * 3.5] = i end
            for i = 1, 20000 do if t['k' .. i] == i and t[i * 3.5] == i then n = n + 1 end end
            return { r = n == 20000 })")));
    }

    /* Empty copies cost nothing and answer at once, as any count. */
    FakeHost h;
    auto sb = make(h);
    const auto t0 = std::chrono::steady_clock::now();
    CHECK(isTrue(eval(*sb, R"(
        local a = string.rep('', 2^53)
        local b = string.rep('', '9007199254740992')
        local c = string.rep('', 2^53, '')
        local ok = pcall(string.rep, '', 1.5)
        return { r = a == '' and b == '' and c == '' and not ok and string.rep('ab', 2, '-') == 'ab-ab' })")));
    CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(1000));
}

/* Every C function a pushed module can reach is a charged wrapper, apart from
 * the read-only proxies' own O(1) metamethods. */
void test_charge_coverage_audit() {
    FakeHost h;
    auto sb = make(h);
    CHECK(sb->apply(module("handles", "return { h = ui.overlay('x'), m = math, s = string }")));
    const auto uncharged = sb->unchargedFunctions();
    for (const std::string& p : uncharged) std::fprintf(stderr, "uncharged: %s\n", p.c_str());
    CHECK(uncharged.empty());
    /* The audit does see the libraries (it is not vacuous). */
    CHECK(isTrue(eval(*sb, "return { r = type(string.find) == 'function' and type(utf8.len) == 'function' "
                           "and type(table.move) == 'function' and type(math.floor) == 'function' }")));
}

int main(int argc, char** argv) {
    static const Case cases[] = {
        {"dangerous_globals_absent", test_dangerous_globals_absent},
        {"bytecode_refused", test_bytecode_refused},
        {"protected_tables", test_protected_tables},
        {"load_and_require_paths", test_load_and_require_paths},
        {"instruction_budget", test_instruction_budget},
        {"memory_cap", test_memory_cap},
        {"limits_clamp", test_limits_clamp},
        {"pattern_bounds", test_pattern_bounds},
        {"constants_read_only", test_constants_read_only},
        {"bindings_read_and_draw", test_bindings_read_and_draw},
        {"lifetime", test_lifetime},
        {"syntax_error_logged_once", test_syntax_error_logged_once},
        {"c_string_work_is_budgeted", test_c_string_work_is_budgeted},
        {"c_library_and_core_work_is_budgeted", test_c_library_and_core_work_is_budgeted},
        {"charge_coverage_audit", test_charge_coverage_audit},
    };
    return runCases(cases, argc, argv);
}
