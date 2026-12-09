/* SPDX-License-Identifier: MIT */
#ifndef OPENLOADER_OOP_HOOKS_HPP
#define OPENLOADER_OOP_HOOKS_HPP

#include <openloader/hooks.h>
#include <openloader/oop/expected.hpp>

#include <cstdint>
#include <utility>
#include <vector>

namespace openloader {

class ScopedHook {
public:
    ScopedHook() noexcept = default;
    ScopedHook(ol_plugin self, const ol_hooks_api* api, ol_hook link) noexcept
        : self_(self), api_(api), link_(link) {}

    ~ScopedHook() { reset(); }

    ScopedHook(ScopedHook&& o) noexcept
        : self_(o.self_), api_(o.api_), link_(o.link_) { o.link_ = {}; }
    ScopedHook& operator=(ScopedHook&& o) noexcept {
        if (this != &o) { reset(); self_ = o.self_; api_ = o.api_; link_ = o.link_; o.link_ = {}; }
        return *this;
    }

    ScopedHook(const ScopedHook&) = delete;
    ScopedHook& operator=(const ScopedHook&) = delete;

    Result remove(uint32_t timeoutMs = 5000) noexcept {
        if (OL_HANDLE_IS_NULL(link_) || !api_) return Result(OL_OK);
        ol_result r = api_->remove(self_, link_, timeoutMs);
        if (OL_SUCCEEDED(r)) link_ = {};
        return Result(r);
    }

    void reset() noexcept { remove(); }

    [[nodiscard]] ol_hook handle() const noexcept { return link_; }
    [[nodiscard]] bool valid() const noexcept { return !OL_HANDLE_IS_NULL(link_); }

private:
    ol_plugin self_{};
    const ol_hooks_api* api_{};
    ol_hook link_{};
};

class Hooks {
public:
    Hooks(ol_plugin self, const ol_hooks_api* api) noexcept : self_(self), api_(api) {}

    [[nodiscard]] const ol_hooks_api* raw() const noexcept { return api_; }

    [[nodiscard]] Expected<ScopedHook> install(const ol_hook_desc* desc) noexcept {
        ol_hook link{};
        ol_result r = api_->install(self_, desc, &link);
        if (OL_SUCCEEDED(r)) return ScopedHook(self_, api_, link);
        return errorCodeFromResult(r);
    }

    [[nodiscard]] Expected<ol_hook_site_info> getSite(const char* module, const char* site) const noexcept {
        ol_hook_site_info info{};
        info.structSize = sizeof(info);
        ol_result r = api_->getSite(self_, module, site, &info);
        return Expected<ol_hook_site_info>::fromResult(r, info);
    }

    [[nodiscard]] Expected<std::vector<ol_hook_site_info>> enumSites(const char* module = nullptr) const {
        uint32_t count = 0;
        api_->enumSites(self_, module, nullptr, 0, &count);
        std::vector<ol_hook_site_info> sites(count);
        if (count > 0) sites[0].structSize = sizeof(ol_hook_site_info);
        ol_result r = api_->enumSites(self_, module, sites.data(), count, &count);
        if (OL_SUCCEEDED(r)) { sites.resize(count); return sites; }
        return errorCodeFromResult(r);
    }

    [[nodiscard]] Expected<std::vector<ol_hook_link_info>> queryChain(
            const char* module, const char* site) const {
        uint32_t count = 0;
        api_->queryChain(self_, module, site, nullptr, 0, &count);
        std::vector<ol_hook_link_info> links(count);
        if (count > 0) links[0].structSize = sizeof(ol_hook_link_info);
        ol_result r = api_->queryChain(self_, module, site, links.data(), count, &count);
        if (OL_SUCCEEDED(r)) { links.resize(count); return links; }
        return errorCodeFromResult(r);
    }

    [[nodiscard]] Expected<uint32_t> getInFlight(ol_hook link) const noexcept {
        uint32_t count = 0;
        ol_result r = api_->getInFlight(self_, link, &count);
        return Expected<uint32_t>::fromResult(r, count);
    }

    Result waitIdle(ol_hook link, uint32_t timeoutMs) const noexcept {
        return Result(api_->waitIdle(self_, link, timeoutMs));
    }

    [[nodiscard]] Expected<std::vector<ol_module_info>> enumModules() const {
        uint32_t count = 0;
        api_->enumModules(self_, nullptr, 0, &count);
        std::vector<ol_module_info> mods(count);
        if (count > 0) mods[0].structSize = sizeof(ol_module_info);
        ol_result r = api_->enumModules(self_, mods.data(), count, &count);
        if (OL_SUCCEEDED(r)) { mods.resize(count); return mods; }
        return errorCodeFromResult(r);
    }

    [[nodiscard]] Expected<ol_module_info> getModule(const char* module) const noexcept {
        ol_module_info info{};
        info.structSize = sizeof(info);
        ol_result r = api_->getModule(self_, module, &info);
        return Expected<ol_module_info>::fromResult(r, info);
    }

    Result checkSite(const char* module, const char* site) const noexcept {
        return Result(api_->checkSite(self_, module, site));
    }

private:
    ol_plugin self_;
    const ol_hooks_api* api_;
};

} // namespace openloader

#endif
