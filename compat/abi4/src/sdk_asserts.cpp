// The seam's numbers equal the vendored ABI 4 PluginSDK's.
#include <D2RLPlugin/context.h>
#include <D2RLPlugin/lifecycle.h>
#include <D2RLPlugin/resource.h>
#include <D2RLPlugin/services.h>

#include <openloader_compat/abi4/plugin_probe.h>
#include <openloader_internal/compat_adapter.h>

#include <cstddef>
#include <string_view>

namespace {

namespace compat = openloader::internal::compat;

template <class E>
constexpr uint32_t u(E e) noexcept {
    return static_cast<uint32_t>(e);
}

static_assert(D2RL_PLUGIN_ABI_VERSION == 4);
static_assert(D2RL_PLUGIN_MANIFEST_RESOURCE_ID == compat::kManifestResourceId);
static_assert(std::string_view(D2RL_PLUGIN_GET_INFO_EXPORT) == "D2RLoaderGetPluginInfo");
static_assert(std::string_view(D2RL_PLUGIN_LOAD_EXPORT) == "D2RLoaderLoadPlugin");
static_assert(std::string_view(D2RL_PLUGIN_UNLOAD_EXPORT) == "D2RLoaderUnloadPlugin");
static_assert(offsetof(D2RL::PluginInfo, abiVersion) == sizeof(uint32_t));
// ABI 5 reuses these layouts (its sdk_asserts.cpp checks the same numbers).
static_assert(sizeof(D2RL::PluginContext) == 200 && sizeof(D2RL::PluginApi) == 224);

#define OL_SAME_ID(name) static_assert(u(D2RL::ServiceId::name) == u(compat::ServiceId::name), #name)
OL_SAME_ID(Lifecycle);
OL_SAME_ID(Resource);
OL_SAME_ID(CustomTable);
OL_SAME_ID(Panel);
OL_SAME_ID(Inventory);
OL_SAME_ID(Network);
OL_SAME_ID(Input);
OL_SAME_ID(DataTable);
OL_SAME_ID(SharedEvent);
OL_SAME_ID(Diagnostics);
OL_SAME_ID(GameRule);
OL_SAME_ID(Widget);
OL_SAME_ID(Thread);
OL_SAME_ID(Localization);
OL_SAME_ID(Item);
OL_SAME_ID(Http);
OL_SAME_ID(ItemInteraction);
OL_SAME_ID(Encounter);
OL_SAME_ID(Mutation);
OL_SAME_ID(Overlay);
OL_SAME_ID(PluginCommunication);
#undef OL_SAME_ID

#define OL_SAME_RESULT(name) static_assert(u(D2RL::ServiceQueryResult::name) == u(compat::QueryResult::name), #name)
OL_SAME_RESULT(Success);
OL_SAME_RESULT(InvalidArgument);
OL_SAME_RESULT(UnknownService);
OL_SAME_RESULT(UnsupportedVersion);
OL_SAME_RESULT(Unavailable);
OL_SAME_RESULT(OwnerInactive);
#undef OL_SAME_RESULT

// The last ABI 4 id is the seam's last defined id for ABI 4.
static_assert(compat::isDefinedServiceId(4, u(D2RL::ServiceId::PluginCommunication)));
static_assert(!compat::isDefinedServiceId(4, u(D2RL::ServiceId::PluginCommunication) + 1));

} // namespace
