#pragma once

namespace openloader::core {
class Core;
}

namespace openloader::frontend {

class PanelPageSource;

// Called from the core constructor. No game backend is bound here, so the
// Network, Input, Panel, Widget, Overlay and Http services stay Unavailable
// until a host attaches providers built on its own backends.
void register_frontend_services(core::Core& core);

// The Panel player-page lookups, answered by the game-data services of the
// active core. Pass it to PanelProvider when attaching a Panel provider.
[[nodiscard]] PanelPageSource& InventoryPageSource() noexcept;

}
