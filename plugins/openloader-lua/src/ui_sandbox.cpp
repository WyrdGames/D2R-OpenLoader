/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ui_sandbox.hpp"

#include "olw_ui_push.h"

#include <algorithm>
#include <cstring>

namespace openloader::lua {

namespace {

constexpr const char* kSandboxKey = "openloader.ui_sandbox";

UiSandbox* sandboxOf(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, kSandboxKey);
    UiSandbox* sb = static_cast<UiSandbox*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return sb;
}

/* ---- Read-only proxies ---------------------------------------------------- */

int roNewIndex(lua_State* L) { return luaL_error(L, "attempt to modify a read-only table"); }

int roLen(lua_State* L) {
    lua_pushinteger(L, (lua_Integer)lua_rawlen(L, lua_upvalueindex(1)));
    return 1;
}

int roNext(lua_State* L) {
    lua_settop(L, 2);
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_pushvalue(L, 2);
    if (lua_next(L, -2) == 0) {
        lua_pushnil(L);
        return 1;
    }
    return 2;
}

/* __pairs: the iterator closes over the hidden table, and the proxy (not the
 * table) is the state value, so iteration never hands out the table itself. */
int roPairs(lua_State* L) {
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_pushcclosure(L, roNext, 1);
    lua_pushvalue(L, 1);
    lua_pushnil(L);
    return 3;
}

/* Replaces the table at idx by a read-only proxy of it. */
void pushProxy(lua_State* L, int idx) {
    idx = lua_absindex(L, idx);
    lua_newtable(L);                 /* proxy */
    lua_createtable(L, 0, 6);        /* metatable */
    lua_pushvalue(L, idx);
    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, roNewIndex);
    lua_setfield(L, -2, "__newindex");
    lua_pushvalue(L, idx);
    lua_pushcclosure(L, roLen, 1);
    lua_setfield(L, -2, "__len");
    lua_pushvalue(L, idx);
    lua_pushcclosure(L, roPairs, 1);
    lua_setfield(L, -2, "__pairs");
    lua_pushboolean(L, 0);
    lua_setfield(L, -2, "__metatable"); /* locked: getmetatable answers false */
    lua_setmetatable(L, -2);
}

/* ---- Base replacements ---------------------------------------------------- */

bool isProtected(lua_State* L, int idx) {
    if (luaL_getmetafield(L, idx, "__metatable") == LUA_TNIL) return false;
    lua_pop(L, 1);
    return true;
}

int sbRawset(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    luaL_checkany(L, 2);
    luaL_checkany(L, 3);
    if (isProtected(L, 1)) return luaL_error(L, "rawset on a protected table");
    lua_settop(L, 3);
    lua_rawset(L, 1);
    return 1;
}

int sbSetmetatable(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    int t = lua_type(L, 2);
    luaL_argexpected(L, t == LUA_TNIL || t == LUA_TTABLE, 2, "nil or table");
    if (t == LUA_TTABLE) {
        lua_pushstring(L, "__gc");
        if (lua_rawget(L, 2) != LUA_TNIL) return luaL_error(L, "__gc metamethods are not allowed in the sandbox");
        lua_pop(L, 1);
    }
    if (isProtected(L, 1)) return luaL_error(L, "cannot change a protected metatable");
    lua_settop(L, 2);
    lua_setmetatable(L, 1);
    return 1;
}

int sbCollectgarbage(lua_State* L) {
    const char* opt = luaL_optstring(L, 1, "collect");
    if (std::strcmp(opt, "count") != 0) return luaL_error(L, "collectgarbage: only \"count\" is allowed");
    int kb = lua_gc(L, LUA_GCCOUNT);
    int b = lua_gc(L, LUA_GCCOUNTB);
    lua_pushnumber(L, (lua_Number)kb + ((lua_Number)b / 1024));
    return 1;
}

int sbPrint(lua_State* L) {
    UiSandbox* sb = sandboxOf(L);
    if (sb == nullptr || !sb->takePrintSlot()) return 0;
    int n = lua_gettop(L);
    luaL_Buffer b;
    luaL_buffinit(L, &b);
    for (int i = 1; i <= n; ++i) {
        if (i > 1) luaL_addchar(&b, '\t');
        luaL_tolstring(L, i, nullptr);
        luaL_addvalue(&b);
    }
    luaL_pushresult(&b);
    size_t len = 0;
    const char* s = lua_tolstring(L, -1, &len);
    std::string line = "openloader-lua ui module=";
    line += sb->current() ? sb->current()->name : std::string("?");
    line += " print=";
    line.append(s, len > 200 ? 200 : len);
    for (char& c : line) {
        if (c == '\n' || c == '\r') c = ' ';
    }
    sb->host().log(line);
    return 0;
}

