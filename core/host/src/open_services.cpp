#include "open_services.h"

#include <openloader/client/ui_ext.h>
#include <openloader/presentation.h>

#include <cstring>

namespace openloader::core {

namespace {

// Calls that need a joined server answer UNAVAILABLE; the join manifest is not built (UNSUPPORTED).
ol_result OL_CALL OpenChannel(ol_plugin, const ol_channel_desc*, ol_channel*) OL_NOEXCEPT {
	return OL_ERR_UNAVAILABLE;
}

ol_result OL_CALL CloseChannel(ol_plugin, ol_channel) OL_NOEXCEPT {
	return OL_ERR_NOT_FOUND;
}

ol_result OL_CALL Send(ol_plugin, ol_channel, uint32_t, const void*, uint32_t) OL_NOEXCEPT {
	return OL_ERR_UNAVAILABLE;
}

ol_result OL_CALL RequestDirectJoin(ol_plugin, const ol_direct_join_request*) OL_NOEXCEPT {
	return OL_ERR_UNSUPPORTED;
}

ol_result OL_CALL Leave(ol_plugin) OL_NOEXCEPT {
	return OL_ERR_UNAVAILABLE;
}

ol_result OL_CALL GetJoinStatus(ol_plugin, ol_join_status* out) OL_NOEXCEPT {
	if (out == nullptr) return OL_ERR_INVALID_ARG;
	if (out->structSize < sizeof(ol_join_status)) return OL_ERR_BAD_STRUCT_SIZE;
	const uint32_t size = out->structSize;
	std::memset(out, 0, sizeof(ol_join_status));
	out->structSize = size;
	out->state      = OL_JOIN_IDLE;
	out->lastResult = OL_OK;
	return OL_OK;
}

ol_result OL_CALL GetHandshakeResult(ol_plugin, ol_handshake_result*) OL_NOEXCEPT {
	return OL_ERR_UNAVAILABLE;
}

ol_result OL_CALL GetServerPolicy(ol_plugin, ol_server_policy*) OL_NOEXCEPT {
	return OL_ERR_NOT_FOUND;
}

ol_result OL_CALL EnumPolicyScripts(ol_plugin, ol_policy_script*, uint32_t, uint32_t* outCount) OL_NOEXCEPT {
	if (outCount == nullptr) return OL_ERR_INVALID_ARG;
	*outCount = 0;
	return OL_OK;
}

// Not joined: local rules only (docs/design/lua-ui-push.md 2.7).
ol_result OL_CALL CheckScript(ol_plugin, const char* name, const char* sha256) OL_NOEXCEPT {
	return name == nullptr || sha256 == nullptr ? OL_ERR_INVALID_ARG : OL_OK;
}

ol_result OL_CALL GetWireProfile(ol_plugin, uint32_t*) OL_NOEXCEPT {
	return OL_ERR_UNAVAILABLE;
}

ol_result OL_CALL GetFactsStatus(ol_plugin, ol_facts_status*) OL_NOEXCEPT {
	return OL_ERR_UNAVAILABLE;
}

ol_result OL_CALL DeclareMustMatch(ol_plugin, const char*) OL_NOEXCEPT {
	return OL_ERR_UNSUPPORTED;
}

ol_result OL_CALL EnumMustMatch(ol_plugin, ol_must_match*, uint32_t, uint32_t*) OL_NOEXCEPT {
	return OL_ERR_UNSUPPORTED;
}

ol_result OL_CALL BuildManifest(ol_plugin, void*, size_t, size_t*) OL_NOEXCEPT {
	return OL_ERR_UNSUPPORTED;
}

ol_result OL_CALL GetEnvironmentHash(ol_plugin, uint8_t*) OL_NOEXCEPT {
	return OL_ERR_UNSUPPORTED;
}

ol_result OL_CALL GetGroupDigest(ol_plugin, uint32_t, uint8_t*) OL_NOEXCEPT {
	return OL_ERR_UNSUPPORTED;
}

ol_result OL_CALL GetServerPolicyBody(ol_plugin, void*, size_t, size_t* outSize) OL_NOEXCEPT {
	if (outSize != nullptr) *outSize = 0;
	return OL_ERR_NOT_FOUND;
}

ol_result OL_CALL GetLuaPolicy(ol_plugin, ol_lua_policy* out) OL_NOEXCEPT {
	if (out == nullptr) return OL_ERR_INVALID_ARG;
	if (out->structSize < sizeof(ol_lua_policy)) return OL_ERR_BAD_STRUCT_SIZE;
	const uint32_t size = out->structSize;
	std::memset(out, 0, sizeof(ol_lua_policy));
	out->structSize = size;
	out->state      = OL_LUA_POLICY_NONE;
	return OL_OK;
}

ol_result OL_CALL CheckLuaScript(ol_plugin self, const char* name, const char* sha256, const uint8_t*) OL_NOEXCEPT {
	return CheckScript(self, name, sha256);
}

ol_result OL_CALL GetEndpoint(ol_plugin, const char*, char*, size_t, size_t* outLength) OL_NOEXCEPT {
	if (outLength != nullptr) *outLength = 0;
	return OL_ERR_NOT_FOUND;
}

ol_net_api MakeOfflineNet() {
	ol_net_api t {};
	t.structSize          = OL_NET_API_V1_1_SIZE;
	t.version             = OL_NET_VERSION_1_1;
	t.openChannel         = OpenChannel;
	t.closeChannel        = CloseChannel;
	t.send                = Send;
	t.requestDirectJoin   = RequestDirectJoin;
	t.leave               = Leave;
	t.getJoinStatus       = GetJoinStatus;
	t.getHandshakeResult  = GetHandshakeResult;
	t.getServerPolicy     = GetServerPolicy;
	t.enumPolicyScripts   = EnumPolicyScripts;
	t.checkScript         = CheckScript;
	t.getWireProfile      = GetWireProfile;
	t.getFactsStatus      = GetFactsStatus;
	t.declareMustMatch    = DeclareMustMatch;
	t.enumMustMatch       = EnumMustMatch;
	t.buildManifest       = BuildManifest;
	t.getEnvironmentHash  = GetEnvironmentHash;
	t.getGroupDigest      = GetGroupDigest;
	t.getServerPolicyBody = GetServerPolicyBody;
	t.getLuaPolicy        = GetLuaPolicy;
	t.checkLuaScript      = CheckLuaScript;
	t.getEndpoint         = GetEndpoint;
	return t;
}

} // namespace

const ol_net_api& OfflineNetTable() noexcept {
	static const ol_net_api table = MakeOfflineNet();
	return table;
}

OpenServices::OpenServices(uint32_t phase) {
	uiExt_.SetPhase(phase);
	uiExt_.Install();
}

OpenServices::~OpenServices() {
	uiExt_.Uninstall();
}

ServiceTable OpenServices::Find(uint32_t serviceId) const noexcept {
	switch (serviceId) {
	case OL_SERVICE_NET:
		return {&OfflineNetTable(), OL_NET_VERSION_1_1};
	case OL_SERVICE_UI:
		return {ui_.Table(), OL_UI_VERSION};
	case OL_SERVICE_UI_EXT:
		return {uiExt_.Table(), OL_UI_EXT_VERSION};
	default:
		return {};
	}
}

void OpenServices::RemovePlugin(ol_plugin plugin) noexcept {
	uiExt_.OnPluginUnload(plugin);
	ui_.OnPluginUnload(plugin);
}

} // namespace openloader::core
