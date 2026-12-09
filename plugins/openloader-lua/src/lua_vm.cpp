/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "lua_vm.hpp"

#include <ol_lua_budget.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace openloader::lua {

static_assert(LUA_EXTRASPACE >= sizeof(void*), "the extra space holds the LuaVm pointer");

void* LuaVm::alloc(void* ud, void* ptr, size_t osize, size_t nsize) noexcept {
    LuaVm* vm = static_cast<LuaVm*>(ud);
    const size_t old = ptr != nullptr ? osize : 0;
    if (nsize == 0) {
        std::free(ptr);
        vm->used_ -= old;
        return nullptr;
    }
    if (nsize > old) {
        const size_t grow = nsize - old;
        /* Once a call hit the cap, growth stays refused until that call returns,
         * so a script cannot catch the error and keep allocating. */
        /* The cap applies inside protected script work only (calls and loads):
         * a host-side allocation must never raise an unprotected Lua error. */
        const bool guarded = vm->enforce_ && (vm->depth_ > 0 || vm->loading_);
        if (guarded && (vm->memoryHit_ || vm->used_ >= vm->limit_ || grow > vm->limit_ - vm->used_)) {
            vm->memoryHit_ = true;
            return nullptr;
        }
    }
    void* p = std::realloc(ptr, nsize);
    if (p == nullptr) return nullptr;
    vm->used_ = vm->used_ - old + nsize;
    return p;
}

namespace {
/* The count hook fires every kSlice instructions and adds them to one counter of
 * the VM. Threads inherit the hook when created (lua_newthread), so coroutines
 * spend the same budget as the thread that runs them. */
constexpr int kSlice = 1000;
}

void LuaVm::hook(lua_State* L, lua_Debug*) {
    LuaVm* vm = from(L);
    if (vm == nullptr || vm->depth_ == 0) return;
    if (!vm->budgetHit_) {
        /* The slice, plus hash-chain steps not drained yet (ol_lua_budget.h). */
        const uint64_t chain = ol_lua_pending;
        ol_lua_pending = 0;
        vm->spent_ += kSlice + chain;
        if (vm->spent_ < vm->budget_) return;
    }
    exhaust(vm, L);
}

void LuaVm::exhaust(LuaVm* vm, lua_State* L) {
    vm->budgetHit_ = true;
    /* From now on every instruction fails, so an inner pcall cannot swallow the
     * error and loop: the next unprotected instruction raises it again. */
    lua_sethook(L, &LuaVm::hook, LUA_MASKCOUNT, 1);
    if (L != vm->L_) lua_sethook(vm->L_, &LuaVm::hook, LUA_MASKCOUNT, 1);
    /* A literal, not luaL_error: formatting would concatenate, and concatenation
     * is itself charged. */
    lua_pushliteral(L, "instruction budget exceeded");
    lua_error(L);
    std::abort(); /* not reached: lua_error does not return */
}

void LuaVm::charge(lua_State* L, uint64_t units) {
    LuaVm* vm = from(L);
    if (vm == nullptr || vm->depth_ == 0 || vm->budget_ == 0) return;
    /* Every charge is at a safe point: take the pending hash-chain steps too. */
    units += ol_lua_pending;
    ol_lua_pending = 0;
    if (!vm->budgetHit_) {
        vm->spent_ = units > UINT64_MAX - vm->spent_ ? UINT64_MAX : vm->spent_ + units;
        if (vm->spent_ < vm->budget_) return;
    }
    exhaust(vm, L);
}

void LuaVm::coreCharge(lua_State* L, size_t units) {
    charge(L, units);
}