int sbRequire(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    UiSandbox* sb = sandboxOf(L);
    return sb->pushRequire(L, name);
}

/* Pattern functions with bounded inputs. The matcher's steps are charged to
 * the instruction budget (third_party/lua local patch); these limits keep each
 * call small as well. Upvalue 1 is the original function. */
int boundedPattern(lua_State* L) {
    size_t subject = 0, pattern = 0;
    if (lua_type(L, 1) == LUA_TSTRING) lua_tolstring(L, 1, &subject);
    if (lua_type(L, 2) == LUA_TSTRING) lua_tolstring(L, 2, &pattern);
    if (subject > UiSandbox::kPatternSubjectMax) return luaL_error(L, "pattern subject too long");
    if (pattern > UiSandbox::kPatternMax) return luaL_error(L, "pattern too long");
    int n = lua_gettop(L);
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_insert(L, 1);
    lua_call(L, n, LUA_MULTRET);
    return lua_gettop(L);
}

/* ---- Bindings: read and draw only ----------------------------------------- */

int sbWorldGet(lua_State* L) {
    size_t n = 0;
    const char* key = luaL_checklstring(L, 1, &n);
    UiSandbox* sb = sandboxOf(L);
    SandboxValue v;
    if (!sb->host().query(std::string_view(key, n), v)) {
        lua_pushnil(L);
        return 1;
    }
    switch (v.kind) {
    case SandboxValue::Bool: lua_pushboolean(L, v.boolean ? 1 : 0); break;
    case SandboxValue::Number: lua_pushnumber(L, v.number); break;
    case SandboxValue::String: lua_pushlstring(L, v.text.data(), v.text.size()); break;
    default: lua_pushnil(L); break;
    }
    return 1;
}

uint32_t overlayIdOf(lua_State* L) { return (uint32_t)lua_tointeger(L, lua_upvalueindex(1)); }

int ovText(lua_State* L) {
    /* h:text(x, y, text [, color]) */
    double x = luaL_checknumber(L, 2);
    double y = luaL_checknumber(L, 3);
    size_t n = 0;
    const char* text = luaL_checklstring(L, 4, &n);
    lua_Integer color = luaL_optinteger(L, 5, (lua_Integer)0xFFFFFFFF);
    UiSandbox* sb = sandboxOf(L);
    uint32_t id = overlayIdOf(L);
    if (!sb->ownsOverlay(id)) return luaL_error(L, "overlay is gone");
    sb->host().drawText(id, x, y, std::string_view(text, n > 1024 ? 1024 : n), (uint32_t)color);
    return 0;
}

int ovClear(lua_State* L) {
    UiSandbox* sb = sandboxOf(L);
    uint32_t id = overlayIdOf(L);
    if (!sb->ownsOverlay(id)) return luaL_error(L, "overlay is gone");
    sb->host().clearOverlay(id);
    return 0;
}

int sbUiOverlay(lua_State* L) {
    size_t n = 0;
    const char* name = luaL_checklstring(L, 1, &n);
    if (n == 0 || n > 63) return luaL_error(L, "overlay name must be 1..63 bytes");
    UiSandbox* sb = sandboxOf(L);
    uint32_t id = sb->newOverlay(std::string_view(name, n));
    if (id == 0) {
        lua_pushnil(L);
        return 1;
    }
    lua_createtable(L, 0, 3);
    lua_pushinteger(L, (lua_Integer)id);
    lua_setfield(L, -2, "id");
    lua_pushinteger(L, (lua_Integer)id);
    lua_pushcclosure(L, ovText, 1);
    LuaVm::wrapTop(L, LuaVm::Charge::Bytes);
    lua_setfield(L, -2, "text");
    lua_pushinteger(L, (lua_Integer)id);
    lua_pushcclosure(L, ovClear, 1);
    LuaVm::wrapTop(L, LuaVm::Charge::Flat);
    lua_setfield(L, -2, "clear");
    pushProxy(L, -1);
    lua_remove(L, -2);
    return 1;
}

