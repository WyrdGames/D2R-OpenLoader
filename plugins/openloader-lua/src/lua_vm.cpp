/* SPDX-License-Identifier: MIT */
#include "lua_vm.hpp"

#include <cstdlib>
#include <cstring>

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
        if (guarded && (vm->memoryHit_ || vm->used_ + grow > vm->limit_)) {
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
        vm->spent_ += kSlice;
        if (vm->spent_ < vm->budget_) return;
        vm->budgetHit_ = true;
    }
    /* From now on every instruction fails, so an inner pcall cannot swallow the
     * error and loop: the next unprotected instruction raises it again. */
    lua_sethook(L, &LuaVm::hook, LUA_MASKCOUNT, 1);
    if (L != vm->L_) lua_sethook(vm->L_, &LuaVm::hook, LUA_MASKCOUNT, 1);
    luaL_error(L, "instruction budget exceeded");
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
