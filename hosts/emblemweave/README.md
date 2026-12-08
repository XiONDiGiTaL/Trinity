# EmblemWeave host adapter

## Current state

The compatibility adapter loads in the EmblemWeave development runtime. The Trinity Core panel registers under the host's Mods surface. All three hosts have runtime load evidence. EmblemWeave is the only one where the host's panel surface has been drawn (the demo panel); Trinity Core's own panel is registration-only everywhere.

The development runtime reports `NXMOD_API_VERSION` 6 and registers `nxp.host`, `nxp.input`, `nxp.capture` and `nxp.render` in `nxmod::interfaces()`, so a plugin that discovers them through `get_interface` finds them on that host, not through the compatibility adapter. `nxp.host` is always present; `nxp.render` is host-owned and has no device state to bind; `nxp.input` and `nxp.capture` are described below.

- **`nxp.input`** — `hold` sets the runtime's own input ownership, and `Overlay::blocks_game()` (the single gate the play layer already asks before it hands pad, keyboard or mouse button input to the game) returns true while a hold is active. Play mode calls `release_all` when it stops, so a hold cannot outlive a game session. The optional `mouse_delta`, `pad` and `key_down` readers are published only when the runtime has the device state to answer them.
- **`nxp.capture`** — answered only while a renderer is bound: the interface writes the presented frame as PNG through the renderer's existing screenshot path, which now carries a request id and a `status` that moves pending → written or failed exactly once. A headless or launcher-only process has no renderer, so it returns `NULL` for the name; a plugin should ask again when play starts.
- **`game_language`** — the runtime knows the configured language, so a native adapter can fill `NxpHostInfoApi.game_language` with one of the `NXP_LANGUAGE_*` tags. The compatibility adapter cannot and reports `NULL`.

This is code state, not a gameplay claim: no run has yet held input or captured a frame during play with a plugin. The interfaces are in the current 0.1.47 runtime source but not in the installed 0.1.43 payload.

The installed `%APPDATA%\EmblemWeave\play\fefw.exe` from 15 November 2026 is older and lacks the code-mod loader. A release build must include the newer runtime before players can use plugins.

## Native adapter plan

The native adapter belongs in the EmblemWeave runtime, not in this repository. It should:

1. Load an NXP plugin by resolving `nxp_get_plugin`.
2. Fall back to `nxmod_init` for legacy mods.
3. Build `NxpHostApi` with:
   - `host_id = "emblemweave"`;
   - the real host name and version;
   - the plugin directory;
   - the true capability mask.
4. Implement `nxp.ui` over the existing panel registry and ImGui canvas.
5. Implement `nxp.settings` with a stable per-plugin data directory.
6. Implement `nxp.files` scoped to that directory.
7. Implement `nxp.frame` over the existing frame hook.
8. Report the runtime's real `NXMOD_API_VERSION` (6 in the development runtime, which is also where `get_interface` appears); do not claim a version the loaded runtime does not report.
9. Add loader tests for NXP-only, legacy-only and dual-entry plugins.
10. Record the exact runtime version and test level in `docs/COMPATIBILITY.md`.

## Launcher plan

The egui launcher draws Trinity as a folded section of its Mods page (`apps/emblemweave/src/pages/trinity.rs`), with no `Page::Trinity` and no navigation group; the host's tests assert both. See `hosts/launchers/emblemweave/README.md` for the contract.

The launcher must not load plugin DLLs. It reads the catalog and manifest only.

## Evidence

`docs/evidence/` contains the F1 menu, the demo panel and the runtime log. The Trinity Core headless load adds the plugin identity, panel registration and prefix check lines. A windowed capture of the Trinity panel is still useful and should be added when the UI navigation is automated.
