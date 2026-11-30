# NXP ABI guide

NXP is the versioned C ABI at the center of Trinity. It lets one plugin source target EmblemWeave, fefw-recomp and ObeliskChamber without making the three hosts share a UI toolkit or a launcher.

NXP v1 is deliberately small. It covers host discovery, logging, a native panel, settings, plugin-scoped files and a frame callback. It does not expose game memory or gameplay hooks. Those remain host capabilities and a future optional interface.

The separate [`trinity.registry`](REGISTRY.md) service is the optional plugin-to-plugin interface registry. It is not another NXP host interface; plugins reach it through `host->get_interface(host, "trinity.registry", 1)` or the exported `trinity_get_interface` function.

## 1. Entry point

A plugin exports one function:

```c
const NxpPluginDesc* nxp_get_plugin(uint32_t host_abi_version);
```

The host calls it once during load, then checks:

- `desc != NULL`;
- `desc->abi_version == NXP_ABI_VERSION`;
- `desc->size >= NXP_PLUGIN_DESC_V1_SIZE`;
- `desc->init != NULL`.

Only then does the host call `desc->init(host)`.

If the module also exports `nxmod_early`, the legacy loader calls it immediately after load, before the first frame. The compatibility adapter can call the appended descriptor `early` callback from that path; see section 10.

A host that supports orderly shutdown calls `desc->shutdown()` once. A plugin must also tolerate process exit without shutdown. The current loader never unmaps a plugin DLL.

## 2. Descriptor

```c
typedef struct NxpPluginDesc {
    uint32_t abi_version;
    uint32_t size;
    const char* id;
    const char* name;
    const char* version;
    const char* description;
    int (*init)(const NxpHostApi* host);
    void (*shutdown)(void);
    /* Appended after the original v1 descriptor. May be NULL. */
    int (*early)(const NxpHostApi* host);
} NxpPluginDesc;
```

The strings are static and remain valid for the module's lifetime. `id` is a stable identifier such as `org.xion.trinity.core`, not a display name.

`NXP_PLUGIN_DESC_V1_SIZE` remains the original layout ending at `shutdown`. `NXP_PLUGIN_DESC_V1_EARLY_SIZE` includes the appended `early` member. A host must accept both sizes and must check `size >= NXP_PLUGIN_DESC_V1_EARLY_SIZE` before reading `early`. The original ABI version is unchanged; this is an append-only descriptor extension.

`early` runs after the module is loaded but before the game's file system and first frame. It may use logging, settings, files and `get_interface`; it should not add a panel or mutate game state. Returning nonzero declines the plugin, just as a nonzero `init` does.

## 3. Host table

```c
typedef struct NxpHostApi {
    uint32_t abi_version;
    uint32_t size;
    const char* host_id;
    const char* host_name;
    const char* host_version;
    const char* plugin_dir;
    uint32_t capabilities;
    NxpLogFn log;
    NxpGetInterfaceFn get_interface;
} NxpHostApi;
```

`host_id` values currently observed:

- `emblemweave`
- `fefw-recomp`
- `obelisk-chamber`

A compatible host may use another id. Plugins must use capabilities for behaviour, not the host name.

`plugin_dir` is the absolute directory the host loaded the module from. It is UTF-8. A plugin should use `nxp.files` for relative asset access rather than concatenate paths.

`get_interface` is authoritative. Capability bits are a cheap first look.

## 4. Interface lookup

```c
const void* nxp_get_interface(const NxpHostApi* host,
                              const char* name,
                              uint32_t version);
```

A host returns a table whose first two members are `size` and `version`, or `NULL`. Names are ASCII and case-sensitive. A request for a version the host does not implement returns `NULL`; the plugin must degrade.

Version 1 interfaces:

