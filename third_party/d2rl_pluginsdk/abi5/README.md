# PluginSDK ABI 5 headers

The `include/` tree and `LICENSE` of the MIT-licensed D2RLoader PluginSDK v0.4.0
(source commit `27491caea045acb3b1715ac13a95508c665163be`, the bundle's `master`; it has no
`v0.4.0` tag). The files are unchanged. It adds ABI 5 (ServiceIds 22 to 24) to the ABI 4 SDK
vendored one level up (v0.3.0), which stays the SDK for everything else.

Used only by `compat/abi5/` and its tests. A target that links this tree must not also link
the v0.3.0 `include/`: both define the same headers.
