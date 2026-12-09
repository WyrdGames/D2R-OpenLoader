# services/runtime

Lifecycle, Resource, SharedEvent, Thread and PluginCommunication service providers. `services/host` holds `GameHooks` (the game-side interface, defaulting to "no game") and the registration glue; `services/localization` holds the Localization service. Tests here drive all three through fakes and through the runtime fixture plugins.
