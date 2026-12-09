/* SPDX-License-Identifier: MIT
 * Contract test (W2-L7): local scripts of openloader-lua. Hot reload with
 * atomic rollback on syntax, runtime and budget errors; one structured log line
 * per refused script; reload gating while joined; a new policy rolls a denied
 * script back to its last allowed version or unloads it; dev reload from disk
 * with a detached .sig; the `ol` bindings that mirror the OOP SDK. The policy
 * gate here is the real client core (JoinSession) behind the same checks. */
#include "lua_test_support.hpp"

#include "script_host.hpp"

#include <cstdlib>
#include <filesystem>
#include <random>

using namespace lua_test;
using namespace openloader::lua;

namespace {

/* The gate answers exactly as the core does (JoinSession::checkLuaScript). */
struct SessionGate final : PolicyGate {
    Join* join = nullptr;
    bool hot = true;
    bool joined() override {
        ol_join_status s {};
        join->session.getJoinStatus(&s);
        return s.state == OL_JOIN_ACCEPTED || s.state == OL_JOIN_IN_GAME;
    }
    ol_result check(const std::string& name, const std::string& sha, const uint8_t* sig, std::string& detail) override {
        return join->session.checkLuaScript(name.c_str(), sha.c_str(), sig, &detail);
    }
    bool hotReloadAllowed(const std::string&) override { return hot; }
};

struct FakeCore final : CoreFacade {
    std::vector<std::pair<int, std::string>> logs;
    std::map<std::string, SandboxValue> config;
    ol_lua_policy lua {};
    void log(int level, std::string_view text) override { logs.emplace_back(level, std::string(text)); }
    uint32_t phase() override { return OL_PHASE_RUNNING; }
    bool configGet(std::string_view key, SandboxValue& out) override {
        auto it = config.find(std::string(key));
        if (it == config.end()) return false;
        out = it->second;
        return true;
    }
    bool configSet(std::string_view key, const SandboxValue& v) override {
        config[std::string(key)] = v;
        return true;
    }
    bool luaPolicy(ol_lua_policy& out) override {
        out = lua;
        return true;
    }
    bool endpoint(std::string_view name, std::string& url) override {
        if (name != "chat") return false;
        url = "wss://chat.example.invalid/ws";
        return true;
    }
};

struct Rig {
    Join join;
    SessionGate gate;
    FakeCore core;
    std::vector<std::string> logs;
    std::unique_ptr<ScriptHost> host;
    Rig() {
        join.session.leave(); /* start offline: local rules only */
        gate.join = &join;
        host = ScriptHost::create(gate, &core, [this](const std::string& l) { logs.push_back(l); });
        CHECK(host != nullptr);
    }
    size_t logsContaining(const std::string& n) const {
        size_t c = 0;
        for (const auto& l : logs) c += l.find(n) != std::string::npos;
        return c;
    }
    double field(const std::string& script, const std::string& key) {
        SandboxValue v;
        if (!host->moduleField(script, key, v) || v.kind != SandboxValue::Number) return -1;
        return v.number;
    }
};

ScriptSource src(const std::string& name, const std::string& text) {
    ScriptSource s;
    s.name = name;
    s.text = text;
    return s;
}

const char* kV1 = "local M = { version = 1 } function M.on_load(prev) M.loaded = 1 end return M\n";
const char* kV2 = "local M = { version = 2 } function M.on_load(prev) M.carried = prev and prev.version or 0 end return M\n";

void test_load_and_reload() {
    Rig r;
    CHECK(r.host->load(src("hud", kV1)) == LoadResult::Loaded);
    CHECK_EQ(r.field("hud", "version"), 1.0);
    CHECK_EQ(r.field("hud", "loaded"), 1.0);
    CHECK(r.host->load(src("hud", kV1)) == LoadResult::Unchanged);
    CHECK(r.host->load(src("hud", kV2)) == LoadResult::Reloaded);
    CHECK_EQ(r.field("hud", "version"), 2.0);
    CHECK_EQ(r.field("hud", "carried"), 1.0); /* on_load(previous) */
    CHECK(r.host->runningSha("hud") == sha256Hex(bytesOf(kV2)));
}

void test_rollback_on_syntax_error() {
    Rig r;
    CHECK(r.host->load(src("hud", kV1)) == LoadResult::Loaded);
    CHECK(r.host->load(src("hud", "return {")) == LoadResult::RolledBack);
    CHECK_EQ(r.field("hud", "version"), 1.0);
    CHECK(r.host->runningSha("hud") == sha256Hex(bytesOf(kV1)));
    CHECK_EQ(r.logsContaining("event=reload_rolled_back script=hud"), 1u);
    CHECK_EQ(r.logsContaining("stage=syntax"), 1u);
    CHECK_EQ(r.logs.size(), 1u); /* exactly one line */
}

void test_rollback_on_runtime_error() {
    Rig r;
    CHECK(r.host->load(src("hud", "local M = { version = 1, ticks = 0 } "
                                  "ol.events.on('frame', function() M.ticks = M.ticks + 1 end) "
                                  "function M.on_unload() M.unloaded = 1 end return M")) == LoadResult::Loaded);
    r.host->dispatch("frame", {});
    /* The new version fails in its chunk, and another in on_load: both roll back,
     * the old listener and globals stay, and its on_unload never ran. */
    CHECK(r.host->load(src("hud", "ol.events.on('frame', function() end) error('nope')")) == LoadResult::RolledBack);
    CHECK(r.host->load(src("hud", "local M = {} function M.on_load() error('late') end return M")) ==
          LoadResult::RolledBack);
    CHECK_EQ(r.logsContaining("stage=runtime"), 2u);
    r.host->dispatch("frame", {});
    CHECK_EQ(r.field("hud", "ticks"), 2.0);
    CHECK_EQ(r.field("hud", "unloaded"), -1.0); /* on_unload of the kept version never ran */
    CHECK_EQ(r.field("hud", "version"), 1.0);
    /* A budget overrun rolls back too. */
    CHECK(r.host->load(src("hud", "while true do end")) == LoadResult::RolledBack);
    CHECK_EQ(r.logsContaining("stage=instruction_budget"), 1u);
    CHECK_EQ(r.field("hud", "version"), 1.0);
    /* Coroutines spend the same budget: many busy coroutines do not multiply it. */
    CHECK(r.host->load(src("hud", "for i = 1, 1e9 do coroutine.wrap(function() for j = 1, 1e6 do end end)() end")) ==
          LoadResult::RolledBack);
    CHECK(r.host->load(src("hud", "while true do pcall(coroutine.wrap(function() while true do end end)) end")) ==
          LoadResult::RolledBack);
    CHECK_EQ(r.logsContaining("stage=instruction_budget"), 3u);
    CHECK_EQ(r.field("hud", "version"), 1.0);
}

void test_first_load_failure() {
    Rig r;
    CHECK(r.host->load(src("bad", "return {")) == LoadResult::Failed);
    CHECK(!r.host->running("bad"));
    CHECK_EQ(r.logsContaining("event=script_failed script=bad"), 1u);
}

void test_refused_by_policy_logs_one_line() {
    Rig r;
    r.join.accept();
    r.join.policy(docHexBlocks().at(0)); /* WHITELIST: only hud_main */
    CHECK(r.host->load(src("other", kV1)) == LoadResult::Refused);
    CHECK(!r.host->running("other"));
    CHECK_EQ(r.logs.size(), 1u);
    CHECK_EQ(r.logsContaining("event=script_refused script=other"), 1u);
    CHECK_EQ(r.logsContaining("rule=WHITELIST"), 1u);
    /* The listed script with the listed hash runs. */
    CHECK(r.host->load(src("hud_main", kHudSource)) == LoadResult::Loaded);
}

void test_reload_gated_while_joined() {
    Rig r;
    CHECK(r.host->load(src("hud", kV1)) == LoadResult::Loaded);
    r.join.accept();
    r.gate.hot = false; /* no OL_LUA_POLICY_HOT_RELOAD / OL_SCRIPT_HOT_RELOAD */
    CHECK(r.host->load(src("hud", kV2)) == LoadResult::Refused);
    CHECK_EQ(r.logsContaining("rule=HOT_RELOAD"), 1u);
    CHECK_EQ(r.field("hud", "version"), 1.0);
    r.gate.hot = true;
    CHECK(r.host->load(src("hud", kV2)) == LoadResult::Reloaded);
}

void test_new_policy_rolls_back_to_allowed() {
    Rig r;
    std::string v1 = kV1, v2 = kV2;
    CHECK(r.host->load(src("hud", v1)) == LoadResult::Loaded);
    CHECK(r.host->load(src("hud", v2)) == LoadResult::Reloaded);
    r.join.accept();
    /* The server lists v1 only: v2 is now denied, v1 comes back. */
    PolicySpec s = section61();
    s.scripts = {{0, "hud", sha256Hex(bytesOf(v1))}};
    r.join.policy(buildPolicy(s, Signer()));
    r.host->reapplyPolicy();
    CHECK_EQ(r.field("hud", "version"), 1.0);
    CHECK_EQ(r.logsContaining("event=script_rolled_back script=hud"), 1u);
    /* A policy that disables local scripts: nothing allowed is left -> unloaded. */
    s.luaFlags = OL_LUA_POLICY_DISABLE;
    r.join.policy(buildPolicy(s, Signer()));
    r.host->reapplyPolicy();
    CHECK(!r.host->running("hud"));
    CHECK_EQ(r.logsContaining("event=script_unloaded script=hud"), 1u);
}

void test_files_and_detached_signature() {
    namespace fs = std::filesystem;
    fs::path dir = fs::temp_directory_path() / ("ol-lua-test-" + std::to_string(std::random_device{}()));
    fs::create_directories(dir);
    auto write = [](const fs::path& p, const std::string& t) {
        std::ofstream f(p, std::ios::binary | std::ios::trunc);
        f << t;
    };
    {
        Rig r;
        fs::path script = dir / "hud_main.lua";
        write(script, kHudSource);
        r.host->watch("hud_main", script.string());
        /* SIGNATURE_REQUIRED: the .sig next to the file decides. */
        r.join.accept();
        PolicySpec s = section61();
        s.luaFlags = OL_LUA_POLICY_SIGNATURE_REQUIRED;
        r.join.policy(buildPolicy(s, Signer()));
        CHECK_EQ(r.host->pollFiles(), 1u);
        CHECK(!r.host->running("hud_main"));
        CHECK_EQ(r.logsContaining("rule=SIGNATURE_REQUIRED"), 1u);
        Bytes sig = hex("dcd6a60d32e6fa9b9a3fb5eb5a58952dc5ba07644ee6f0da6b21bd0b9d28b4f760bf3df760066f7271db88ece93b41da86c71c9c58d7aa90ece1a50a8455f709");
        write(dir / "hud_main.lua.sig", std::string(sig.begin(), sig.end()));
        CHECK_EQ(r.host->pollFiles(), 1u);
        CHECK(r.host->running("hud_main"));
        CHECK_EQ(r.host->pollFiles(), 0u); /* unchanged */
        /* Offline dev reload: edit, poll, reloaded; a broken edit rolls back. */
        r.join.session.leave();
        write(script, "return { v = 2 }");
        CHECK_EQ(r.host->pollFiles(), 1u);
        CHECK_EQ(r.field("hud_main", "v"), 2.0);
        write(script, "return { v = ");
        r.host->pollFiles();
        CHECK_EQ(r.field("hud_main", "v"), 2.0);
        CHECK_EQ(r.logsContaining("event=reload_rolled_back script=hud_main"), 1u);
    }
    fs::remove_all(dir);
}

void test_ol_bindings_mirror_oop() {
    Rig r;
    r.core.lua.state = OL_LUA_POLICY_TRUSTED;
    r.core.lua.flags = OL_LUA_POLICY_UI_PUSH;
    r.core.lua.maxModuleBytes = 65536;
    r.core.config["greeting"] = SandboxValue::ofString("hi");
    CHECK(r.host->load(src("b", R"(
        ol.core.log(ol.core.LOG_INFO, 'hello')
        local p = ol.net.lua_policy()
        local ok = ol.core.config_set('count', 3)
        return {
            phase = ol.core.phase(),
            trusted = p.trusted and 1 or 0,
            state = p.state,
            max = p.max_module_bytes,
            greet = ol.core.config_get('greeting') == 'hi' and 1 or 0,
            missing = ol.core.config_get('nope') == nil and 1 or 0,
            set = ok and 1 or 0,
            url = ol.net.endpoint('chat') == 'wss://chat.example.invalid/ws' and 1 or 0,
            no_url = ol.net.endpoint('x') == nil and 1 or 0,
            safe = (io == nil and os == nil and debug == nil and package == nil and dofile == nil
                    and loadfile == nil and string.dump == nil) and 1 or 0,
            text_only = (load('\27Lua') == nil and load('return 5')() == 5) and 1 or 0,
        }
    )")) == LoadResult::Loaded);
    CHECK_EQ(r.field("b", "phase"), (double)OL_PHASE_RUNNING);
    CHECK_EQ(r.field("b", "trusted"), 1.0);
    CHECK_EQ(r.field("b", "state"), (double)OL_LUA_POLICY_TRUSTED);
    CHECK_EQ(r.field("b", "max"), 65536.0);
    CHECK_EQ(r.field("b", "greet"), 1.0);
    CHECK_EQ(r.field("b", "missing"), 1.0);
    CHECK_EQ(r.field("b", "set"), 1.0);
    CHECK_EQ(r.field("b", "url"), 1.0);
    CHECK_EQ(r.field("b", "no_url"), 1.0);
    CHECK_EQ(r.field("b", "safe"), 1.0);
    CHECK_EQ(r.field("b", "text_only"), 1.0);
    CHECK_EQ(r.core.logs.size(), 1u);
    CHECK(r.core.config["count"].kind == SandboxValue::Number && r.core.config["count"].number == 3);
}


/* Local scripts charge C string work to their budget too (method calls go
 * through the same wrapped string table). */
void test_c_string_work_is_budgeted() {
    Rig r;
    r.host->vm().setInstructionBudget(5000000);
    CHECK(r.host->load(src("hud", kV1)) == LoadResult::Loaded);
    static const char* const kPayloads[] = {
        "string.find(string.rep('a', 60000), '.-b')",
        "local s = string.rep('a', 60000) string.find(s, 'a*a*a*b')",
        "local s = string.rep('a', 65536) for i = 1, 1e6 do s:upper() end",
        "string.rep('x', 1 << 53)",
        "table.move({}, 1, 1 << 40, 1)",
        "local t = {} for i = 1, 1e5 do t[i] = i end "
        "for i = 1, 1e6 do table.insert(t, 1, 0) table.remove(t, 1) end",
        "local s = string.rep('a', 1 << 20) for i = 1, 1e6 do utf8.len(s) end",
        "local s = string.rep('(', 65536) for i = 1, 1e6 do string.find(s, '%b()') end",
        "local s = string.rep('a', 1 << 20) for i = 1, 1e6 do local x = s .. 'b' end",
        "local t = {} for i = 1, 1900 do t = setmetatable({}, { __index = t }) end "
        "for i = 1, 1e6 do local x = t.missing end",
        "local s = string.rep('a', 1 << 20) for i = 1, 1e6 do load(s) end",
        "for i = 1, 1e6 do collectgarbage() end",
        "local co = coroutine.wrap(function(...) while true do coroutine.yield(...) end end) "
        "local t = {} for i = 1, 1000 do t[i] = i end for i = 1, 1e6 do co(table.unpack(t)) end",
    };
    size_t n = 0;
    for (const char* payload : kPayloads) {
        CHECK(r.host->load(src("hud", payload)) == LoadResult::RolledBack);
        CHECK_EQ(r.logsContaining("stage=instruction_budget"), ++n);
        CHECK_EQ(r.field("hud", "version"), 1.0);
    }
}

/* Every C function a local script can reach is charged, except pcall and the
 * coroutine library (a C wrapper would stop yields across them). Empty copies
 * of string.rep answer at once. */
void test_charge_coverage_audit() {
    Rig r;
    size_t wrappedOut = 0;
    for (const std::string& p : r.host->unchargedFunctions()) {
        const bool allowed = p == "pcall" || p.rfind("coroutine.", 0) == 0;
        if (!allowed) std::fprintf(stderr, "uncharged: %s\n", p.c_str());
        CHECK(allowed);
        ++wrappedOut;
    }
    CHECK(wrappedOut >= 2); /* pcall and the coroutine functions are seen */
    CHECK(r.host->load(src("probe", R"(
        local co = coroutine.wrap(function(a) local b = coroutine.yield(a + 1) return b * 2 end)
        local ok, y = pcall(function() return co(1) end)
        return { r = (ok and y == 2 and co(5) == 10 and string.rep('', 2^53) == ''
                      and string.rep('', '9007199254740992') == '') and 1 or 0 }
    )")) == LoadResult::Loaded);
    CHECK_EQ(r.field("probe", "r"), 1.0);
}
}

int main(int argc, char** argv) {
    static const Case cases[] = {
        {"load_and_reload", test_load_and_reload},
        {"rollback_on_syntax_error", test_rollback_on_syntax_error},
        {"rollback_on_runtime_error", test_rollback_on_runtime_error},
        {"first_load_failure", test_first_load_failure},
        {"refused_by_policy_logs_one_line", test_refused_by_policy_logs_one_line},
        {"reload_gated_while_joined", test_reload_gated_while_joined},
        {"new_policy_rolls_back_to_allowed", test_new_policy_rolls_back_to_allowed},
        {"files_and_detached_signature", test_files_and_detached_signature},
        {"ol_bindings_mirror_oop", test_ol_bindings_mirror_oop},
        {"c_string_work_is_budgeted", test_c_string_work_is_budgeted},
        {"charge_coverage_audit", test_charge_coverage_audit},
    };
    return runCases(cases, argc, argv);
}
