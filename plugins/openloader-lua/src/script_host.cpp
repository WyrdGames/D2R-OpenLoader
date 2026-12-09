/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "script_host.hpp"

#include "olw_crypto.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <sstream>

namespace openloader::lua {

namespace {

constexpr const char* kHostKey = "openloader.script_host";

ScriptHost* hostOf(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, kHostKey);
    ScriptHost* h = static_cast<ScriptHost*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return h;
}

void pushValue(lua_State* L, const SandboxValue& v) {
    switch (v.kind) {
    case SandboxValue::Bool: lua_pushboolean(L, v.boolean ? 1 : 0); break;
    case SandboxValue::Number: lua_pushnumber(L, v.number); break;
    case SandboxValue::String: lua_pushlstring(L, v.text.data(), v.text.size()); break;
    default: lua_pushnil(L); break;
    }
}

/* load(chunk [, chunkname [, mode [, env]]]) with the mode forced to text. */
int textLoad(lua_State* L) {
    size_t n = 0;
    const char* s = luaL_checklstring(L, 1, &n);
    const char* chunkname = luaL_optstring(L, 2, "=(load)");
    int env = !lua_isnone(L, 4) ? 4 : 0;
    int st = luaL_loadbufferx(L, s, n, chunkname, "t");
    if (st != LUA_OK) {
        luaL_pushfail(L);
        lua_insert(L, -2);
        return 2;
    }
    if (env != 0) {
        lua_pushvalue(L, env);
        if (lua_setupvalue(L, -2, 1) == nullptr) lua_pop(L, 1);
    }
    return 1;
}

/* ---- ol.core (openloader::Core) ------------------------------------------- */

int olLog(lua_State* L) {
    lua_Integer level = luaL_checkinteger(L, 1);
    size_t n = 0;
    const char* text = luaL_checklstring(L, 2, &n);
    ScriptHost* h = hostOf(L);
    if (h->core()) h->core()->log((int)level, std::string_view(text, n));
    return 0;
}

int olPhase(lua_State* L) {
    ScriptHost* h = hostOf(L);
    lua_pushinteger(L, h->core() ? (lua_Integer)h->core()->phase() : 0);
    return 1;
}

int olConfigGet(lua_State* L) {
    size_t n = 0;
    const char* key = luaL_checklstring(L, 1, &n);
    ScriptHost* h = hostOf(L);
    SandboxValue v;
    if (h->core() == nullptr || !h->core()->configGet(std::string_view(key, n), v)) {
        lua_pushnil(L);
        return 1;
    }
    pushValue(L, v);
    return 1;
}

int olConfigSet(lua_State* L) {
    size_t n = 0;
    const char* key = luaL_checklstring(L, 1, &n);
    SandboxValue v;
    switch (lua_type(L, 2)) {
    case LUA_TBOOLEAN: v = SandboxValue::ofBool(lua_toboolean(L, 2) != 0); break;
    case LUA_TNUMBER: v = SandboxValue::ofNumber(lua_tonumber(L, 2)); break;
    case LUA_TSTRING: {
        size_t m = 0;
        const char* s = lua_tolstring(L, 2, &m);
        v = SandboxValue::ofString(std::string(s, m));
        break;
    }
    default: return luaL_argerror(L, 2, "boolean, number or string expected");
    }
    ScriptHost* h = hostOf(L);
    lua_pushboolean(L, h->core() != nullptr && h->core()->configSet(std::string_view(key, n), v) ? 1 : 0);
    return 1;
}

/* ---- ol.net (openloader::Net, LuaPolicy) ---------------------------------- */

int olLuaPolicy(lua_State* L) {
    ScriptHost* h = hostOf(L);
    ol_lua_policy p {};
    if (h->core() == nullptr || !h->core()->luaPolicy(p)) {
        lua_pushnil(L);
        return 1;
    }
    lua_createtable(L, 0, 12);
    lua_pushinteger(L, p.state);
    lua_setfield(L, -2, "state");
    lua_pushinteger(L, p.flags);
    lua_setfield(L, -2, "flags");
    lua_pushboolean(L, p.state != OL_LUA_POLICY_NONE);
    lua_setfield(L, -2, "present");
    lua_pushboolean(L, p.state >= OL_LUA_POLICY_VERIFIED);
    lua_setfield(L, -2, "verified");
    lua_pushboolean(L, p.state == OL_LUA_POLICY_TRUSTED);
    lua_setfield(L, -2, "trusted");
    lua_pushinteger(L, p.unlockScope);
    lua_setfield(L, -2, "unlock_scope");
    lua_pushinteger(L, (lua_Integer)p.unlockNotAfter);
    lua_setfield(L, -2, "unlock_not_after");
    lua_pushinteger(L, p.maxModuleBytes);
    lua_setfield(L, -2, "max_module_bytes");
    lua_pushinteger(L, p.maxTotalBytes);
    lua_setfield(L, -2, "max_total_bytes");
    lua_pushinteger(L, p.instructionBudget);
    lua_setfield(L, -2, "instruction_budget");
    lua_pushinteger(L, p.memoryKiB);
    lua_setfield(L, -2, "memory_kib");
    char hex[65];
    olnet::toHex(p.signingKey, 32, hex);
    lua_pushstring(L, hex);
    lua_setfield(L, -2, "signing_key");
    return 1;
}

int olEndpoint(lua_State* L) {
    size_t n = 0;
    const char* name = luaL_checklstring(L, 1, &n);
    ScriptHost* h = hostOf(L);
    std::string url;
    if (h->core() == nullptr || !h->core()->endpoint(std::string_view(name, n), url)) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushlstring(L, url.data(), url.size());
    return 1;
}

int olEventsOn(lua_State* L) {
    size_t n = 0;
    const char* event = luaL_checklstring(L, 1, &n);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    ScriptHost* h = hostOf(L);
    if (h->current() == nullptr) return luaL_error(L, "ol.events.on outside a script");
    lua_pushvalue(L, 2);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    h->addListener(std::string_view(event, n), ref);
    return 0;
}

void setInt(lua_State* L, const char* k, lua_Integer v) {
    lua_pushinteger(L, v);
    lua_setfield(L, -2, k);
}

void setFn(lua_State* L, const char* k, lua_CFunction f) {
    lua_pushcfunction(L, f);
    lua_setfield(L, -2, k);
}

}