int sbMarker(lua_State* L) {
    double x = luaL_checknumber(L, 1);
    double y = luaL_checknumber(L, 2);
    size_t n = 0;
    const char* label = luaL_optlstring(L, 3, "", &n);
    UiSandbox* sb = sandboxOf(L);
    uint32_t id = sb->newMarker(x, y, std::string_view(label, n > 63 ? 63 : n));
    if (id == 0) lua_pushnil(L);
    else lua_pushinteger(L, (lua_Integer)id);
    return 1;
}

int sbMarkerRemove(lua_State* L) {
    lua_Integer id = luaL_checkinteger(L, 1);
    UiSandbox* sb = sandboxOf(L);
    lua_pushboolean(L, sb->removeOwnMarker((uint32_t)id) ? 1 : 0);
    return 1;
}

int sbEventsOn(lua_State* L) {
    size_t n = 0;
    const char* event = luaL_checklstring(L, 1, &n);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    if (n == 0 || n > 63) return luaL_error(L, "event name must be 1..63 bytes");
    UiSandbox* sb = sandboxOf(L);
    if (sb->current() == nullptr) return luaL_error(L, "events.on outside a module");
    lua_pushvalue(L, 2);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    sb->addListener(std::string_view(event, n), ref);
    return 0;
}

void setFn(lua_State* L, const char* name, lua_CFunction fn) {
    lua_pushcfunction(L, fn);
    lua_setfield(L, -2, name);
}

/* Builds {name = fn, ...} and leaves its proxy on the stack. */
void pushBindingTable(lua_State* L, std::initializer_list<std::pair<const char*, lua_CFunction>> fns) {
    lua_createtable(L, 0, (int)fns.size());
    for (const auto& [n, f] : fns) setFn(L, n, f);
    LuaVm::chargeLibrary(L, -1, "host");
    pushProxy(L, -1);
    lua_remove(L, -2);
}

}

/* ---- UiSandbox ------------------------------------------------------------ */

SandboxLimits UiSandbox::limitsFor(uint32_t policyBudget, uint32_t policyMemoryKiB) noexcept {
    SandboxLimits l;
    uint32_t budget = policyBudget == 0 ? kDefaultInstructionBudget : policyBudget;
    if (budget > kMaxInstructionBudget) budget = kMaxInstructionBudget;
    uint32_t kib = policyMemoryKiB == 0 ? kDefaultMemoryKiB : policyMemoryKiB;
    if (kib > kMaxMemoryKiB) kib = kMaxMemoryKiB;
    l.instructionBudget = budget;
    l.memoryBytes = (size_t)kib * 1024u;
    return l;
}

std::unique_ptr<UiSandbox> UiSandbox::create(SandboxHost& host, const SandboxLimits& limits) {
    std::unique_ptr<UiSandbox> sb(new UiSandbox(host));
    VmLimits vl;
    vl.instructionBudget = limits.instructionBudget == 0 ? kDefaultInstructionBudget : limits.instructionBudget;
    vl.memoryBytes = limits.memoryBytes == 0 ? (size_t)kDefaultMemoryKiB * 1024u : limits.memoryBytes;
    sb->vm_ = LuaVm::create(vl);
    if (!sb->vm_ || !sb->build()) return nullptr;
    return sb;
}

