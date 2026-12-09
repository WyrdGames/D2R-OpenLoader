/* SPDX-License-Identifier: LGPL-3.0-or-later
 * openloader-lua: the plugin entry. It adds no hooks: everything goes through the
 * Open API v1/v1.1 tables (core, net, overlay) and its events.
 *
 * Configuration (the plugin's own table in OpenLoader.toml):
 *   scripts    = "hud,map"   local scripts: <data dir>/scripts/<name>.lua (+ .sig)
 *   hot_reload = true        dev/offline hot reload: files are re-read every second
 * The loader's [server_policy] (allow_ui_push, trusted_keys) is the core's: the
 * core admits type 18 updates and computes trust before any event arrives here. */
#include "push_manager.hpp"
#include "script_host.hpp"
#include "ui_sandbox.hpp"

#include <openloader/oop/openloader.hpp>
#include <openloader/presentation.h>

#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace {

using namespace openloader;
using namespace openloader::lua;

/* ---- The policy gate over ol_net_api --------------------------------------- */

class NetPolicyGate final : public PolicyGate {
public:
    NetPolicyGate(Core& core, Net net) : core_(core), net_(net) {}

    bool joined() override {
        auto s = net_.joinStatus();
        if (!s) return false;
        uint32_t st = s.value().state;
        return st == OL_JOIN_ACCEPTED || st == OL_JOIN_ENTERING || st == OL_JOIN_IN_GAME;
    }

    ol_result check(const std::string& name, const std::string& sha, const uint8_t* sig, std::string& detail) override {
        if (!net_.hasV1_1()) {
            /* A v1 core: only the v1 list rule exists. */
            Result r = net_.checkScript(name.c_str(), sha.c_str());
            if (!r && r.raw() == OL_ERR_UNSUPPORTED) return OL_OK;
            return r.raw();
        }
        Result r = net_.checkLuaScript(name.c_str(), sha.c_str(),
                                       sig ? std::span<const uint8_t>(sig, 64) : std::span<const uint8_t>());
        if (!r.ok()) {
            ol_detail d {};
            d.structSize = sizeof(d);
            if (OL_SUCCEEDED(core_.raw()->getLastDetail(core_.self(), &d))) detail.assign(d.text, strnlen(d.text, sizeof(d.text)));
        }
        return r.raw();
    }

    bool hotReloadAllowed(const std::string& name) override {
        auto lua = net_.luaPolicy();
        if (!lua) return true;
        if (!lua.value().present()) return true;
        if (!lua.value().hotReload()) return false;
        auto scripts = net_.policyScripts();
        if (!scripts) return false;
        for (const ol_policy_script& s : scripts.value()) {
            if (name == std::string(s.name, strnlen(s.name, sizeof(s.name))) && (s.flags & OL_SCRIPT_HOT_RELOAD))
                return true;
        }
        return false;
    }

    PolicyView view() {
        PolicyView v;
        v.joined = joined();
        if (auto lua = net_.luaPolicy()) v.lua = lua.value().raw();
        if (auto s = net_.policyScripts()) v.scripts = std::move(s.value());
        if (auto b = net_.serverPolicyBody()) v.body = std::move(b.value());
        return v;
    }

    Net& net() { return net_; }

private:
    Core& core_;
    Net net_;
};

/* ---- ol.core / ol.net bindings over the OOP wrappers ----------------------- */

class OopCoreFacade final : public CoreFacade {
public:
    OopCoreFacade(Core& core, Net net) : core_(core), net_(net) {}

    void log(int level, std::string_view text) override {
        std::string t(text);
        core_.log(static_cast<ol_log_level_t>(level), t.c_str());
    }
    uint32_t phase() override {
        auto p = core_.phase();
        return p ? (uint32_t)p.value() : 0u;
    }
    bool configGet(std::string_view key, SandboxValue& out) override {
        std::string k(key);
        if (auto b = core_.configGetBool(OL_CONFIG_PLUGIN, k.c_str())) { out = SandboxValue::ofBool(b.value()); return true; }
        if (auto i = core_.configGetInt(OL_CONFIG_PLUGIN, k.c_str())) { out = SandboxValue::ofNumber((double)i.value()); return true; }
        if (auto f = core_.configGetFloat(OL_CONFIG_PLUGIN, k.c_str())) { out = SandboxValue::ofNumber(f.value()); return true; }
        if (auto s = core_.configGetString(OL_CONFIG_PLUGIN, k.c_str())) { out = SandboxValue::ofString(s.value()); return true; }
        return false;
    }
    bool configSet(std::string_view key, const SandboxValue& v) override {
        std::string k(key);
        switch (v.kind) {
        case SandboxValue::Bool: return core_.configSetBool(k.c_str(), v.boolean).ok();
        case SandboxValue::Number: return core_.configSetFloat(k.c_str(), v.number).ok();
        case SandboxValue::String: return core_.configSetString(k.c_str(), v.text.c_str()).ok();
        default: return false;
        }
    }
    bool luaPolicy(ol_lua_policy& out) override {
        auto p = net_.luaPolicy();
        if (!p) return false;
        out = p.value().raw();
        return true;
    }
    bool endpoint(std::string_view name, std::string& url) override {
        std::string n(name);
        auto e = net_.endpoint(n.c_str());
        if (!e) return false;
        url = e.value();
        return true;
    }

private:
    Core& core_;
    Net net_;
};

