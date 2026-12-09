# services/frontend

Panel, Widget, Overlay and Input service providers (one library each in `panel/`, `widget/`, `overlay/`, `input/`), plus `common` (the provider base) and `register_frontend_services`. Network and Http live in `services/net`.

Each provider talks to the game through a backend interface (`PanelGame`, `WidgetGame`, `OverlayGame`, `InputGame`). No backend is bound here; services stay Unavailable until a host attaches providers built on its own backends. Tests use fakes.
