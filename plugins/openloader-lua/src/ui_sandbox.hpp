/* SPDX-License-Identifier: LGPL-3.0-or-later
 * openloader-lua: the read-only sandbox for server-pushed Lua UI modules
 * (docs/design/lua-ui-push.md section 5). One sandbox per join, a separate
 * lua_State from the plugin's own.
 *
 *  - Loading: text chunks only; bytecode is refused.
 *  - Library: base without dofile, loadfile, load, require (replaced by the
 *    sandbox's own), collectgarbage except "count", rawset on protected tables,
 *    and setmetatable with __gc; string without dump (pattern functions bounded);
 *    table, math, utf8. No io, os, package, debug or coroutine.
 *  - Every shared table is a read-only proxy whose metatable is locked.
 *  - Bindings read and draw only: world.get, ui.overlay (sandbox-owned
 *    overlays), automap.marker (the sandbox's own layer), events.on (observe
 *    only). Chat, net channels, WebSockets, HTTP, config or file writes, input
 *    decisions, item actions, hooks and research are never bound.
 *  - Limits: an instruction budget per callback and a heap cap. A module that
 *    exceeds either is disabled until its next update, with one log line.
 *  - Lifetime: what a module created goes when it unloads, on RESET and when
 *    the sandbox (the join) ends. */
#pragma once

#include "lua_vm.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::lua {

struct SandboxValue {
    enum Kind { Nil, Bool, Number, String } kind = Nil;
    bool boolean = false;
    double number = 0;
    std::string text;

    static SandboxValue ofBool(bool b) { SandboxValue v; v.kind = Bool; v.boolean = b; return v; }
    static SandboxValue ofNumber(double n) { SandboxValue v; v.kind = Number; v.number = n; return v; }
    static SandboxValue ofString(std::string s) { SandboxValue v; v.kind = String; v.text = std::move(s); return v; }
};

/* What the sandbox may reach of the client. Implementations forward to the
 * Open API read/draw services (client_world.h, world_view.h, strings_ui.h,
 * ui_ext.h reads, overlays, automap); nothing here can write or send. */
class SandboxHost {
public:
    virtual ~SandboxHost() = default;
    virtual void log(std::string_view line) = 0;
    /* A read-only query by key ("player.life", "area.name", ...). */
    virtual bool query(std::string_view key, SandboxValue& out) = 0;
    /* 0 = refused. */
    virtual uint32_t createOverlay(std::string_view module, std::string_view name) = 0;
    virtual void drawText(uint32_t overlay, double x, double y, std::string_view text, uint32_t color) = 0;
    virtual void clearOverlay(uint32_t overlay) = 0;
    virtual void destroyOverlay(uint32_t overlay) = 0;
    virtual uint32_t addMarker(std::string_view module, double x, double y, std::string_view label) = 0;
    virtual void removeMarker(uint32_t marker) = 0;
};

struct SandboxLimits {
    uint32_t instructionBudget = 0;
    size_t memoryBytes = 0;
};

/* One admitted type 18 update, copied out of OL_EVENT_UI_PUSH. */
struct PushedUpdate {
    uint32_t op = 0;
    uint32_t updateId = 0;
    uint32_t flags = 0;
    std::string name;
    std::vector<uint8_t> payload;
    uint8_t sha256[32] {};
};

class UiSandbox {
public:
    /* The client's own maxima; the LUA record may only lower them. */
    static constexpr uint32_t kDefaultInstructionBudget = 1000000u;
    static constexpr uint32_t kMaxInstructionBudget = 5000000u;
    static constexpr uint32_t kDefaultMemoryKiB = 8192u;
    static constexpr uint32_t kMaxMemoryKiB = 32768u;
    static constexpr size_t kPatternSubjectMax = 65536u;
    static constexpr size_t kPatternMax = 512u;
    static constexpr int kPrintLinesPerCall = 32;

    /* 0 = the client's default; above the client's maximum = the maximum. */
    static SandboxLimits limitsFor(uint32_t policyBudget, uint32_t policyMemoryKiB) noexcept;

    static std::unique_ptr<UiSandbox> create(SandboxHost& host, const SandboxLimits& limits);
    ~UiSandbox();

    UiSandbox(const UiSandbox&) = delete;
    UiSandbox& operator=(const UiSandbox&) = delete;

    /* Applies one admitted update. False (with one log line) when a module did
     * not load; a failed REPLACE keeps the previous module running. */
    bool apply(const PushedUpdate& update);
    void unload(const std::string& name);
    void removeConstants(const std::string& name);
    void reset();

    /* Calls every observe-only listener of the event; return values are ignored. */
    void dispatch(std::string_view event, const std::vector<SandboxValue>& args);

    [[nodiscard]] bool hasModule(const std::string& name) const;
    [[nodiscard]] bool moduleDisabled(const std::string& name) const;
    [[nodiscard]] bool hasConstants(const std::string& name) const;
    [[nodiscard]] std::vector<std::string> modules() const;
    /* Coverage audit: C functions a module can reach (the base, the string
     * metatable, every held module's result) that are not charged to the
     * budget, minus the read-only proxies' own metamethods (O(1), or iteration
     * the Lua core charges). Empty when every entry point is charged. */
    [[nodiscard]] std::vector<std::string> unchargedFunctions() const;
    /* A field of a module's returned table, read raw (no metamethods run). */
    [[nodiscard]] bool moduleField(const std::string& name, const std::string& key, SandboxValue& out) const;
    [[nodiscard]] size_t overlayCount() const noexcept;
    [[nodiscard]] size_t markerCount() const noexcept;
    [[nodiscard]] size_t listenerCount() const noexcept;
    [[nodiscard]] LuaVm& vm() noexcept { return *vm_; }

    /* Internal: used by the binding C functions. */
    struct Module;
    SandboxHost& host() noexcept { return host_; }
    Module* current() noexcept { return current_; }
    int pushRequire(lua_State* L, const char* name);
    uint32_t newOverlay(std::string_view name);
    bool ownsOverlay(uint32_t id) const noexcept;
    uint32_t newMarker(double x, double y, std::string_view label);
    bool removeOwnMarker(uint32_t id);
    void addListener(std::string_view event, int fnRef);
    bool takePrintSlot() noexcept { return printBudget_-- > 0; }

    struct Module {
        std::string name;
        uint64_t instance = 0;
        bool disabled = false;
        int envRef = LUA_NOREF;
        int resultRef = LUA_NOREF;
        size_t size = 0;
        uint8_t sha256[32] {};
    };

private:
    UiSandbox(SandboxHost& host) : host_(host) {}
    bool build();
    void installConstants(const std::string& name, const std::vector<uint8_t>& payload);
    void destroyObjects(uint64_t instance);
    void dropModule(Module& m);
    void disable(Module& m, const std::string& why);
    CallOutcome run(Module* m, int nargs, int nresults);

    struct Listener {
        uint64_t instance;
        std::string event;
        int fnRef;
    };
    struct Owned {
        uint64_t instance;
        uint32_t id;
    };

    SandboxHost& host_;
    std::unique_ptr<LuaVm> vm_;
    int baseRef_ = LUA_NOREF;      /* the read-only base proxy every module env reads */
    int constantsRef_ = LUA_NOREF; /* the raw group table behind server.constants */
    std::map<std::string, Module> modules_;
    std::map<std::string, int> constantGroups_; /* the groups present in constantsRef_ */
    std::vector<Listener> listeners_;
    std::vector<Owned> overlays_;
    std::vector<Owned> markers_;
    Module* current_ = nullptr;
    uint64_t nextInstance_ = 1;
    int printBudget_ = 0;
};

}
