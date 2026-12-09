#pragma once

// Per-area host backend interfaces for the internal registry (S1B, additive).
//
// A host supplies optional per-area backends through ol_host_services
// (trailing fields, checked with OL_STRUCT_HAS_FIELD). The core wraps each
// backend struct in a C++ interface published to the session Registry, so
// every lane queries backends the same way it queries other internal
// interfaces.
//
// ComponentId range 256..263 and Capability range 256..263 are reserved for
// these backends; 264..279 for the client v1.1 backends (S2A), of which
// 264..270 are assigned below. Registry publish order: Boot composes first and publishes
// the backends it finds in ol_host_services; later lanes find them. A null
// backend pointer or a pointer past the host's structSize sets the matching
// Capability to NotSupplied.

#include <openloader_internal/registry.h>

#include <openloader/host/backend/boot.h>
#include <openloader/host/backend/lifecycle.h>
#include <openloader/host/backend/net.h>
#include <openloader/host/backend/replication.h>
#include <openloader/host/backend/ui.h>
#include <openloader/host/backend/input.h>
#include <openloader/host/backend/data_items.h>
#include <openloader/host/backend/units.h>
// Client v1.1 backends (S2A).
#include <openloader/host/backend/ui_ext.h>
#include <openloader/host/backend/stash_ui.h>
#include <openloader/host/backend/strings_ui.h>
#include <openloader/host/backend/chat.h>
#include <openloader/host/backend/render_audio.h>
#include <openloader/host/backend/controller.h>
#include <openloader/host/backend/world_view.h>

#include <cstdint>

namespace openloader::internal {

// Extended ComponentIds for per-area backends (256+).
inline constexpr ComponentId kComponentBootBackend =
    static_cast<ComponentId>(256);
inline constexpr ComponentId kComponentLifecycleBackend =
    static_cast<ComponentId>(257);
inline constexpr ComponentId kComponentNetBackend =
    static_cast<ComponentId>(258);
inline constexpr ComponentId kComponentReplicationBackend =
    static_cast<ComponentId>(259);
inline constexpr ComponentId kComponentUiBackend =
    static_cast<ComponentId>(260);
inline constexpr ComponentId kComponentInputBackend =
    static_cast<ComponentId>(261);
inline constexpr ComponentId kComponentDataItemsBackend =
    static_cast<ComponentId>(262);
inline constexpr ComponentId kComponentUnitsBackend =
    static_cast<ComponentId>(263);

// Extended Capabilities for per-area backends (256+).
inline constexpr Capability kCapBootBackend =
    static_cast<Capability>(256);
inline constexpr Capability kCapLifecycleBackend =
    static_cast<Capability>(257);
inline constexpr Capability kCapNetBackend =
    static_cast<Capability>(258);
inline constexpr Capability kCapReplicationBackend =
    static_cast<Capability>(259);
inline constexpr Capability kCapUiBackend =
    static_cast<Capability>(260);
inline constexpr Capability kCapInputBackend =
    static_cast<Capability>(261);
inline constexpr Capability kCapDataItemsBackend =
    static_cast<Capability>(262);
inline constexpr Capability kCapUnitsBackend =
    static_cast<Capability>(263);

// Client v1.1 ComponentIds and Capabilities (264..270; 271..279 stay free).
inline constexpr ComponentId kComponentUiExtBackend =
    static_cast<ComponentId>(264);
inline constexpr ComponentId kComponentStashUiBackend =
    static_cast<ComponentId>(265);
inline constexpr ComponentId kComponentStringsUiBackend =
    static_cast<ComponentId>(266);
inline constexpr ComponentId kComponentChatBackend =
    static_cast<ComponentId>(267);
inline constexpr ComponentId kComponentRenderAudioBackend =
    static_cast<ComponentId>(268);
inline constexpr ComponentId kComponentControllerBackend =
    static_cast<ComponentId>(269);
inline constexpr ComponentId kComponentWorldViewBackend =
    static_cast<ComponentId>(270);
inline constexpr Capability kCapUiExtBackend =
    static_cast<Capability>(264);
inline constexpr Capability kCapStashUiBackend =
    static_cast<Capability>(265);
inline constexpr Capability kCapStringsUiBackend =
    static_cast<Capability>(266);
inline constexpr Capability kCapChatBackend =
    static_cast<Capability>(267);
inline constexpr Capability kCapRenderAudioBackend =
    static_cast<Capability>(268);
inline constexpr Capability kCapControllerBackend =
    static_cast<Capability>(269);
inline constexpr Capability kCapWorldViewBackend =
    static_cast<Capability>(270);

// Thin wrappers that hold a snapshot of the host's C backend struct, bound
// to the session's userData. Each is published into the Registry at compose
// time by Boot, after probing ol_host_services.

class BootBackendService {
public:
    static constexpr ComponentId kComponentId = kComponentBootBackend;
    static constexpr uint32_t kInterfaceVersion = 1;

    virtual ~BootBackendService() = default;
    [[nodiscard]] virtual const ol_boot_backend& backend() const noexcept = 0;
    [[nodiscard]] virtual void* userData() const noexcept = 0;
};

class LifecycleBackendService {
public:
    static constexpr ComponentId kComponentId = kComponentLifecycleBackend;
    static constexpr uint32_t kInterfaceVersion = 1;

