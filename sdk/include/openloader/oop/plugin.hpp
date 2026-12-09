/* SPDX-License-Identifier: MIT */
#ifndef OPENLOADER_OOP_PLUGIN_HPP
#define OPENLOADER_OOP_PLUGIN_HPP

#include <openloader/api.h>
#include <openloader/oop/core.hpp>
#include <openloader/oop/expected.hpp>

#include <cstring>
#include <memory>

namespace openloader {

class PluginBase {
public:
    virtual ~PluginBase() = default;
    virtual ol_result onLoad(Core& core) = 0;
    virtual void onUnload() {}

protected:
    PluginBase() = default;
    PluginBase(const PluginBase&) = delete;
    PluginBase& operator=(const PluginBase&) = delete;
};

namespace detail {

template <typename Plugin>
struct PluginTraits {
    static_assert(std::is_base_of_v<PluginBase, Plugin>);
    static_assert(requires { { Plugin::manifest() } -> std::same_as<const ol_plugin_manifest*>; });
};

template <typename Plugin>
struct PluginInstance {
    static inline std::unique_ptr<Plugin> instance;
    static inline std::unique_ptr<Core> core;
};

} // namespace detail

} // namespace openloader

#define OL_DEFINE_PLUGIN(PluginClass)                                                           \
    static_assert(std::is_base_of_v<::openloader::PluginBase, PluginClass>,                    \
                  "PluginClass must derive from openloader::PluginBase");                       \
                                                                                               \
    extern "C" OL_PLUGIN_EXPORT const ol_plugin_manifest* OL_CALL ol_plugin_query(void)        \
        OL_NOEXCEPT {                                                                          \
        return PluginClass::manifest();                                                        \
    }                                                                                          \
                                                                                               \
    extern "C" OL_PLUGIN_EXPORT ol_result OL_CALL ol_plugin_load(const ol_load_params* params) \
        OL_NOEXCEPT {                                                                          \
        using Inst = ::openloader::detail::PluginInstance<PluginClass>;                        \
        Inst::core = std::make_unique<::openloader::Core>(params->self, params->api);          \
        Inst::instance = std::make_unique<PluginClass>();                                      \
        ol_result r = Inst::instance->onLoad(*Inst::core);                                    \
        if (OL_FAILED(r)) { Inst::instance.reset(); Inst::core.reset(); }                     \
        return r;                                                                              \
    }                                                                                          \
                                                                                               \
    extern "C" OL_PLUGIN_EXPORT void OL_CALL ol_plugin_unload(ol_plugin) OL_NOEXCEPT {        \
        using Inst = ::openloader::detail::PluginInstance<PluginClass>;                        \
        if (Inst::instance) Inst::instance->onUnload();                                       \
        Inst::instance.reset();                                                                \
        Inst::core.reset();                                                                    \
    }

#endif