| Name | Table | Functions |
| --- | --- | --- |
| `nxp.ui` | `NxpUiApi` | `panel_add`, `panel_visible` |
| `nxp.settings` | `NxpSettingsApi` | `get_int`, `set_int`, `get_string`, `set_string`, `flush` |
| `nxp.files` | `NxpFileApi` | `read_file`, `write_file` |
| `nxp.frame` | `NxpFrameApi` | `on_frame` |
| `nxp.host` | `NxpHostInfoApi` | host id, name, version, ABI version and capabilities |
| `nxp.nxmod` | `NxModApi` (the host's exact table) | hooks, guest calls, memory, file edits and the v6 `get_interface` where present |
| `trinity.registry` | `TrinityRegistryApi` | `provide`, `lookup`, `withdraw`, `list`, `generation`, `result_text`, `check_name`, `withdraw_provider` |

`nxp.host` v1 is `NxpHostInfoApi`: `uint32_t size`, `uint32_t version`,
`uint32_t api_version`, `uint32_t abi_version`, then `host_id`, `host_name`,
`host_version` and a final `uint32_t capabilities`. `api_version` is the
underlying `NxModApi` version, `0` when the host has none. Its v1 size is
`NXP_HOST_INFO_API_V1_SIZE` (`offsetof(capabilities) + sizeof(uint32_t)`). The
pointers are host-owned and stay valid for the process lifetime.

`nxp.nxmod` v1 is the host's existing `NxModApi`, not a new table. Its first two
fields are `version` and `size` (the legacy order), so include
`nxrt/mod_api.h` before reading it. A v3-5 host has no `get_interface`; check
`size` before touching that appended member. A v6 host's lookup forwards to the
same registry as the root `get_interface`.

```c
const NxpHostInfoApi* hi = host->get_interface(host, NXP_INTERFACE_HOST, 1);
if (hi && hi->size >= NXP_HOST_INFO_API_V1_SIZE && hi->version == 1) {
    host->log(host, NXP_LOG_INFO, hi->host_name);
}

const NxModApi* legacy = host->get_interface(host, NXP_INTERFACE_NXMOD, 1);
if (legacy && legacy->size >= offsetof(NxModApi, free_mem) + sizeof(legacy->free_mem)) {
    /* hooks, call_guest, guest memory and edit_file are usable here. */
}
```

`trinity.registry` has its own public header, [`include/trinity/registry.h`](../include/trinity/registry.h), and its own guide, [`docs/REGISTRY.md`](REGISTRY.md). It is optional. The table begins with `size` and `version`; check both before use. `host->get_interface` returns `NULL` when Trinity is not loaded, when the caller asks for a newer major version, or when the adapter cannot resolve the module.

The UI canvas is `NxpUiCanvas`. It has 14 functions:

```text
text, text_disabled, text_colored, checkbox, slider_float, slider_int,
button, same_line, separator, begin_disabled, end_disabled, tree_node,
tree_pop, tooltip
```

The host owns the canvas for the duration of the callback. The plugin must close any `begin_disabled` or `tree_node` it opens. The EmblemWeave path already does this on the host side.

### Canvas version 2 (optional)

An appended canvas adds three host-rendered widgets without changing the v1
layout. Discover it from the canvas itself, never from the host name:

```c
const NxpUiCanvasV2* rich = nxp_ui_canvas_v2(ui);
if (rich) {
    rich->heading("Settings");
    rich->progress(0.5f, "Half");
    if (rich->selectable("Row", 1)) { /* the player picked Row */ }
}
```

```c
typedef struct NxpUiCanvasV2 {
    NxpUiCanvas base;
    void (*heading)(const char* text);
    int (*selectable)(const char* label, int selected);
    void (*progress)(float fraction, const char* overlay);
} NxpUiCanvasV2;

#define NXP_UI_CANVAS_V2_SIZE \
    (offsetof(NxpUiCanvasV2, progress) + sizeof(((NxpUiCanvasV2*)0)->progress))

static inline const NxpUiCanvasV2* nxp_ui_canvas_v2(const NxpUiCanvas* ui);
```

- `heading` draws a labelled section rule; `separator` remains the v1 form.
- `selectable` draws one selectable row, marks `selected` as `[x]`, and returns 1 when the player picks it. Labels stay UTF-8 and need the same `##suffix` uniqueness as other widgets.
- `progress` draws a disabled 0-100 bar with an overlay label; `fraction` is clamped to 0..1 and NaN shows as 0%.
- The capability bit is `NXP_CAP_UI_WIDGETS_V2`. `nxp_ui_canvas_v2()` is authoritative: an older host returns `NULL`.
- The v2 canvas is composed from the host's v1 primitives. It therefore works on every API 4-6 host the compatibility adapter supports, including hosts that know nothing about NXP v2.
- The canvas and its strings are host-owned and valid only during the panel callback. The plugin must not retain `rich` or a label pointer.
- This version deliberately does not advertise text input, images, tabs or tables. A legacy `NxModUi` host has no primitive for them, so a claim would be false. A native host may append a later canvas version; check `size` and `version`.
- v1 plugins ignore the appended members, and a v2 plugin falls back to its v1 path when the helper returns `NULL`.

## 5. Capabilities

| Bit | Meaning |
| --- | --- |
| `NXP_CAP_HOST_INFO` | Host identity is present |
| `NXP_CAP_LOG` | `log` is present |
| `NXP_CAP_UI_PANEL` | A panel can be added |
| `NXP_CAP_UI_WIDGETS` | The v1 canvas widgets are available |
| `NXP_CAP_SETTINGS` | Settings are available |
| `NXP_CAP_FILES` | Plugin-scoped files are available |
| `NXP_CAP_FRAME` | A frame callback is available |
| `NXP_CAP_REGISTRY` | The loaded Trinity module exposes a compatible registry |
| `NXP_CAP_NXMOD` | `nxp.nxmod` returns the host's underlying `NxModApi` table |
| `NXP_CAP_UI_WIDGETS_V2` | The panel canvas is at least `NxpUiCanvasV2` |

`NXP_CAP_REGISTRY` is advisory. `get_interface("trinity.registry", ...)` is authoritative; the module can be loaded after the capability table was built.

A bit may be broader than a particular table version. Always check the table size and the function pointer you need.

## 6. Thread contract

| Entry point | Thread |
| --- | --- |
| `nxp_get_plugin` | Any thread, called once during load |
| `init` / `shutdown` | Loader or game main thread |
| `nxp.ui` panel callback (v1 or v2) | Presenting thread while visible |
| `nxp.frame` callback | Game main thread once per presented frame |
| `nxp.settings` | Any thread; the adapter serializes access |
| `nxp.files` | Any thread; host-defined synchronization |
| `trinity.registry` | Any thread; internally locked, no provider callbacks |
| `nxp.host` | Any thread; the returned table is process-lifetime and immutable |
| `nxp.nxmod` | Follows the host `NxModApi` contract; `get_interface` any thread when version 6, allocation follows the host's allocator rules |

A panel callback must not block or mutate game state. Queue that work for `nxp.frame`. The panel thread may read and write plugin-local state.

## 7. Memory and ownership

- No C++ object, exception, RTTI type, `std::string`, allocator pointer or `FILE*` crosses the boundary.
- No allocation crosses the boundary unless an interface says so.
- The plugin frees memory it allocates with its own allocator.
- The host copies any plugin string it keeps.
- The plugin does not retain a temporary host string after the call.
- The host owns the UI canvas and host table for the documented lifetime.
- The compatibility adapter keeps the host table in static storage for the process lifetime. This fixes a real bug where a stack-local table left the panel with garbage host strings.
- A registry table is provider-owned, immutable after publication and process-lifetime. The registry never copies, interprets or frees it. See the registry guide for the withdrawal rules.
- `nxp.nxmod` is the exact `NxModApi` the host passed to `nxmod_init`, not a copy or a second wrapper. It is host-owned and valid for the process lifetime. Include `nxrt/mod_api.h` to read it, and check `version` and `size` before reading members. Its first two fields are version then size, the one bridged table with that existing layout.
- `nxp.nxmod`'s `get_interface` forwards to the underlying version 6 lookup. It is absent (the member is not in `size`) below version 6, and never invents a table. This is the same discovery model as the root `get_interface`, not a second namespace.

## 8. Settings

The compatibility adapter stores settings in `.nxp-settings.ini` inside the plugin directory. Keys are ASCII identifiers `[A-Za-z0-9_.-]`. Values are UTF-8 without embedded newlines.

The adapter serializes the map with a mutex. It flushes on every set in v1. A slider drag therefore causes more disk writes than necessary; debouncing is a known improvement, not a compatibility change.

A native adapter should use a stable per-plugin data directory rather than code-adjacent storage.

## 9. Files

`read_file` returns the whole file size, even when the buffer is smaller, or `-1`. A caller can pass `NULL` with capacity `0` to query the size.

`write_file` replaces the file and returns `1` on success.

The adapter resolves paths relative to `plugin_dir` and rejects:

- absolute paths;
- drive paths;
- `.` components;
- `..` components;
- empty path components.

This is accident prevention, not a security sandbox. A native DLL can call the platform file APIs directly.

## 10. Compatibility adapter

The adapter lives at `hosts/compat/nxmod_adapter.cpp`. It is linked into a plugin DLL and exports `nxmod_init`, which the existing runtimes already call.

It:

1. detects the host id from the module path;
2. builds `NxpHostApi` from `NxModApi`;
3. exposes only the interfaces the host actually has;
4. exports `nxp_get_plugin` from the plugin source;
5. keeps a static host table for the process lifetime;
6. forwards `trinity.registry` to a native `NxModApi` v6 `get_interface` when present, otherwise to the already-loaded Trinity module.
7. publishes `nxp.host` with the detected identity and the same capabilities as the root table.
8. publishes `nxp.nxmod` as the host table pointer itself; on version 6 its `get_interface` forwards to the host lookup.

On `NxModApi` v3 it exposes settings, files and frame, but no UI. On v4 and v5 it exposes `nxp.ui` through `add_panel` and `panel_visible`. Version 6 hosts get the registry forwarding path when their table has `get_interface`.

The adapter's `nxmod_early` export is opt-in with `NXP_ENABLE_EARLY`. Define it when building a plugin whose descriptor carries the appended `early` callback. This avoids a duplicate `nxmod_early` symbol in a plugin that already exports its own. Trinity Core and the registry consumer example define it; older plugins do not need to.

The path-derived host identity is not the only source of truth: `nxp.host` and the root `host_id` carry the same value from the adapter. A native host should fill both from its real identity. A plugin must still use capabilities and `get_interface` rather than branching on the host name.

The adapter does not unload. It installs an `atexit` shutdown hook.

`tests/compat_adapter_test.cpp` links the adapter and a probe plugin into one
executable and runs it with simulated API 3, 4, 5 and 6 tables. It checks that
v3 exposes settings, files and frame but no UI; that v4 and v5 expose the
panel; that v6 forwards a native registry table; that settings and files
round-trip through the host callbacks; that panel and frame callbacks cross
the trampolines; and that the registry is absent, not faked, without Trinity.
These are mapping tests, not a game runtime test.

The path-derived host id is a known limitation. A native adapter must pass the true identity. A future adapter could accept an injected host id or probe a host-provided interface.

## 11. Reference plugin

`plugins/trinity_core/trinity_plugin.cpp` implements:

- descriptor validation and host discovery;
- a native Trinity panel;
- two persisted settings;
- a frame heartbeat;
- the prefix catalog check;
- a plugin interface registry section showing generation, provider/name/version records and recent rejected registrations.

The panel is registered as **Trinity** under the host's Mods surface. On EmblemWeave it appears in F1 > Advanced > Mods.

## 12. Build

From the workspace root:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File Trinity/tools/build-windows.ps1
```

The build expects:

```text
../EmblemWeave/engine/fefw-recomp/runtime/include/nxrt/mod_api.h
../EmblemWeave/engine/fefw-recomp/recomp/include/nxrecomp/ctx.h
```

Pass `-DNXP_NXMOD_ROOT=<checkout>/engine/fefw-recomp` for a different layout.

Outputs:

```text
Trinity/build/Trinity.dll
Trinity/build/NxpDemo.dll
Trinity/build/TrinityRegistryProvider.dll
Trinity/build/TrinityRegistryConsumer.dll
Trinity/build/nxp_host_test.exe
Trinity/build/registry_test.exe
Trinity/build/registry_module_test.exe
```

On Linux the equivalent outputs are `build-linux/libTrinity.so`, `build-linux/libNxpDemo.so`, `build-linux/libTrinityRegistryProvider.so`, `build-linux/libTrinityRegistryConsumer.so`, `build-linux/nxp_host_test`, `build-linux/registry_test` and `build-linux/registry_module_test`; the same eight CTest cases pass on both platforms.

## 13. Installing for an EmblemWeave runtime test

```text
%APPDATA%\EmblemWeave\play\mods\TrinityCore\exefs\Trinity.dll
%APPDATA%\EmblemWeave\play\mods\TrinityCore\plugin.json
```

The runtime discovers mod folders under `[fs] mods`. A folder beginning with `_` or `-` is disabled. EmblemWeave builds that contain the bundle install this folder on first start; the manual path is for older launchers and development builds.

The installed EmblemWeave play executable from 15 November 2026 lacks `nxmod_init`. Use a development build that contains the code-mod loader.

## 14. What is not in v1

- Gameplay hooks, guest memory, `call_guest`, file edits through NXP itself (use `nxp.nxmod` when the host has API 6);
- canvas v2 text input, images, tabs, tables and dialogs (headings, selectable rows and progress bars are available);
- registry diagnostics through the public ABI (the panel uses an internal snapshot);
- dependency resolution or load ordering;
- in-process reload or unload;
- exception containment by the host;
- a Linux GUI game host (the Linux `.so` is loaded by the native harness, not a game);
- package signing or a registry;
- custom rendering.

These are roadmap items. A plugin that needs them is host-specific until an optional interface exists.

## 15. Rules for a native host adapter

1. Include `include/nxp/nxp.h` only.
2. Load the platform module and resolve `nxp_get_plugin`.
3. Validate the descriptor before calling `init`.
4. Build a host table with the true id, name, version and plugin directory.
5. Return only interfaces the host actually implements.
6. Check table sizes before reading newer members.
7. Drive panel and frame callbacks on the documented threads.
8. Close any UI group a plugin left open.
9. Contain exceptions at the boundary.
10. Keep `nxmod_init` working for legacy mods.
11. Do not bump a host API version merely to advertise NXP.
12. Forward `trinity.registry` to the loaded Trinity module if the host does not implement it natively; never create a second registry.
13. Record the exact host version and test result in `COMPATIBILITY.md`.