std::string sha256Hex(std::string_view text) {
    uint8_t d[32];
    olnet::sha256(text.data(), text.size(), d);
    return olnet::toHex(d, 32);
}

std::unique_ptr<ScriptHost> ScriptHost::create(PolicyGate& gate, CoreFacade* core, LogSink log) {
    std::unique_ptr<ScriptHost> h(new ScriptHost(gate, core, std::move(log)));
    VmLimits l;
    l.instructionBudget = kInstructionBudget;
    l.memoryBytes = kMemoryBytes;
    h->vm_ = LuaVm::create(l);
    if (!h->vm_ || !h->build()) return nullptr;
    return h;
}

ScriptHost::~ScriptHost() {
    for (auto& [name, s] : scripts_) {
        if (s.active) drop(*s.active, true);
    }
}

bool ScriptHost::build() {
    lua_State* L = vm_->state();
    lua_pushlightuserdata(L, this);
    lua_setfield(L, LUA_REGISTRYINDEX, kHostKey);
    luaL_requiref(L, "_G", luaopen_base, 1);
    lua_pop(L, 1);
    luaL_requiref(L, LUA_COLIBNAME, luaopen_coroutine, 1);
    lua_pop(L, 1);
    luaL_requiref(L, LUA_STRLIBNAME, luaopen_string, 1);
    lua_pop(L, 1);
    luaL_requiref(L, LUA_TABLIBNAME, luaopen_table, 1);
    lua_pop(L, 1);
    luaL_requiref(L, LUA_MATHLIBNAME, luaopen_math, 1);
    lua_pop(L, 1);
    luaL_requiref(L, LUA_UTF8LIBNAME, luaopen_utf8, 1);
    lua_pop(L, 1);

    lua_pushglobaltable(L);
    lua_pushnil(L);
    lua_setfield(L, -2, "dofile");
    lua_pushnil(L);
    lua_setfield(L, -2, "loadfile");
    lua_pushcfunction(L, textLoad);
    lua_setfield(L, -2, "load");
    lua_pushcfunction(L, LuaVm::protectedXpcall);
    lua_setfield(L, -2, "xpcall");
    lua_getfield(L, -1, "string");
    lua_pushnil(L);
    lua_setfield(L, -2, "dump");
    lua_pop(L, 1);
    /* Every C function a script can reach is charged to the instruction budget
     * (lua_vm.hpp); the Lua core charges its own operand-sized work. pcall and
     * the coroutine library stay unwrapped: a C wrapper would stop yields across
     * them, and their own work is O(1) (values they move are charged by the
     * core). Strings' metatable indexes the same string table. */
    LuaVm::chargeLibrary(L, -1, "base", {"pcall"});
    for (const char* lib : {"string", "table", "math", "utf8"}) {
        lua_getfield(L, -1, lib);
        LuaVm::chargeLibrary(L, -1, lib);
        lua_pop(L, 1);
    }
    lua_pushliteral(L, "");
    if (lua_getmetatable(L, -1)) {
        LuaVm::chargeLibrary(L, -1, "string"); /* __add and the other coercions */
        lua_pop(L, 1);
    }
    lua_pop(L, 1);

    /* ol: mirrors the OOP SDK. */
    lua_createtable(L, 0, 4);
    lua_createtable(L, 0, 8);
    setFn(L, "log", olLog);
    setFn(L, "phase", olPhase);
    setFn(L, "config_get", olConfigGet);
    setFn(L, "config_set", olConfigSet);
    setInt(L, "LOG_TRACE", 0);
    setInt(L, "LOG_DEBUG", 1);
    setInt(L, "LOG_INFO", 2);
    setInt(L, "LOG_WARN", 3);
    setInt(L, "LOG_ERROR", 4);
    LuaVm::chargeLibrary(L, -1, "host");
    lua_setfield(L, -2, "core");
    lua_createtable(L, 0, 8);
    setFn(L, "lua_policy", olLuaPolicy);
    setFn(L, "endpoint", olEndpoint);
    setInt(L, "LUA_POLICY_NONE", OL_LUA_POLICY_NONE);
    setInt(L, "LUA_POLICY_UNVERIFIED", OL_LUA_POLICY_UNVERIFIED);
    setInt(L, "LUA_POLICY_VERIFIED", OL_LUA_POLICY_VERIFIED);
    setInt(L, "LUA_POLICY_TRUSTED", OL_LUA_POLICY_TRUSTED);
    LuaVm::chargeLibrary(L, -1, "host");
    lua_setfield(L, -2, "net");
    lua_createtable(L, 0, 1);
    setFn(L, "on", olEventsOn);
    LuaVm::chargeLibrary(L, -1, "host");
    lua_setfield(L, -2, "events");
    lua_setfield(L, -2, "ol");
    lua_pop(L, 1);
    return true;
}