bool UiSandbox::build() {
    lua_State* L = vm_->state();
    lua_pushlightuserdata(L, this);
    lua_setfield(L, LUA_REGISTRYINDEX, kSandboxKey);

    luaL_requiref(L, "_G", luaopen_base, 1);
    const int G = lua_gettop(L);
    luaL_requiref(L, LUA_STRLIBNAME, luaopen_string, 0);
    const int S = lua_gettop(L);
    luaL_requiref(L, LUA_TABLIBNAME, luaopen_table, 0);
    const int T = lua_gettop(L);
    luaL_requiref(L, LUA_MATHLIBNAME, luaopen_math, 0);
    const int M = lua_gettop(L);
    luaL_requiref(L, LUA_UTF8LIBNAME, luaopen_utf8, 0);
    const int U = lua_gettop(L);

    lua_newtable(L); /* B: the base every module reads */
    const int B = lua_gettop(L);
    static const char* const kKeep[] = {"assert", "error", "ipairs", "next", "pairs", "pcall", "xpcall", "select",
                                        "tonumber", "tostring", "type", "rawequal", "rawlen", "rawget",
                                        "getmetatable", "_VERSION"};
    for (const char* k : kKeep) {
        lua_getfield(L, G, k);
        lua_setfield(L, B, k);
    }
    setFn(L, "xpcall", LuaVm::protectedXpcall);
    setFn(L, "rawset", sbRawset);
    setFn(L, "setmetatable", sbSetmetatable);
    setFn(L, "collectgarbage", sbCollectgarbage);
    setFn(L, "print", sbPrint);
    setFn(L, "require", sbRequire);

    /* string: a copy without dump, pattern functions bounded. */
    lua_newtable(L);
    const int S2 = lua_gettop(L);
    lua_pushnil(L);
    while (lua_next(L, S) != 0) {
        const char* k = lua_tostring(L, -2);
        if (k != nullptr && std::strcmp(k, "dump") == 0) {
            lua_pop(L, 1);
            continue;
        }
        if (k != nullptr && (std::strcmp(k, "find") == 0 || std::strcmp(k, "match") == 0 ||
                             std::strcmp(k, "gmatch") == 0 || std::strcmp(k, "gsub") == 0)) {
            lua_pushcclosure(L, boundedPattern, 1);
        }
        lua_pushvalue(L, -2);
        lua_insert(L, -2);
        lua_rawset(L, S2);
    }
    /* Every C function a module can reach is charged to the instruction budget
     * (lua_vm.hpp); the Lua core charges its own operand-sized work. */
    LuaVm::chargeLibrary(L, B, "base");
    LuaVm::chargeLibrary(L, S2, "string");
    pushProxy(L, S2);
    const int SP = lua_gettop(L);
    lua_pushvalue(L, SP);
    lua_setfield(L, B, "string");
    /* Strings index the proxy, and their metatable is locked. */
    lua_pushliteral(L, "");
    if (lua_getmetatable(L, -1)) {
        lua_pushvalue(L, SP);
        lua_setfield(L, -2, "__index");
        lua_pushboolean(L, 0);
        lua_setfield(L, -2, "__metatable");
        LuaVm::chargeLibrary(L, -1, "string"); /* __add and the other coercions */
        lua_pop(L, 1);
    }
    lua_pop(L, 1);

    LuaVm::chargeLibrary(L, T, "table");
    pushProxy(L, T);
    lua_setfield(L, B, "table");
    LuaVm::chargeLibrary(L, M, "math");
    pushProxy(L, M);
    lua_setfield(L, B, "math");
    LuaVm::chargeLibrary(L, U, "utf8");
    pushProxy(L, U);
    lua_setfield(L, B, "utf8");

    pushBindingTable(L, {{"get", sbWorldGet}});
    lua_setfield(L, B, "world");
    pushBindingTable(L, {{"overlay", sbUiOverlay}});
    lua_setfield(L, B, "ui");
    pushBindingTable(L, {{"marker", sbMarker}, {"remove", sbMarkerRemove}});
    lua_setfield(L, B, "automap");
    pushBindingTable(L, {{"on", sbEventsOn}});
    lua_setfield(L, B, "events");

    /* server.constants[group][key], read-only at both levels. */
    lua_newtable(L);
    lua_pushvalue(L, -1);
    constantsRef_ = luaL_ref(L, LUA_REGISTRYINDEX);
    lua_createtable(L, 0, 1);
    pushProxy(L, -2);
    lua_setfield(L, -2, "constants");
    pushProxy(L, -1);
    lua_setfield(L, B, "server");
    lua_pop(L, 2);

    pushProxy(L, B);
    baseRef_ = luaL_ref(L, LUA_REGISTRYINDEX);
    lua_settop(L, 0);
    vm_->collect();
    return true;
}

std::vector<std::string> UiSandbox::unchargedFunctions() const {
    lua_State* L = vm_->state();
    std::vector<LuaVm::Uncharged> found;
    auto add = [&](const std::string& root) {
        auto f = LuaVm::unchargedFrom(L, -1, root);
        found.insert(found.end(), f.begin(), f.end());
        lua_pop(L, 1);
    };
    lua_rawgeti(L, LUA_REGISTRYINDEX, baseRef_);
    add("");
    lua_pushliteral(L, "");
    if (lua_getmetatable(L, -1)) add("<string mt>");
    lua_pop(L, 1);
    for (const auto& [name, m] : modules_) {
        if (m.resultRef == LUA_NOREF || m.resultRef == LUA_REFNIL) continue;
        lua_rawgeti(L, LUA_REGISTRYINDEX, m.resultRef);
        add("require('" + name + "')");
    }
    std::vector<std::string> out;
    for (const auto& u : found) {
        if (u.fn == roNewIndex || u.fn == roLen || u.fn == roPairs) continue;
        out.push_back(u.path);
    }
    return out;
}

