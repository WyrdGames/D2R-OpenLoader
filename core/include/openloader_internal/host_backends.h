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
// these backends. Registry publish order: Boot composes first and publishes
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

} // namespace openloader::internal