std::vector<std::string> ScriptHost::unchargedFunctions() const {
    lua_State* L = vm_->state();
    std::vector<std::string> out;
    lua_pushglobaltable(L);
    for (const auto& u : LuaVm::unchargedFrom(L, -1, "")) out.push_back(u.path);
    lua_pop(L, 1);
    lua_pushliteral(L, "");
    if (lua_getmetatable(L, -1)) {
        for (const auto& u : LuaVm::unchargedFrom(L, -1, "<string mt>")) out.push_back(u.path);
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return out;
}

void ScriptHost::line(const std::string& text) {
    if (!log_) return;
    std::string t = text;
    for (char& c : t) {
        if (c == '\n' || c == '\r') c = ' ';
    }
    log_(t);
}

void ScriptHost::addListener(std::string_view event, int fnRef) {
    listeners_.push_back({current_->id, std::string(event), fnRef});
}

void ScriptHost::drop(Instance& inst, bool callUnload) {
    lua_State* L = vm_->state();
    if (callUnload && inst.moduleRef != LUA_NOREF) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, inst.moduleRef);
        if (lua_type(L, -1) == LUA_TTABLE && lua_getfield(L, -1, "on_unload") == LUA_TFUNCTION) {
            lua_remove(L, -2);
            Instance* prev = current_;
            current_ = &inst;
            CallOutcome out = vm_->call(0, 0);
            current_ = prev;
            if (!out.ok) line("openloader-lua event=script_unload_error error=\"" + out.error + "\"");
        } else {
            lua_pop(L, lua_type(L, -1) == LUA_TTABLE ? 2 : 1);
        }
    }
    for (size_t i = 0; i < listeners_.size();) {
        if (listeners_[i].instance == inst.id) {
            luaL_unref(L, LUA_REGISTRYINDEX, listeners_[i].fnRef);
            listeners_.erase(listeners_.begin() + (ptrdiff_t)i);
        } else {
            ++i;
        }
    }
    luaL_unref(L, LUA_REGISTRYINDEX, inst.envRef);
    luaL_unref(L, LUA_REGISTRYINDEX, inst.moduleRef);
    inst.envRef = LUA_NOREF;
    inst.moduleRef = LUA_NOREF;
}