/* ---- Sandbox host: retained overlays drawn through ol_overlay_api ---------- */

class OverlayHost final : public SandboxHost {
public:
    OverlayHost(Core& core, const ol_overlay_api* overlays) : core_(core), api_(overlays) {}
    ~OverlayHost() override {
        std::vector<uint32_t> ids;
        {
            std::lock_guard lock(mutex_);
            for (auto& [id, o] : overlays_) ids.push_back(id);
        }
        for (uint32_t id : ids) destroyOverlay(id);
    }

    void log(std::string_view line) override {
        std::string t(line);
        core_.log(OL_LOG_INFO, t.c_str());
    }
    /* Reads are answered from the plugin's read-only world snapshot; none is
     * wired yet, so every query is "unknown" (nil in Lua). */
    bool query(std::string_view, SandboxValue&) override { return false; }

    uint32_t createOverlay(std::string_view module, std::string_view name) override {
        if (api_ == nullptr || api_->addOverlay == nullptr) return 0;
        auto o = std::make_unique<Overlay>();
        o->owner = this;
        o->name = std::string(module) + "." + std::string(name);
        std::lock_guard lock(mutex_);
        if (overlays_.size() >= 64) return 0;
        uint32_t id = nextId_++;
        o->id = id;
        ol_overlay_desc d {};
        d.structSize = sizeof(d);
        d.layer = OL_LAYER_HUD;
        d.name = o->name.c_str();
        d.draw = &OverlayHost::draw;
        d.userData = o.get();
        if (OL_FAILED(api_->addOverlay(core_.self(), &d, &o->handle))) return 0;
        overlays_[id] = std::move(o);
        return id;
    }
    void drawText(uint32_t id, double x, double y, std::string_view text, uint32_t color) override {
        std::lock_guard lock(mutex_);
        auto it = overlays_.find(id);
        if (it == overlays_.end() || it->second->items.size() >= 256) return;
        it->second->items.push_back({(int32_t)x, (int32_t)y, std::string(text), color});
    }
    void clearOverlay(uint32_t id) override {
        std::lock_guard lock(mutex_);
        auto it = overlays_.find(id);
        if (it != overlays_.end()) it->second->items.clear();
    }
    void destroyOverlay(uint32_t id) override {
        std::unique_ptr<Overlay> o;
        {
            std::lock_guard lock(mutex_);
            auto it = overlays_.find(id);
            if (it == overlays_.end()) return;
            o = std::move(it->second);
            overlays_.erase(it);
        }
        if (api_ && api_->removeOverlay) api_->removeOverlay(core_.self(), o->handle);
    }
    uint32_t addMarker(std::string_view, double, double, std::string_view) override { return 0; }
    void removeMarker(uint32_t) override {}

private:
    struct Item {
        int32_t x, y;
        std::string text;
        uint32_t color;
    };
    struct Overlay {
        OverlayHost* owner = nullptr;
        uint32_t id = 0;
        std::string name;
        ol_overlay handle {};
        std::vector<Item> items;
    };

    static void OL_CALL draw(const ol_draw_context* dc, void* userData) OL_NOEXCEPT {
        auto* o = static_cast<Overlay*>(userData);
        if (dc == nullptr || dc->api == nullptr || dc->api->drawText == nullptr) return;
        std::lock_guard lock(o->owner->mutex_);
        for (const Item& it : o->items) dc->api->drawText(dc, it.x, it.y, it.text.c_str(), it.color, 0);
    }

    Core& core_;
    const ol_overlay_api* api_;
    std::mutex mutex_;
    std::map<uint32_t, std::unique_ptr<Overlay>> overlays_;
    uint32_t nextId_ = 1;
};

/* ---- The plugin ------------------------------------------------------------ */