UiSandbox::~UiSandbox() {
    for (const Owned& o : overlays_) host_.destroyOverlay(o.id);
    for (const Owned& o : markers_) host_.removeMarker(o.id);
    overlays_.clear();
    markers_.clear();
}

int UiSandbox::pushRequire(lua_State* L, const char* name) {
    auto it = modules_.find(name);
    if (it == modules_.end() || it->second.disabled || it->second.resultRef == LUA_NOREF)
        return luaL_error(L, "module '%s' is not loaded", name);
    lua_rawgeti(L, LUA_REGISTRYINDEX, it->second.resultRef);
    return 1;
}

uint32_t UiSandbox::newOverlay(std::string_view name) {
    if (current_ == nullptr) return 0;
    uint32_t id = host_.createOverlay(current_->name, name);
    if (id != 0) overlays_.push_back({current_->instance, id});
    return id;
}

bool UiSandbox::ownsOverlay(uint32_t id) const noexcept {
    return std::any_of(overlays_.begin(), overlays_.end(), [id](const Owned& o) { return o.id == id; });
}

uint32_t UiSandbox::newMarker(double x, double y, std::string_view label) {
    if (current_ == nullptr) return 0;
    uint32_t id = host_.addMarker(current_->name, x, y, label);
    if (id != 0) markers_.push_back({current_->instance, id});
    return id;
}

bool UiSandbox::removeOwnMarker(uint32_t id) {
    for (size_t i = 0; i < markers_.size(); ++i) {
        if (markers_[i].id == id) {
            host_.removeMarker(id);
            markers_.erase(markers_.begin() + (ptrdiff_t)i);
            return true;
        }
    }
    return false;
}

void UiSandbox::addListener(std::string_view event, int fnRef) {
    listeners_.push_back({current_->instance, std::string(event), fnRef});
}

size_t UiSandbox::overlayCount() const noexcept { return overlays_.size(); }
size_t UiSandbox::markerCount() const noexcept { return markers_.size(); }
size_t UiSandbox::listenerCount() const noexcept { return listeners_.size(); }

CallOutcome UiSandbox::run(Module* m, int nargs, int nresults) {
    Module* prev = current_;
    current_ = m;
    printBudget_ = kPrintLinesPerCall;
    CallOutcome out = vm_->call(nargs, nresults);
    current_ = prev;
    if (out.memoryExceeded) vm_->collect();
    return out;
}

void UiSandbox::destroyObjects(uint64_t instance) {
    lua_State* L = vm_->state();
    for (size_t i = 0; i < overlays_.size();) {
        if (overlays_[i].instance == instance) {
            host_.destroyOverlay(overlays_[i].id);
            overlays_.erase(overlays_.begin() + (ptrdiff_t)i);
        } else {
            ++i;
        }
    }
    for (size_t i = 0; i < markers_.size();) {
        if (markers_[i].instance == instance) {
            host_.removeMarker(markers_[i].id);
            markers_.erase(markers_.begin() + (ptrdiff_t)i);
        } else {
            ++i;
        }
    }
    for (size_t i = 0; i < listeners_.size();) {
        if (listeners_[i].instance == instance) {
            luaL_unref(L, LUA_REGISTRYINDEX, listeners_[i].fnRef);
            listeners_.erase(listeners_.begin() + (ptrdiff_t)i);
        } else {
            ++i;
        }
    }
}

void UiSandbox::dropModule(Module& m) {
    lua_State* L = vm_->state();
    destroyObjects(m.instance);
    luaL_unref(L, LUA_REGISTRYINDEX, m.envRef);
    luaL_unref(L, LUA_REGISTRYINDEX, m.resultRef);
    m.envRef = LUA_NOREF;
    m.resultRef = LUA_NOREF;
}

void UiSandbox::disable(Module& m, const std::string& why) {
    dropModule(m);
    m.disabled = true;
    host_.log("openloader-lua event=ui_module_disabled module=" + m.name + " reason=" + why);
}