void ScriptHost::remember(const std::string& name, const Version& v) {
    auto& h = scripts_[name].history;
    h.erase(std::remove_if(h.begin(), h.end(), [&](const Version& x) { return x.sha == v.sha; }), h.end());
    h.push_back(v);
    if (h.size() > kHistory) h.erase(h.begin());
}

bool ScriptHost::activate(const std::string& name, const Version& v, std::string& stage, CallOutcome& out) {
    lua_State* L = vm_->state();
    Script& s = scripts_[name];

    Instance inst;
    inst.id = nextId_++;
    inst.version = v;

    /* A fresh environment: globals of the new version never touch the old one. */
    lua_newtable(L);
    lua_createtable(L, 0, 1);
    lua_pushglobaltable(L);
    lua_setfield(L, -2, "__index");
    lua_setmetatable(L, -2);
    out = vm_->loadText(v.text, "=" + name, -1);
    if (!out.ok) {
        lua_pop(L, 1);
        stage = "syntax";
        return false;
    }
    lua_insert(L, -2);
    inst.envRef = luaL_ref(L, LUA_REGISTRYINDEX);

    current_ = &inst;
    out = vm_->call(0, 1);
    if (out.ok) {
        if (lua_type(L, -1) != LUA_TTABLE) {
            lua_pop(L, 1);
            lua_newtable(L);
        }
        inst.moduleRef = luaL_ref(L, LUA_REGISTRYINDEX);
        /* on_load(previous module table or nil): the new version may take over
         * state; a failure here still rolls back. */
        lua_rawgeti(L, LUA_REGISTRYINDEX, inst.moduleRef);
        if (lua_getfield(L, -1, "on_load") == LUA_TFUNCTION) {
            lua_remove(L, -2);
            if (s.active) lua_rawgeti(L, LUA_REGISTRYINDEX, s.active->moduleRef);
            else lua_pushnil(L);
            out = vm_->call(1, 0);
        } else {
            lua_pop(L, 2);
        }
    }
    current_ = nullptr;
    if (!out.ok) {
        stage = out.budgetExceeded ? "instruction_budget" : out.memoryExceeded ? "memory" : "runtime";
        drop(inst, false);
        if (out.memoryExceeded) vm_->collect();
        return false;
    }
    if (s.active) drop(*s.active, true);
    s.active = std::move(inst);
    return true;
}

LoadResult ScriptHost::load(const ScriptSource& source) {
    Version v;
    v.text = source.text;
    v.sha = sha256Hex(source.text);
    v.signature = source.signature;

    auto it = scripts_.find(source.name);
    const bool runningNow = it != scripts_.end() && it->second.active.has_value();
    if (runningNow && it->second.active->version.sha == v.sha) return LoadResult::Unchanged;

    if (runningNow && gate_.joined() && !gate_.hotReloadAllowed(source.name)) {
        line("openloader-lua event=script_refused script=" + source.name + " sha256=" + v.sha +
             " rule=HOT_RELOAD detail=\"hot reload is not allowed while joined\"");
        return LoadResult::Refused;
    }
    std::string detail;
    ol_result r = gate_.check(source.name, v.sha, v.signature ? v.signature->data() : nullptr, detail);
    if (OL_FAILED(r)) {
        line("openloader-lua event=script_refused script=" + source.name + " sha256=" + v.sha + " result=" +
             std::to_string(r) + " detail=\"" + detail + "\"");
        return LoadResult::Refused;
    }

    std::string stage;
    CallOutcome out;
    if (!activate(source.name, v, stage, out)) {
        if (runningNow) {
            line("openloader-lua event=reload_rolled_back script=" + source.name + " sha256=" + v.sha +
                 " stage=" + stage + " error=\"" + out.error + "\"");
            return LoadResult::RolledBack;
        }
        line("openloader-lua event=script_failed script=" + source.name + " sha256=" + v.sha + " stage=" + stage +
             " error=\"" + out.error + "\"");
        return LoadResult::Failed;
    }
    remember(source.name, v);
    return runningNow ? LoadResult::Reloaded : LoadResult::Loaded;
}

bool ScriptHost::unload(const std::string& name) {
    auto it = scripts_.find(name);
    if (it == scripts_.end() || !it->second.active) return false;
    drop(*it->second.active, true);
    it->second.active.reset();
    return true;
}