class OpenLoaderLua final : public PluginBase {
public:
    static const ol_plugin_manifest* manifest() {
        static const ol_plugin_manifest m = {
            sizeof(ol_plugin_manifest), OL_API_VERSION, "openloader-lua", "OpenLoader Lua", "1.1.0",
            OL_PLUGIN_FLAG_NETWORK, 0, 0, nullptr, 0, 0};
        return &m;
    }

    ol_result onLoad(Core& core) override {
        core_ = &core;
        auto net = Net::query(core);
        if (!net) return net.raw();
        const ol_overlay_api* overlays = nullptr;
        if (auto o = core.queryService<ol_overlay_api>(OL_SERVICE_OVERLAY, OL_OVERLAY_VERSION)) overlays = o.value();

        gate_ = std::make_unique<NetPolicyGate>(core, net.value());
        facade_ = std::make_unique<OopCoreFacade>(core, net.value());
        host_ = std::make_unique<OverlayHost>(core, overlays);
        auto log = [this](const std::string& line) { core_->log(OL_LOG_WARN, line.c_str()); };
        scripts_ = ScriptHost::create(*gate_, facade_.get(), log);
        if (!scripts_) return OL_ERR_INTERNAL;
        push_ = std::make_unique<PushManager>(*host_, log);

        subscribe(OL_EVENT_UI_PUSH);
        subscribe(OL_EVENT_SERVER_POLICY);
        subscribe(OL_EVENT_JOIN_STATE);
        subscribe(OL_EVENT_GAME_FRAME);

        loadConfiguredScripts();
        return OL_OK;
    }

    void onUnload() override {
        subs_.clear();
        push_.reset();
        scripts_.reset();
        host_.reset();
    }

private:
    void subscribe(uint32_t eventId) {
        auto s = core_->subscribe(eventId, OL_THREAD_GAME, 0, &OpenLoaderLua::onEvent, this);
        if (s) subs_.push_back(std::move(s.value()));
    }

    void loadConfiguredScripts() {
        auto list = core_->configGetString(OL_CONFIG_PLUGIN, "scripts");
        auto dir = core_->path(OL_PATH_DATA_DIR);
        if (!list || !dir) return;
        auto hot = core_->configGetBool(OL_CONFIG_PLUGIN, "hot_reload");
        hotReload_ = hot && hot.value();
        std::string names = list.value();
        size_t start = 0;
        while (start <= names.size()) {
            size_t comma = names.find(',', start);
            std::string name = names.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
            while (!name.empty() && name.front() == ' ') name.erase(name.begin());
            while (!name.empty() && name.back() == ' ') name.pop_back();
            if (!name.empty()) scripts_->watch(name, dir.value() + "/scripts/" + name + ".lua");
            if (comma == std::string::npos) break;
            start = comma + 1;
        }
        scripts_->pollFiles();
    }

    static void OL_CALL onEvent(const ol_event* ev, void* ud) OL_NOEXCEPT {
        auto* self = static_cast<OpenLoaderLua*>(ud);
        if (ev == nullptr || self == nullptr) return;
        switch (ev->eventId) {
        case OL_EVENT_UI_PUSH:
            if (const ol_event_ui_push* p = UiPushEvent::cast(ev)) self->push_->onUiPush(*p, self->gate_->view());
            break;
        case OL_EVENT_SERVER_POLICY: {
            PolicyView v = self->gate_->view();
            self->push_->onPolicyChanged(v);
            self->scripts_->reapplyPolicy();
            break;
        }
        case OL_EVENT_JOIN_STATE: {
            if (ev->structSize < sizeof(ol_event_join_state)) break;
            uint32_t st = reinterpret_cast<const ol_event_join_state*>(ev)->state;
            if (st == OL_JOIN_CLOSED || st == OL_JOIN_FAILED || st == OL_JOIN_REFUSED || st == OL_JOIN_IDLE) {
                self->push_->joinEnded();
                self->scripts_->reapplyPolicy();
            }
            break;
        }
        case OL_EVENT_GAME_FRAME:
            if (self->hotReload_ && ++self->frames_ % 60 == 0) self->scripts_->pollFiles();
            if (self->push_->sandbox()) self->push_->sandbox()->dispatch("frame", {});
            self->scripts_->dispatch("frame", {});
            break;
        default:
            break;
        }
    }

    Core* core_ = nullptr;
    std::unique_ptr<NetPolicyGate> gate_;
    std::unique_ptr<OopCoreFacade> facade_;
    std::unique_ptr<OverlayHost> host_;
    std::unique_ptr<ScriptHost> scripts_;
    std::unique_ptr<PushManager> push_;
    std::vector<ScopedSubscription> subs_;
    bool hotReload_ = false;
    uint64_t frames_ = 0;
};

}

OL_DEFINE_PLUGIN(OpenLoaderLua)
