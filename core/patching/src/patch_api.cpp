#include <openloader/patching/hook_service.h>
#include <openloader/patching/patching.h>

#include <openloader_internal/patch_api.h>

namespace openloader::patching {
namespace {

const D2RL::PluginContext* Context(const void* pluginContext) noexcept {
	return static_cast<const D2RL::PluginContext*>(pluginContext);
}

class PatchApiImpl final : public internal::PatchApi {
public:
	PatchApiImpl() { FillPluginApi(api_); }

	bool patchBytes(const void* ctx, uint64_t rva, const void* expected, uint32_t expectedSize, const void* bytes,
	                uint32_t size) noexcept override {
		return api_.patchBytes(Context(ctx), rva, expected, expectedSize, bytes, size);
	}
	bool patchFill(const void* ctx, uint64_t rva, const void* expected, uint32_t expectedSize, uint8_t value,
	               uint32_t size) noexcept override {
		return api_.patchFill(Context(ctx), rva, expected, expectedSize, value, size);
	}
	bool patchWrite(const void* ctx, uint64_t rva, const void* expected, uint32_t expectedSize, uint64_t value,
	                uint32_t size) noexcept override {
		return api_.patchWrite(Context(ctx), rva, expected, expectedSize, value, size);
	}
	bool patchRel32(const void* ctx, uint64_t rva, const void* expected, uint32_t expectedSize, uint64_t targetRva,
	                uint32_t size, uint32_t kind) noexcept override {
		return api_.patchRel32(Context(ctx), rva, expected, expectedSize, targetRva, size, static_cast<D2RL::Rel32PatchKind>(kind));
	}
	bool checkExpectedBytes(const void* ctx, uint64_t rva, const void* expected, uint32_t expectedSize) noexcept override {
		return api_.checkExpectedBytes(Context(ctx), rva, expected, expectedSize);
	}
	bool installInlineHook(const void* ctx, const void* registration) noexcept override {
		return api_.installInlineHook(Context(ctx), static_cast<const D2RL::InlineHookRegistration*>(registration));
	}

private:
	D2RL::PluginApi api_ {};
};

}

std::unique_ptr<internal::PatchApi> CreatePatchApi() {
	return std::make_unique<PatchApiImpl>();
}

}