    virtual ~LifecycleBackendService() = default;
    [[nodiscard]] virtual const ol_lifecycle_backend& backend() const noexcept = 0;
    [[nodiscard]] virtual void* userData() const noexcept = 0;
};

class NetBackendService {
public:
    static constexpr ComponentId kComponentId = kComponentNetBackend;
    static constexpr uint32_t kInterfaceVersion = 1;

    virtual ~NetBackendService() = default;
    [[nodiscard]] virtual const ol_net_backend& backend() const noexcept = 0;
    [[nodiscard]] virtual void* userData() const noexcept = 0;
};

class ReplicationBackendService {
public:
    static constexpr ComponentId kComponentId = kComponentReplicationBackend;
    static constexpr uint32_t kInterfaceVersion = 1;

    virtual ~ReplicationBackendService() = default;
    [[nodiscard]] virtual const ol_replication_backend& backend() const noexcept = 0;
    [[nodiscard]] virtual void* userData() const noexcept = 0;
};

class UiBackendService {
public:
    static constexpr ComponentId kComponentId = kComponentUiBackend;
    static constexpr uint32_t kInterfaceVersion = 1;

    virtual ~UiBackendService() = default;
    [[nodiscard]] virtual const ol_ui_backend& backend() const noexcept = 0;
    [[nodiscard]] virtual void* userData() const noexcept = 0;
};

class InputBackendService {
public:
    static constexpr ComponentId kComponentId = kComponentInputBackend;
    static constexpr uint32_t kInterfaceVersion = 1;

    virtual ~InputBackendService() = default;
    [[nodiscard]] virtual const ol_input_backend& backend() const noexcept = 0;
    [[nodiscard]] virtual void* userData() const noexcept = 0;
};

class DataItemsBackendService {
public:
    static constexpr ComponentId kComponentId = kComponentDataItemsBackend;
    static constexpr uint32_t kInterfaceVersion = 1;

    virtual ~DataItemsBackendService() = default;
    [[nodiscard]] virtual const ol_data_items_backend& backend() const noexcept = 0;
    [[nodiscard]] virtual void* userData() const noexcept = 0;
};

class UnitsBackendService {
public:
    static constexpr ComponentId kComponentId = kComponentUnitsBackend;
    static constexpr uint32_t kInterfaceVersion = 1;

    virtual ~UnitsBackendService() = default;
    [[nodiscard]] virtual const ol_units_backend& backend() const noexcept = 0;
    [[nodiscard]] virtual void* userData() const noexcept = 0;
};

// Client v1.1 backend wrappers. Boot publishes one when the host supplies the
// backend; the owning Wave 2 lane's service binds its core hooks (bindCore)
// once, during attach, before any plugin loads.

class UiExtBackendService {
public:
    static constexpr ComponentId kComponentId = kComponentUiExtBackend;
    static constexpr uint32_t kInterfaceVersion = 1;

    virtual ~UiExtBackendService() = default;
    [[nodiscard]] virtual const ol_ui_ext_backend& backend() const noexcept = 0;
    [[nodiscard]] virtual void* userData() const noexcept = 0;
};

class StashUiBackendService {
public:
    static constexpr ComponentId kComponentId = kComponentStashUiBackend;
    static constexpr uint32_t kInterfaceVersion = 1;

    virtual ~StashUiBackendService() = default;
    [[nodiscard]] virtual const ol_stash_ui_backend& backend() const noexcept = 0;
    [[nodiscard]] virtual void* userData() const noexcept = 0;
};

class StringsUiBackendService {
public:
    static constexpr ComponentId kComponentId = kComponentStringsUiBackend;
    static constexpr uint32_t kInterfaceVersion = 1;

    virtual ~StringsUiBackendService() = default;
    [[nodiscard]] virtual const ol_strings_ui_backend& backend() const noexcept = 0;
    [[nodiscard]] virtual void* userData() const noexcept = 0;
};

class ChatBackendService {
public:
    static constexpr ComponentId kComponentId = kComponentChatBackend;
    static constexpr uint32_t kInterfaceVersion = 1;

    virtual ~ChatBackendService() = default;
    [[nodiscard]] virtual const ol_chat_backend& backend() const noexcept = 0;
    [[nodiscard]] virtual void* userData() const noexcept = 0;
};

class RenderAudioBackendService {
public:
    static constexpr ComponentId kComponentId = kComponentRenderAudioBackend;
    static constexpr uint32_t kInterfaceVersion = 1;

    virtual ~RenderAudioBackendService() = default;
    [[nodiscard]] virtual const ol_render_audio_backend& backend() const noexcept = 0;
    [[nodiscard]] virtual void* userData() const noexcept = 0;
};

class ControllerBackendService {
public:
    static constexpr ComponentId kComponentId = kComponentControllerBackend;
    static constexpr uint32_t kInterfaceVersion = 1;

    virtual ~ControllerBackendService() = default;
    [[nodiscard]] virtual const ol_controller_backend& backend() const noexcept = 0;
    [[nodiscard]] virtual void* userData() const noexcept = 0;
};

class WorldViewBackendService {
public:
    static constexpr ComponentId kComponentId = kComponentWorldViewBackend;
    static constexpr uint32_t kInterfaceVersion = 1;

    virtual ~WorldViewBackendService() = default;
    [[nodiscard]] virtual const ol_world_view_backend& backend() const noexcept = 0;
    [[nodiscard]] virtual void* userData() const noexcept = 0;
};

} // namespace openloader::internal
