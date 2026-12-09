/* SPDX-License-Identifier: LGPL-3.0-or-later
 * openloader-lua: one Lua 5.4 state with a heap cap (a counting lua_Alloc) and an
 * instruction budget per call (a count hook armed from the host side).
 *
 * Only text chunks load (mode "t"): bytecode is refused everywhere. The vendored
 * Lua has no io, os, package or debug library compiled in (third_party/lua). */
#pragma once

/* The vendored Lua is compiled as C++ (third_party/lua/README.md): no extern "C". */
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::lua {

struct VmLimits {
    size_t memoryBytes = 8u * 1024u * 1024u;
    uint32_t instructionBudget = 1000000u; /* VM instructions per call; 0 = unlimited */
};

struct CallOutcome {
    bool ok = false;
    bool budgetExceeded = false;
    bool memoryExceeded = false;
    bool syntax = false; /* the failure was a load (compile) error */
    std::string error;
};

class LuaVm {
public:
    static constexpr size_t kMinMemoryBytes = 256u * 1024u;

    /* nullptr when the state cannot be created within the limit. */
    static std::unique_ptr<LuaVm> create(const VmLimits& limits);
    ~LuaVm();

    LuaVm(const LuaVm&) = delete;
    LuaVm& operator=(const LuaVm&) = delete;

    [[nodiscard]] lua_State* state() const noexcept { return L_; }
    [[nodiscard]] static LuaVm* from(lua_State* L) noexcept;

    /* Compiles source text (mode "t") and leaves the function on the stack. With
     * envIndex != 0 the table at that stack index becomes the chunk's _ENV. On
     * failure nothing is pushed. */
    CallOutcome loadText(std::string_view source, const std::string& chunkName, int envIndex);

    /* Calls the function below nargs arguments with the budget and the heap cap
     * armed. On success nresults values are left; on failure nothing. A nested
     * call (from inside a running call) shares the outer budget. */
    CallOutcome call(int nargs, int nresults);

    [[nodiscard]] size_t memoryUsed() const noexcept { return used_; }
    [[nodiscard]] size_t memoryLimit() const noexcept { return limit_; }
    [[nodiscard]] uint32_t instructionBudget() const noexcept { return budget_; }
    [[nodiscard]] bool running() const noexcept { return depth_ > 0; }
    void setInstructionBudget(uint32_t budget) noexcept { budget_ = budget; }
    /* Never below what is in use. */
    void setMemoryLimit(size_t bytes) noexcept;
    /* A full collection outside any call. */
    void collect() noexcept;

    /* xpcall for script environments. The stock one runs the message handler
     * from inside the count hook when the budget runs out, where hooks are off,
     * so a looping handler would never stop. This one calls the function
     * protected, re-raises a hit limit, and otherwise runs the handler as an
     * ordinary (budgeted) call. */
    static int protectedXpcall(lua_State* L);

    /* Work done in C never reaches the count hook. It is charged here instead,
     * in instruction units: by the patched Lua core and string library
     * (third_party/lua/openloader/ol_lua_budget.h) and by the wrappers below.
     * Raises the budget error when the running call's budget is spent. No
     * effect outside a call. */
    static void charge(lua_State* L, uint64_t units);
    /* Bytes of string work per instruction unit. */
    static constexpr uint64_t kBytesPerUnit = 4;

    /* How a wrapped C function is charged before (and after) it runs. */
    enum class Charge : int {
        Flat,    /* one unit: O(1) functions */
        Bytes,   /* the bytes of its string arguments, then of its string results */
        Rep,     /* string.rep: Bytes plus the copies it is about to make */
        Move,    /* table.move: Bytes plus e - f + 1 */
        Shift,   /* table.insert, table.remove: plus #t */
        Unpack,  /* table.unpack: plus j - i + 1 */
        Sort,    /* table.sort: plus n * (log2 n + 1) */
        Concat,  /* table.concat: Bytes plus j - i + 1 */
        Collect, /* collectgarbage: the heap size, except for "count" and "isrunning" */
    };
    /* Replaces every C function field of the table at tableIndex by its charged
     * wrapper. `library` names the table ("base", "string", "table", "math",
     * "utf8", or anything else for host bindings) and picks each function's
     * Charge; names in `skip` stay as they are. */
    static void chargeLibrary(lua_State* L, int tableIndex, std::string_view library,
                              std::initializer_list<std::string_view> skip = {});
    /* Replaces the function on top of the stack by its charged wrapper. */
    static void wrapTop(lua_State* L, Charge kind);
    /* The value at index is a charged wrapper. */
    [[nodiscard]] static bool isCharged(lua_State* L, int index);
    [[nodiscard]] static Charge chargeFor(std::string_view library, std::string_view name) noexcept;

    /* Every C function reachable from the value at index through table fields
     * and metatables (raw, ignoring __metatable locks) that is not a charged
     * wrapper, with the path it was found at ("string.find", "<mt>.__len"). For
     * the coverage audit in the contract tests. */
    struct Uncharged {
        std::string path;
        lua_CFunction fn;
    };
    [[nodiscard]] static std::vector<Uncharged> unchargedFrom(lua_State* L, int index, const std::string& root);

private:
    LuaVm() = default;
    static void* alloc(void* ud, void* ptr, size_t osize, size_t nsize) noexcept;
    static void hook(lua_State* L, lua_Debug* ar);
    [[noreturn]] static void exhaust(LuaVm* vm, lua_State* L);
    static void coreCharge(lua_State* L, size_t units);
    static std::string errorText(lua_State* L, int index);

    lua_State* L_ = nullptr;
    size_t used_ = 0;
    size_t limit_ = 0;
    uint32_t budget_ = 0;
    uint64_t spent_ = 0; /* instructions of the current outer call, every thread */
    int depth_ = 0;
    bool budgetHit_ = false;
    bool memoryHit_ = false;
    bool enforce_ = false; /* the heap cap is in force (after creation, until close) */
    bool loading_ = false;
};

}