bool UiSandbox::apply(const PushedUpdate& u) {
    lua_State* L = vm_->state();
    switch (u.op) {
    case OL_NET_UI_OP_RESET:
        reset();
        return true;
    case OL_NET_UI_OP_UNLOAD:
        unload(u.name);
        return true;
    case OL_NET_UI_OP_CONSTANTS:
        installConstants(u.name, u.payload);
        return true;
    case OL_NET_UI_OP_MODULE:
        break;
    default:
        return false;
    }

    const std::string_view src(reinterpret_cast<const char*>(u.payload.data()), u.payload.size());
    auto existing = modules_.find(u.name);
    const bool replacing = existing != modules_.end() && !existing->second.disabled;

    Module m;
    m.name = u.name;
    m.instance = nextInstance_++;
    m.size = u.payload.size();
    std::memcpy(m.sha256, u.sha256, 32);

    auto failed = [&](const CallOutcome& out, const char* stage) {
        const char* reason = out.budgetExceeded ? "instruction_budget" : out.memoryExceeded ? "memory" : stage;
        std::string line = "openloader-lua event=ui_module_failed module=" + u.name + " reason=" + reason +
                           (replacing ? " action=kept_previous" : " action=disabled") + " error=\"" + out.error + "\"";
        for (char& c : line) {
            if (c == '\n' || c == '\r') c = ' ';
        }
        host_.log(line);
        if (!replacing) {
            Module d;
            d.name = u.name;
            d.disabled = true;
            if (existing != modules_.end()) dropModule(existing->second);
            modules_[u.name] = d;
        }
        return false;
    };

    if (!src.empty() && static_cast<unsigned char>(src[0]) == 0x1B) {
        CallOutcome out;
        out.error = "binary chunks are refused";
        return failed(out, "bytecode");
    }

    /* A fresh environment per module instance: its globals are its own, reads
     * fall through to the read-only base. */
    lua_newtable(L);
    lua_createtable(L, 0, 2);
    lua_rawgeti(L, LUA_REGISTRYINDEX, baseRef_);
    lua_setfield(L, -2, "__index");
    lua_pushboolean(L, 0);
    lua_setfield(L, -2, "__metatable");
    lua_setmetatable(L, -2);
    lua_pushvalue(L, -1);
    lua_setfield(L, -2, "_G");
    CallOutcome loaded = vm_->loadText(src, "=ui:" + u.name, -1);
    if (!loaded.ok) {
        lua_pop(L, 1);
        return failed(loaded, "syntax");
    }
    lua_insert(L, -2);
    m.envRef = luaL_ref(L, LUA_REGISTRYINDEX); /* pops the env; the chunk stays */

    CallOutcome ran = run(&m, 0, 1);
    if (!ran.ok) {
        destroyObjects(m.instance);
        luaL_unref(L, LUA_REGISTRYINDEX, m.envRef);
        return failed(ran, "runtime");
    }
    m.resultRef = luaL_ref(L, LUA_REGISTRYINDEX); /* nil -> LUA_REFNIL */
    if (existing != modules_.end()) dropModule(existing->second);
    modules_[u.name] = m;
    return true;
}

void UiSandbox::installConstants(const std::string& name, const std::vector<uint8_t>& payload) {
    std::vector<olnet::UiConstant> list;
    const char* reason = nullptr;
    if (!olnet::parseUiConstants(payload.data(), payload.size(), list, &reason)) {
        host_.log("openloader-lua event=ui_constants_refused group=" + name + " reason=" + (reason ? reason : "?"));
        return;
    }
    lua_State* L = vm_->state();
    lua_rawgeti(L, LUA_REGISTRYINDEX, constantsRef_);
    lua_createtable(L, 0, (int)list.size());
    for (const olnet::UiConstant& c : list) {
        switch (c.type) {
        case OL_NET_UI_CONST_BOOL: lua_pushboolean(L, c.boolean ? 1 : 0); break;
        case OL_NET_UI_CONST_INT: lua_pushinteger(L, (lua_Integer)c.integer); break;
        case OL_NET_UI_CONST_NUMBER: lua_pushnumber(L, c.number); break;
        case OL_NET_UI_CONST_STRING: lua_pushlstring(L, c.text.data(), c.text.size()); break;
        case OL_NET_UI_CONST_COLOR: lua_pushinteger(L, (lua_Integer)c.color); break;
        default: lua_pushnil(L); break;
        }
        lua_setfield(L, -2, c.key.c_str());
    }
    pushProxy(L, -1);
    lua_remove(L, -2);
    lua_setfield(L, -2, name.c_str());
    lua_pop(L, 1);
    constantGroups_[name] = 1;
}