int LuaVm::protectedXpcall(lua_State* L) {
    luaL_checkany(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    const int n = lua_gettop(L);
    lua_pushboolean(L, 1);
    lua_pushvalue(L, 1);
    for (int i = 3; i <= n; ++i) lua_pushvalue(L, i);
    if (lua_pcall(L, n - 2, LUA_MULTRET, 0) == LUA_OK) return lua_gettop(L) - n;
    LuaVm* vm = from(L);
    if (vm != nullptr && (vm->budgetHit_ || vm->memoryHit_)) return lua_error(L);
    lua_pushvalue(L, 2);
    lua_insert(L, -2);
    (void)lua_pcall(L, 1, 1, 0); /* the handler's result, or its own error */
    lua_pushboolean(L, 0);
    lua_insert(L, -2);
    return 2;
}

namespace {

constexpr uint64_t kSaturated = UINT64_MAX / 4;

uint64_t saturate(double units) {
    return units >= (double)kSaturated ? kSaturated : units <= 0 ? 0 : (uint64_t)units;
}

uint64_t stringBytes(lua_State* L, int from, int to) {
    uint64_t bytes = 0;
    for (int i = from; i <= to; ++i) {
        if (lua_type(L, i) == LUA_TSTRING) bytes += lua_rawlen(L, i);
    }
    return bytes;
}

/* An integer argument as luaL_checkinteger reads it (floats with an integer
 * value and numeric strings too); `fallback` when absent or nil. */
bool intArg(lua_State* L, int arg, lua_Integer fallback, lua_Integer& out) {
    if (lua_isnoneornil(L, arg)) {
        out = fallback;
        return true;
    }
    int isnum = 0;
    out = lua_tointegerx(L, arg, &isnum);
    return isnum != 0;
}

/* #t as the library reads it (luaL_len, which may call __len), or 0 when the
 * argument is not a table (the library then raises its own error). */
lua_Integer lengthOf(lua_State* L, int arg) {
    return lua_type(L, arg) == LUA_TTABLE ? luaL_len(L, arg) : 0;
}

uint64_t span(lua_Integer first, lua_Integer last) {
    if (last < first) return 0;
    const lua_Unsigned d = (lua_Unsigned)last - (lua_Unsigned)first;
    return d >= kSaturated ? kSaturated : (uint64_t)d + 1;
}

int chargedCall(lua_State* L);

/* Units charged before the call, beyond the bytes of the string arguments. A
 * return of true means the call is answered without running the original. */
bool precharge(lua_State* L, LuaVm::Charge kind, uint64_t& units) {
    switch (kind) {
    case LuaVm::Charge::Rep: {
        lua_Integer n = 0;
        if (!intArg(L, 2, 0, n) || n <= 0) return false;
        const int t1 = lua_type(L, 1), t3 = lua_type(L, 3);
        const bool strOk = t1 == LUA_TSTRING || t1 == LUA_TNUMBER;
        const bool sepOk = t3 == LUA_TNONE || t3 == LUA_TNIL || t3 == LUA_TSTRING || t3 == LUA_TNUMBER;
        if (!strOk || !sepOk) return false; /* the original raises its error */
        size_t l = 0, lsep = 0;
        lua_tolstring(L, 1, &l);
        if (t3 == LUA_TSTRING || t3 == LUA_TNUMBER) lua_tolstring(L, 3, &lsep);
        if (l == 0 && lsep == 0) {
            /* n empty copies: upstream would loop n times to build "". */
            lua_pushliteral(L, "");
            return true;
        }
        units += saturate((double)n * (double)(l + lsep + LuaVm::kBytesPerUnit) / (double)LuaVm::kBytesPerUnit);
        return false;
    }
    case LuaVm::Charge::Move: {
        lua_Integer f = 0, e = 0;
        if (intArg(L, 2, 0, f) && intArg(L, 3, 0, e)) units += span(f, e);
        return false;
    }
    case LuaVm::Charge::Shift: {
        const lua_Integer n = lengthOf(L, 1);
        units += n > 0 ? (uint64_t)n : 0;
        return false;
    }
    case LuaVm::Charge::Unpack:
    case LuaVm::Charge::Concat: {
        const int iArg = kind == LuaVm::Charge::Unpack ? 2 : 3;
        lua_Integer i = 1, j = 0;
        if (!intArg(L, iArg, 1, i)) return false;
        if (lua_isnoneornil(L, iArg + 1)) j = lengthOf(L, 1);
        else if (!intArg(L, iArg + 1, 0, j)) return false;
        units += span(i, j);
        return false;
    }
    case LuaVm::Charge::Sort: {
        const lua_Integer n = lengthOf(L, 1);
        if (n > 1) {
            int bits = 0;
            for (lua_Integer v = n; v > 0; v >>= 1) ++bits;
            units += saturate((double)n * (double)(bits + 1));
        }
        return false;
    }
    case LuaVm::Charge::Collect: {
        const char* opt = lua_type(L, 1) == LUA_TSTRING ? lua_tostring(L, 1) : "collect";
        if (std::strcmp(opt, "count") != 0 && std::strcmp(opt, "isrunning") != 0) {
            LuaVm* vm = LuaVm::from(L);
            if (vm != nullptr) units += vm->memoryUsed() / LuaVm::kBytesPerUnit;
        }
        return false;
    }
    default:
        return false;
    }
}

/* Upvalue 1: the original function; upvalue 2: its LuaVm::Charge. */
int chargedCall(lua_State* L) {
    const auto kind = static_cast<LuaVm::Charge>(lua_tointeger(L, lua_upvalueindex(2)));
    const int n = lua_gettop(L);
    const bool bytes = kind != LuaVm::Charge::Flat;
    uint64_t units = 1 + (bytes ? stringBytes(L, 1, n) / LuaVm::kBytesPerUnit : 0);
    if (precharge(L, kind, units)) {
        LuaVm::charge(L, units);
        return 1;
    }
    LuaVm::charge(L, units);
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_insert(L, 1);
    lua_call(L, n, LUA_MULTRET);
    const int results = lua_gettop(L);
    /* Always charged, even when 0: this drains hash-chain steps of the call. */
    LuaVm::charge(L, bytes ? stringBytes(L, 1, results) / LuaVm::kBytesPerUnit : 0);
    return results;
}

}

LuaVm::Charge LuaVm::chargeFor(std::string_view library, std::string_view name) noexcept {
    if (library == "string") {
        if (name == "rep") return Charge::Rep;
        if (name == "len") return Charge::Flat;
        return Charge::Bytes;
    }
    if (library == "table") {
        if (name == "move") return Charge::Move;
        if (name == "insert" || name == "remove") return Charge::Shift;
        if (name == "unpack") return Charge::Unpack;
        if (name == "sort") return Charge::Sort;
        if (name == "concat") return Charge::Concat;
        return Charge::Bytes;
    }
    if (library == "base") {
        static constexpr std::string_view kFlat[] = {"assert", "error", "getmetatable", "ipairs", "next",
                                                     "pairs", "pcall", "rawlen", "select", "setmetatable",
                                                     "type", "xpcall"};
        for (std::string_view f : kFlat) {
            if (name == f) return Charge::Flat;
        }
        if (name == "collectgarbage") return Charge::Collect;
        return Charge::Bytes;
    }
    return Charge::Bytes; /* math, utf8 (string arguments are coerced or scanned), host bindings */
}

void LuaVm::wrapTop(lua_State* L, Charge kind) {
    lua_pushinteger(L, static_cast<lua_Integer>(kind));
    lua_pushcclosure(L, chargedCall, 2);
}

bool LuaVm::isCharged(lua_State* L, int index) {
    return lua_tocfunction(L, index) == &chargedCall;
}

void LuaVm::chargeLibrary(lua_State* L, int tableIndex, std::string_view library,
                          std::initializer_list<std::string_view> skip) {
    tableIndex = lua_absindex(L, tableIndex);
    std::vector<std::string> names;
    lua_pushnil(L);
    while (lua_next(L, tableIndex) != 0) {
        if (lua_type(L, -2) == LUA_TSTRING && lua_iscfunction(L, -1) && !isCharged(L, -1)) {
            std::string k = lua_tostring(L, -2);
            bool skipped = false;
            for (std::string_view s : skip) skipped = skipped || s == k;
            if (!skipped) names.push_back(std::move(k));
        }
        lua_pop(L, 1);
    }
    for (const std::string& k : names) {
        lua_getfield(L, tableIndex, k.c_str());
        wrapTop(L, chargeFor(library, k));
        lua_setfield(L, tableIndex, k.c_str());
    }
}

namespace {

void walk(lua_State* L, int idx, const std::string& path, std::vector<const void*>& seen,
          std::vector<LuaVm::Uncharged>& out) {
    idx = lua_absindex(L, idx);
    if (lua_iscfunction(L, idx)) {
        if (!LuaVm::isCharged(L, idx)) out.push_back({path, lua_tocfunction(L, idx)});
        return;
    }
    if (lua_type(L, idx) != LUA_TTABLE) return;
    const void* p = lua_topointer(L, idx);
    for (const void* s : seen) {
        if (s == p) return;
    }
    seen.push_back(p);
    lua_pushnil(L);
    while (lua_next(L, idx) != 0) {
        std::string key = lua_type(L, -2) == LUA_TSTRING ? lua_tostring(L, -2) : "?";
        walk(L, -1, path.empty() ? key : path + "." + key, seen, out);
        lua_pop(L, 1);
    }
    if (lua_getmetatable(L, idx)) {
        walk(L, -1, path + ".<mt>", seen, out);
        lua_pop(L, 1);
    }
}

}

std::vector<LuaVm::Uncharged> LuaVm::unchargedFrom(lua_State* L, int index, const std::string& root) {
    std::vector<Uncharged> out;
    std::vector<const void*> seen;
    walk(L, index, root, seen, out);
    return out;
}

std::unique_ptr<LuaVm> LuaVm::create(const VmLimits& limits) {
    std::unique_ptr<LuaVm> vm(new LuaVm());
    vm->limit_ = limits.memoryBytes < kMinMemoryBytes ? kMinMemoryBytes : limits.memoryBytes;
    vm->budget_ = limits.instructionBudget;
    vm->enforce_ = true;
    lua_State* L = lua_newstate(&LuaVm::alloc, vm.get());
    if (L == nullptr) return nullptr;
    vm->L_ = L;
    LuaVm* self = vm.get();
    std::memcpy(lua_getextraspace(L), &self, sizeof(self));
    ol_lua_charge = &LuaVm::coreCharge; /* every VM is a LuaVm */
    return vm;
}

LuaVm::~LuaVm() {
    if (L_ != nullptr) {
        enforce_ = false;
        lua_close(L_);
    }
}

LuaVm* LuaVm::from(lua_State* L) noexcept {
    LuaVm* vm = nullptr;
    std::memcpy(&vm, lua_getextraspace(L), sizeof(vm));
    return vm;
}

void LuaVm::setMemoryLimit(size_t bytes) noexcept {
    if (bytes < kMinMemoryBytes) bytes = kMinMemoryBytes;
    limit_ = bytes < used_ ? used_ : bytes;
}

void LuaVm::collect() noexcept {
    if (depth_ > 0) return;
    /* A collection may need a little memory itself; finalizers never exist in a
     * sandbox (setmetatable refuses __gc there). */
    lua_gc(L_, LUA_GCCOLLECT);
}

std::string LuaVm::errorText(lua_State* L, int index) {
    /* Never call __tostring here: it would run script code outside the budget. */
    if (lua_type(L, index) == LUA_TSTRING) {
        size_t n = 0;
        const char* s = lua_tolstring(L, index, &n);
        return std::string(s, n > 400 ? 400 : n);
    }
    return std::string("(error object is a ") + luaL_typename(L, index) + " value)";
}

CallOutcome LuaVm::loadText(std::string_view source, const std::string& chunkName, int envIndex) {
    CallOutcome out;
    if (envIndex != 0) envIndex = lua_absindex(L_, envIndex);
    memoryHit_ = false;
    loading_ = true;
    int st = luaL_loadbufferx(L_, source.data(), source.size(), chunkName.c_str(), "t");
    loading_ = false;
    if (st != LUA_OK) {
        out.syntax = true;
        out.memoryExceeded = st == LUA_ERRMEM || memoryHit_;
        out.error = errorText(L_, -1);
        lua_pop(L_, 1);
        memoryHit_ = false;
        return out;
    }
    if (envIndex != 0) {
        lua_pushvalue(L_, envIndex);
        if (lua_setupvalue(L_, -2, 1) == nullptr) lua_pop(L_, 1);
    }
    out.ok = true;
    return out;
}

CallOutcome LuaVm::call(int nargs, int nresults) {
    CallOutcome out;
    const bool outer = depth_ == 0;
    if (outer) {
        budgetHit_ = false;
        memoryHit_ = false;
        spent_ = 0;
        ol_lua_pending = 0; /* host-side lookups are not the script's */
        if (budget_ != 0) lua_sethook(L_, &LuaVm::hook, LUA_MASKCOUNT, kSlice);
    }
    ++depth_;
    int st = lua_pcall(L_, nargs, nresults, 0);
    --depth_;
    if (st != LUA_OK) {
        out.error = errorText(L_, -1);
        lua_pop(L_, 1);
    }
    out.ok = st == LUA_OK;
    out.budgetExceeded = budgetHit_;
    out.memoryExceeded = memoryHit_ || st == LUA_ERRMEM;
    if (outer) {
        lua_sethook(L_, nullptr, 0, 0);
        budgetHit_ = false;
        memoryHit_ = false;
    }
    if (out.ok && (out.budgetExceeded || out.memoryExceeded)) {
        /* A limit was hit and swallowed somewhere: the call still counts as failed. */
        lua_pop(L_, nresults == LUA_MULTRET ? 0 : nresults);
        out.ok = false;
        if (out.error.empty()) out.error = out.budgetExceeded ? "instruction budget exceeded" : "not enough memory";
    }
    return out;
}

}
