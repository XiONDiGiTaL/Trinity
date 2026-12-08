# NXMod compatibility host

`nxmod_adapter.cpp` links into an NXP plugin DLL and exports `nxmod_init`. It lets the existing EmblemWeave, fefw-recomp and ObeliskChamber loaders run an NXP plugin without changing their API version.

It is the phase 0 bridge. It is not the final native host adapter.

## What it exposes

| Host capability | NXP interface |
| --- | --- |
| `log` | `NxpHostApi.log` |
| `add_panel`, `panel_visible` on API 4 or later | `nxp.ui` |
| `read_file`, `write_file` on API 3 or later | `nxp.settings` and `nxp.files` |
| `on_frame` | `nxp.frame` |
| loaded `Trinity.dll` / `libTrinity.so`, or native NxModApi v6 `get_interface` | `trinity.registry` |

On API 3 the plugin runs headless. It can still persist settings, read and write plugin-scoped files and use the frame hook. It must not pretend a panel exists.

## Host identity

The adapter derives `host_id` from the loaded module path. It recognises `emblemweave`, `fefw-recomp` and `obeliskchamber`, and falls back to `nxmod-compatible`.

A renamed executable can therefore be misidentified. A native adapter must pass the true identity. Plugins must use capabilities, not the path-derived name, for behaviour.

## Lifetime

The adapter keeps:

- `NxpHostApi` in static storage;
- plugin and host strings for the process lifetime;
- panel and frame bindings allocated with `new`.

The runtime never unloads a plugin DLL, so the bindings are bounded by process lifetime. This is a leak if reload is ever supported. Do not add reload without changing the lifetime model.

## Settings

Settings are stored in `.nxp-settings.ini` beside the plugin. Every `set_int` or `set_string` flushes immediately. The map is mutex-protected. See `docs/NXP.md` for the format.

## File scope

The adapter rejects absolute paths, drive paths, empty components, `.` and `..` before calling the host file API. It is accident prevention, not a security boundary.

## Build

The adapter is compiled into `trinity_core`, `nxp_demo`, the registry consumer example and `nxmod_adapter_test` by the root `CMakeLists.txt`. It needs the public host headers, not the host source:

The adapter's `nxmod_early` export is opt-in with `NXP_ENABLE_EARLY`. Define it only when the plugin's descriptor carries the appended `early` callback; a plugin with its own `nxmod_early` export must not enable it.

```text
../EmblemWeave/engine/fefw-recomp/runtime/include/nxrt/mod_api.h
../EmblemWeave/engine/fefw-recomp/recomp/include/nxrecomp/ctx.h
```

## Limits

- Host detection uses Win32 on Windows and `/proc/self/exe` on Linux; the native harness covers Linux loading, not a Linux game host.
- No native export path for `nxp_get_plugin`; that comes from the plugin source.
- No structured diagnostics.
- No exception guard around plugin callbacks.
- No unload.
- On ObeliskChamber API 5 the packaged table's `open_list` occupies the slot the other ports use for `add_panel`. The adapter's panel registration is runtime-observed there (`docs/evidence/obelisk-runtime.log`), but the slot was not probed member by member.
- Registry discovery is optional; a missing Trinity module returns `NULL`.
