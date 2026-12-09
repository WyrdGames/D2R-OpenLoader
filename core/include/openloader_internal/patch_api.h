#pragma once

// ABI 4 PluginApi patch and inline-hook slots by RVA (M-L2 publishes, M-L3 calls); false until the Runtime link step.

#include <openloader_internal/registry.h>

#include <cstdint>

namespace openloader::internal {

class PatchApi {
public:
    static constexpr ComponentId kComponentId = ComponentId::PatchApi;
    static constexpr uint32_t kInterfaceVersion = 1;

    virtual ~PatchApi() = default;

    virtual bool patchBytes(const void* pluginContext, uint64_t rva, const void* expected, uint32_t expectedSize,
                            const void* bytes, uint32_t size) noexcept = 0;
    virtual bool patchFill(const void* pluginContext, uint64_t rva, const void* expected, uint32_t expectedSize,
                           uint8_t value, uint32_t size) noexcept = 0;
    virtual bool patchWrite(const void* pluginContext, uint64_t rva, const void* expected, uint32_t expectedSize,
                            uint64_t value, uint32_t size) noexcept = 0;
    // `kind` is the SDK's Rel32PatchKind (1 jump, 2 call).
    virtual bool patchRel32(const void* pluginContext, uint64_t rva, const void* expected, uint32_t expectedSize,
                            uint64_t targetRva, uint32_t size, uint32_t kind) noexcept = 0;
    virtual bool checkExpectedBytes(const void* pluginContext, uint64_t rva, const void* expected,
                                    uint32_t expectedSize) noexcept = 0;
    virtual bool installInlineHook(const void* pluginContext, const void* registration) noexcept = 0;
};

} // namespace openloader::internal