void UiSandbox::unload(const std::string& name) {
    auto it = modules_.find(name);
    if (it == modules_.end()) return;
    dropModule(it->second);
    modules_.erase(it);
}

void UiSandbox::removeConstants(const std::string& name) {
    if (constantGroups_.erase(name) == 0) return;
    lua_State* L = vm_->state();
    lua_rawgeti(L, LUA_REGISTRYINDEX, constantsRef_);
    lua_pushnil(L);
    lua_setfield(L, -2, name.c_str());
    lua_pop(L, 1);
}

void UiSandbox::reset() {
    for (auto& [n, m] : modules_) dropModule(m);
    modules_.clear();
    lua_State* L = vm_->state();
    lua_newtable(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, constantsRef_);
    lua_pushnil(L);
    std::vector<std::string> keys;
    while (lua_next(L, -2) != 0) {
        lua_pop(L, 1);
        if (lua_type(L, -1) == LUA_TSTRING) keys.emplace_back(lua_tostring(L, -1));
    }
    for (const std::string& k : keys) {
        lua_pushnil(L);
        lua_setfield(L, -2, k.c_str());
    }
    lua_pop(L, 2);
    constantGroups_.clear();
    vm_->collect();
}

void UiSandbox::dispatch(std::string_view event, const std::vector<SandboxValue>& args) {
    lua_State* L = vm_->state();
    std::vector<Listener> snapshot;
    for (const Listener& l : listeners_) {
        if (l.event == event) snapshot.push_back(l);
    }
    for (const Listener& l : snapshot) {
        const bool still = std::any_of(listeners_.begin(), listeners_.end(),
                                       [&](const Listener& x) { return x.fnRef == l.fnRef && x.instance == l.instance; });
        if (!still) continue;
        Module* owner = nullptr;
        for (auto& [n, m] : modules_) {
            if (m.instance == l.instance && !m.disabled) owner = &m;
        }
        if (owner == nullptr) continue;
        lua_rawgeti(L, LUA_REGISTRYINDEX, l.fnRef);
        for (const SandboxValue& a : args) {
            switch (a.kind) {
            case SandboxValue::Bool: lua_pushboolean(L, a.boolean ? 1 : 0); break;
            case SandboxValue::Number: lua_pushnumber(L, a.number); break;
            case SandboxValue::String: lua_pushlstring(L, a.text.data(), a.text.size()); break;
            default: lua_pushnil(L); break;
            }
        }
        CallOutcome out = run(owner, (int)args.size(), 0);
        if (out.budgetExceeded || out.memoryExceeded) {
            disable(*owner, out.budgetExceeded ? "instruction_budget" : "memory");
        } else if (!out.ok) {
            std::string line = "openloader-lua event=ui_listener_error module=" + owner->name + " event_name=" +
                               std::string(event) + " error=\"" + out.error + "\"";
            for (char& c : line) {
                if (c == '\n' || c == '\r') c = ' ';
            }
            host_.log(line);
        }
    }
}

bool UiSandbox::hasModule(const std::string& name) const {
    auto it = modules_.find(name);
    return it != modules_.end() && !it->second.disabled;
}

bool UiSandbox::moduleDisabled(const std::string& name) const {
    auto it = modules_.find(name);
    return it != modules_.end() && it->second.disabled;
}

bool UiSandbox::hasConstants(const std::string& name) const { return constantGroups_.count(name) != 0; }

std::vector<std::string> UiSandbox::modules() const {
    std::vector<std::string> out;
    for (const auto& [n, m] : modules_) {
        if (!m.disabled) out.push_back(n);
    }
    return out;
}

bool UiSandbox::moduleField(const std::string& name, const std::string& key, SandboxValue& out) const {
    auto it = modules_.find(name);
    if (it == modules_.end() || it->second.disabled) return false;
    lua_State* L = vm_->state();
    lua_rawgeti(L, LUA_REGISTRYINDEX, it->second.resultRef);
    if (lua_type(L, -1) != LUA_TTABLE) {
        lua_pop(L, 1);
        return false;
    }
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