void ScriptHost::reapplyPolicy() {
    std::vector<std::string> names;
    for (const auto& [n, s] : scripts_) {
        if (s.active) names.push_back(n);
    }
    for (const std::string& name : names) {
        Script& s = scripts_[name];
        const Version current = s.active->version;
        std::string detail;
        if (OL_SUCCEEDED(gate_.check(name, current.sha, current.signature ? current.signature->data() : nullptr, detail)))
            continue;
        line("openloader-lua event=script_refused script=" + name + " sha256=" + current.sha +
             " cause=new_policy detail=\"" + detail + "\"");
        bool restored = false;
        const std::vector<Version> history = s.history;
        for (auto v = history.rbegin(); v != history.rend() && !restored; ++v) {
            if (v->sha == current.sha) continue;
            std::string d2;
            if (OL_FAILED(gate_.check(name, v->sha, v->signature ? v->signature->data() : nullptr, d2))) continue;
            std::string stage;
            CallOutcome out;
            if (activate(name, *v, stage, out)) {
                restored = true;
                line("openloader-lua event=script_rolled_back script=" + name + " sha256=" + v->sha +
                     " cause=new_policy");
            }
        }
        if (!restored) {
            unload(name);
            line("openloader-lua event=script_unloaded script=" + name + " cause=new_policy");
        }
    }
}

void ScriptHost::dispatch(std::string_view event, const std::vector<SandboxValue>& args) {
    lua_State* L = vm_->state();
    std::vector<Listener> snapshot;
    for (const Listener& l : listeners_) {
        if (l.event == event) snapshot.push_back(l);
    }
    for (const Listener& l : snapshot) {
        Instance* owner = nullptr;
        for (auto& [n, s] : scripts_) {
            if (s.active && s.active->id == l.instance) owner = &*s.active;
        }
        const bool still = std::any_of(listeners_.begin(), listeners_.end(),
                                       [&](const Listener& x) { return x.fnRef == l.fnRef; });
        if (owner == nullptr || !still) continue;
        lua_rawgeti(L, LUA_REGISTRYINDEX, l.fnRef);
        for (const SandboxValue& a : args) pushValue(L, a);
        current_ = owner;
        CallOutcome out = vm_->call((int)args.size(), 0);
        current_ = nullptr;
        if (!out.ok) line("openloader-lua event=script_listener_error event_name=" + std::string(event) +
                          " error=\"" + out.error + "\"");
    }
}

void ScriptHost::watch(const std::string& name, const std::string& path) { scripts_[name].path = path; }

size_t ScriptHost::pollFiles() {
    size_t attempts = 0;
    std::vector<std::pair<std::string, std::string>> watched;
    for (const auto& [n, s] : scripts_) {
        if (!s.path.empty()) watched.emplace_back(n, s.path);
    }
    for (const auto& [name, path] : watched) {
        std::ifstream f(path, std::ios::binary);
        if (!f) continue;
        std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (running(name) && runningSha(name) == sha256Hex(text)) continue;
        ScriptSource src;
        src.name = name;
        src.text = std::move(text);
        std::ifstream sig(path + ".sig", std::ios::binary);
        if (sig) {
            std::array<uint8_t, 64> raw {};
            sig.read(reinterpret_cast<char*>(raw.data()), 64);
            if (sig.gcount() == 64 && sig.peek() == std::char_traits<char>::eof()) src.signature = raw;
        }
        ++attempts;
        load(src);
    }
    return attempts;
}

bool ScriptHost::running(const std::string& name) const {
    auto it = scripts_.find(name);
    return it != scripts_.end() && it->second.active.has_value();
}

std::string ScriptHost::runningSha(const std::string& name) const {
    auto it = scripts_.find(name);
    if (it == scripts_.end() || !it->second.active) return {};
    return it->second.active->version.sha;
}

bool ScriptHost::moduleField(const std::string& name, const std::string& key, SandboxValue& out) const {
    auto it = scripts_.find(name);
    if (it == scripts_.end() || !it->second.active) return false;
    lua_State* L = vm_->state();
    lua_rawgeti(L, LUA_REGISTRYINDEX, it->second.active->moduleRef);
    lua_pushlstring(L, key.data(), key.size());
    lua_rawget(L, -2);
    out = SandboxValue {};
    switch (lua_type(L, -1)) {
    case LUA_TBOOLEAN: out = SandboxValue::ofBool(lua_toboolean(L, -1) != 0); break;
    case LUA_TNUMBER: out = SandboxValue::ofNumber(lua_tonumber(L, -1)); break;
    case LUA_TSTRING: {
        size_t n = 0;
        const char* s = lua_tolstring(L, -1, &n);
        out = SandboxValue::ofString(std::string(s, n));
        break;
    }
    default: break;
    }
    lua_pop(L, 2);
    return true;
}

}
