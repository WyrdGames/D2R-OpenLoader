/* SPDX-License-Identifier: LGPL-3.0-or-later
 * openloader-lua: the user's LOCAL scripts, in the plugin's own Lua state.
 *
 *  - Admission: before a script (re)loads, the policy gate answers
 *    (checkLuaScript of net.h v1.1, docs/design/lua-ui-push.md 2.7). A refused
 *    script logs exactly one structured line. While joined, a reload also needs
 *    OL_LUA_POLICY_HOT_RELOAD and the entry's OL_SCRIPT_HOT_RELOAD.
 *  - Hot reload (dev and offline): the new version compiles and runs in a fresh
 *    environment; only when its chunk and on_load succeed does it replace the
 *    running one (whose on_unload runs then). A syntax error, a runtime error or
 *    an exceeded budget rolls back atomically: the old version keeps running
 *    untouched, with one log line.
 *  - A new policy re-checks every running script. A script that is now denied
 *    rolls back to its last allowed version, or unloads when there is none.
 *  - The `ol` table mirrors the OOP SDK (openloader::Core, openloader::Net):
 *    ol.core.log / phase / config_get / config_set, ol.net.lua_policy /
 *    endpoint, ol.events.on. It reaches the client only through the Open API.
 *    The vendored Lua has no io, os, package or debug; dofile and loadfile are
 *    removed and load is text only. */
#pragma once

#include "lua_vm.hpp"
#include "ui_sandbox.hpp"

#include <openloader/net.h>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::lua {

/* The client's answer on local scripts. NetPolicyGate (plugin.cpp) asks the core
 * through ol_net_api; tests may supply their own. */
class PolicyGate {
public:
    virtual ~PolicyGate() = default;
    virtual bool joined() = 0;
    /* OL_OK or OL_ERR_DENIED; detail names the rule. */
    virtual ol_result check(const std::string& name, const std::string& sha256Hex, const uint8_t* signature,
                            std::string& detail) = 0;
    /* While joined: OL_LUA_POLICY_HOT_RELOAD and the entry's OL_SCRIPT_HOT_RELOAD. */
    virtual bool hotReloadAllowed(const std::string& name) = 0;
};

/* What the `ol` bindings reach; plugin.cpp implements it over openloader::Core
 * and openloader::Net. */
class CoreFacade {
public:
    virtual ~CoreFacade() = default;
    virtual void log(int level, std::string_view text) = 0;
    virtual uint32_t phase() = 0;
    virtual bool configGet(std::string_view key, SandboxValue& out) = 0;
    virtual bool configSet(std::string_view key, const SandboxValue& value) = 0;
    virtual bool luaPolicy(ol_lua_policy& out) = 0;
    virtual bool endpoint(std::string_view name, std::string& url) = 0;
};

struct ScriptSource {
    std::string name;
    std::string text;
    std::optional<std::array<uint8_t, 64>> signature;
};

enum class LoadResult {
    Loaded,     /* first load */
    Reloaded,   /* replaced the running version */
    Unchanged,  /* the same SHA-256 is already running */
    RolledBack, /* the new version failed; the old one keeps running */
    Refused,    /* the policy said no; nothing changed */
    Failed      /* a first load failed; nothing runs */
};

class ScriptHost {
public:
    using LogSink = std::function<void(const std::string&)>;

    static constexpr uint32_t kInstructionBudget = 50000000u;
    static constexpr size_t kMemoryBytes = 64u * 1024u * 1024u;
    static constexpr size_t kHistory = 4; /* allowed versions kept per script */

    static std::unique_ptr<ScriptHost> create(PolicyGate& gate, CoreFacade* core, LogSink log);
    ~ScriptHost();

    LoadResult load(const ScriptSource& source);
    bool unload(const std::string& name);
    /* Re-checks every running script against the policy now in effect. */
    void reapplyPolicy();
    void dispatch(std::string_view event, const std::vector<SandboxValue>& args);

    /* Dev hot reload from disk: name -> path (and path + ".sig" when present). */
    void watch(const std::string& name, const std::string& path);
    /* Reads every watched file; reloads the changed ones. Returns the attempts. */
    size_t pollFiles();

    [[nodiscard]] bool running(const std::string& name) const;
    [[nodiscard]] std::string runningSha(const std::string& name) const;
    [[nodiscard]] bool moduleField(const std::string& name, const std::string& key, SandboxValue& out) const;
    /* Coverage audit: C functions reachable from the globals and the string
     * metatable that are not charged to the budget (pcall and coroutine.* are
     * left unwrapped on purpose, see build()). */
    [[nodiscard]] std::vector<std::string> unchargedFunctions() const;
    [[nodiscard]] LuaVm& vm() noexcept { return *vm_; }

    /* Internal: used by the binding C functions. */
    struct Instance;
    CoreFacade* core() noexcept { return core_; }
    Instance* current() noexcept { return current_; }
    void addListener(std::string_view event, int fnRef);

    struct Version {
        std::string text;
        std::string sha;
        std::optional<std::array<uint8_t, 64>> signature;
    };
    struct Instance {
        uint64_t id = 0;
        int envRef = LUA_NOREF;
        int moduleRef = LUA_NOREF;
        Version version;
    };

private:
    ScriptHost(PolicyGate& gate, CoreFacade* core, LogSink log) : gate_(gate), core_(core), log_(std::move(log)) {}
    bool build();
    /* Compiles and runs v in a fresh environment and swaps it in on success. */
    bool activate(const std::string& name, const Version& v, std::string& stage, CallOutcome& out);
    void drop(Instance& inst, bool callUnload);
    void remember(const std::string& name, const Version& v);
    void line(const std::string& text);

    struct Script {
        std::optional<Instance> active;
        std::vector<Version> history; /* allowed versions, oldest first */
        std::string path;
    };
    struct Listener {
        uint64_t instance;
        std::string event;
        int fnRef;
    };

    PolicyGate& gate_;
    CoreFacade* core_;
    LogSink log_;
    std::unique_ptr<LuaVm> vm_;
    std::map<std::string, Script> scripts_;
    std::vector<Listener> listeners_;
    Instance* current_ = nullptr;
    uint64_t nextId_ = 1;
};

[[nodiscard]] std::string sha256Hex(std::string_view text);

}
