# Trinity architecture

## 1. Purpose

Trinity is the shared code-mod compatibility layer maintained for EmblemWeave, fefw-recomp and ObeliskChamber. It gives mods used across these three projects one source-level contract without forcing the hosts to share a UI toolkit, launcher technology or game runtime. It is not intended as a general-purpose integration framework for unrelated hosts.

The architecture has four rules:

1. The host keeps ownership of its process, UI, game state and update path.
2. A plugin declares what it needs and degrades when a host lacks a capability.
3. Existing `NxModApi` mods keep working during the transition.
4. Every compatibility claim names the level that was actually verified.

## 2. Layers

```text
Plugin package
  plugin.json             metadata, ABI range, host list, entry point
  Trinity.dll / libTrinity.so   code
  assets/                 optional plugin-owned data
        |
        | native module load
        v
Host runtime
  native NXP adapter      or   NXMod compatibility adapter
        |
        | NxpHostApi + optional interface tables
        v
Plugin
  init / shutdown
  nxp.ui / nxp.settings / nxp.files / nxp.frame / nxp.notice
  nxp.input / nxp.capture / nxp.render / nxp.graphics
        |
        | separate process, files only
        v
Launcher
  scan / validate / install / enable / disable / explain
  optionally composes assets through trinity-modweave
```

The launcher never loads plugin code. The runtime never trusts the launcher's manifest as an ABI proof. The manifest describes a package; the loaded descriptor proves what the module exports.

## 3. Public ABI

The public headers are `include/nxp/nxp.h` for the host ABI and `include/trinity/registry.h` for the optional plugin-to-plugin registry. `include/trinity/registry_client.h` declares the discovery helper; it is not a second registry.

A plugin exports:

```c
const NxpPluginDesc* nxp_get_plugin(uint32_t host_abi_version);
```

The descriptor carries:

- NXP ABI version and descriptor size;
- stable plugin id, name and version;
- a short description;
- `init` and `shutdown`.

The host validates the ABI version, the descriptor size and the init pointer before calling `init`. A descriptor that fails validation is not partially trusted.

The host root table carries:

- ABI version and size;
- `host_id`, `host_name`, `host_version`;
- `plugin_dir`;
- capability bits;
- a logging function;
- `get_interface`.

Optional interfaces are discovered with:

```c
const void* nxp_get_interface(const NxpHostApi* host, const char* name, uint32_t version);
```

A host returns the requested version or a compatible later version, or `NULL`. A missing interface is not an initialization failure.

## 4. Versioning rules

- Every cross-boundary table starts with `size` and `version`.
- Members are appended only. Reordering or removing a member is a breaking change.
- A caller that reads a member added after its target version must check `size` first.
- A breaking UI change gets a new interface name or major version, not a silent v1 change.
- `NXP_ABI_VERSION` changes only for a breaking change to the root contract.
- `NXMOD_API_VERSION` is not changed merely to advertise NXP.
- Existing `nxmod_init` mods remain loadable.
- The adapter is compiled against the current EmblemWeave NxModApi 7 headers so it can recognize the newest appended member. This is a build-time dependency, not a runtime requirement for every host. At runtime it checks the reported version and declared table size before reading appended members, preserving compatibility with API 3, 4, 5, 6 and 7 tables. fefw-recomp and ObeliskChamber may remain on API 6.

The current interfaces are all version 1:

| Interface | Functions |
| --- | --- |
| `nxp.ui` | `panel_add`, `panel_visible` |
| `nxp.settings` | integer and string get/set, flush |
| `nxp.files` | scoped read and write |
| `nxp.frame` | one per-presented-frame callback |
| `nxp.host` | host identity, ABI version and capabilities |
| `nxp.nxmod` | the host's exact `NxModApi` table (version-then-size), not a wrapper |
| `nxp.input` | `hold`, `release` and the optional `mouse_delta`, `pad`, `key_down` readers; one exclusive holder per process |
| `nxp.capture` | `request_png` and `status`: an asynchronous write of the presented frame, pending then written or failed |
| `nxp.render` | `capabilities`, `frame_info`, `set_grade`, `clear_grade`: host-owned effects, no GPU handle crosses the boundary |
| `nxp.graphics` | `capabilities`, `info`, `stats`: read-only state and frame timing; no GPU handle crosses the boundary |
| `nxp.notice` | `post`: host-rendered, thread-safe player notices with host-owned queue, expiration and log fallback |
| `trinity.registry` | provider-owned interface publication, lookup, enumeration, withdrawal and diagnostics |

## 5. Lifecycle

```text
loader finds module
  -> resolve nxp_get_plugin
  -> validate descriptor
  -> optional nxmod_early (compatibility adapter, opt-in)
  -> build host table
  -> registry is available as soon as Trinity.dll / libTrinity.so is loaded
  -> plugin init(host)
       -> discover interfaces
       -> load settings
       -> register panel / frame callback
  -> host runs
       -> panel callbacks on the presenting thread while visible
       -> frame callbacks on the game main thread
  -> host calls shutdown once on orderly teardown (the adapter also exports
     optional nxmod_shutdown for play-mode stop, which joins workers and clears
     retained interface pointers)
  -> process exit is also tolerated
```

The current host path does not unload modules. An update applies on restart. The compatibility adapter uses process-lifetime allocations for panel and frame bindings; that is bounded only because there is no reload.

A plugin that returns an error from `init` is not considered loaded. The host logs the result and must not call `shutdown` for a failed init.

## 6. Threading and memory

| Entry point | Thread |
| --- | --- |
| `nxp_get_plugin` | Any thread; called once during load |
| `init` / `shutdown` | Loader or game main thread |
| `nxp.ui` panel callback | Presenting thread while the panel is visible |
| `nxp.frame` callback | Game main thread once per presented frame |
| `nxp.settings` | Any thread; the host serializes access |
| `nxp.files` | Any thread; host-defined synchronization |
| `nxp.host` | Any thread; immutable process-lifetime table |
| `nxp.nxmod` | Any thread for lookup and mapped checks; allocation follows the underlying host |
| `nxp.notice` | Any thread; the host copies/sanitises UTF-8 before returning and renders on its presenting thread |
| `trinity.registry` | Any thread; mutex-protected, no provider callbacks while locked |

Rules:

- No C++ object, exception, RTTI type, `std::string`, allocator pointer or `FILE*` crosses the C boundary.
- The plugin owns memory it allocates and frees it with its own allocator.
- The host copies any plugin string it keeps.
- The plugin does not retain a host temporary after the call that supplied it.
- The host owns the UI canvas for the duration of a panel callback.
- A panel callback must not block, call guest functions or mutate game state. Queue that work for `nxp.frame`.
- A plugin must not throw across the boundary. A native host should still guard callbacks where the platform allows it.

## 7. UI model

NXP v1 uses an immediate-mode canvas. The plugin calls widgets in order; the host draws them with its own fonts, spacing, colours, focus order and controller navigation. This maps directly onto the existing `NxModUi` v4 path and is the smallest honest bridge.

The host owns:

- panel placement and visibility;
- type, palette, spacing and scaling;
- keyboard, mouse and controller navigation;
- clipping and safe areas;
- notification style;
- accessibility behaviour.

The plugin owns:

- content and ordering;
- stable widget IDs using the host's documented suffix convention;
- values and validation;
- localization of its own strings.

Player notices are a separate host-owned surface. A plugin calls `nxp.notice`
with a severity and UTF-8 text; the host owns the card, placement, animation,
expiry, duplicate handling, queue limits and shutdown. The compatibility adapter
forwards to NxModApi 7 `notice` (preserving the per-mod `api` pointer for owner
attribution) or to a validated native `nxp.notice` table, and adds no second
queue. If a host has neither, the capability bit stays clear, the lookup returns
`NULL`, and the plugin falls back to logging. EmblemWeave API 7 source provides
the callback, native table, bounded queue and overlay. A native Linux EmblemWeave
API 7 window copy rendered Trinity demo cards on the title screen on 21 December
2026, and an API 6 host-surface copy logged the fallback; ObeliskChamber and
fefw-recomp still need a native runtime implementation before installing Trinity
can enable notices there (COMPATIBILITY.md section 2f).

NXP v1 is not the final UI. It has no tabs, tables, text inputs, dropdowns, dialogs or custom rendering. Headings, selectable rows and progress bars were considered for a canvas v2, but they are compositions of `separator`, `button` and a disabled `slider_float`, so an ABI version would only gate behavior every v1 host already supports. The canvas stays at version 1 until a host provides real text-input or image primitives that need a richer table. `docs/NXP.md` has the composition recipes.

## 8. Settings and files

The compatibility adapter implements settings over a per-plugin `.nxp-settings.ini` in the plugin directory. Keys are ASCII identifiers. The settings map is mutex-protected. Each set currently flushes immediately; a future version should debounce slider-backed writes.

The file interface is scoped to `plugin_dir` by the adapter. It rejects absolute paths, drive paths, `.` components and `..` components. This prevents accidental path escapes through the interface, but it is not a security boundary: a native DLL can call the platform file APIs directly.

A future native adapter should provide a stable per-plugin data directory rather than storing user data next to executable code.

## 9. Launcher and runtime separation

The launcher:

- reads `plugin.json`;
- validates identity, version, ABI range, host list, entry path and dependencies;
- displays compatibility and errors;
- installs with traversal protection and hash verification;
- enables or disables by folder convention;
- preserves settings across updates;
- never loads a plugin DLL.

The runtime:

- loads the module with platform-specific flags;
- validates the NXP descriptor;
- builds the real host table;
- enforces thread and path rules;
- reports structured errors where available.

The `_` and `-` folder prefixes already disable a mod in the shared runtime lineage. The launcher should use that convention rather than inventing a second enabled flag.

## 10. Plugin interface registry

The runtime owns one `trinity.registry` service, implemented in
`src/registry.cpp` and linked only into `Trinity.dll` / `libTrinity.so`.
Plugins never copy its storage. They reach the same instance through either
`host->get_interface(host, "trinity.registry", 1)` or the exported
`trinity_get_interface` symbol. The client in `src/registry_client.cpp` locates
the already-loaded module (`Trinity.dll`, or `libTrinity.so` with
`RTLD_NOLOAD` plus a `dl_iterate_phdr` fallback) and never loads a second copy.

A registration consists of a provider identity, a fully qualified interface
name, an interface version and a provider-owned table pointer. A provider is
exactly two canonical segments (`owner.project`); an interface adds at least
one local segment. First registration of a name wins. An identical repeated
registration is idempotent; any other collision is rejected. Lookup uses a
minimum compatible version. Enumeration supports a caller capacity and stride
and returns the total active count. Withdrawal is owner-only and does not
invalidate table pointers or registry-owned strings already handed out.

All registry calls are thread-safe. The registry lock is never held while
calling a host log callback, and the registry never calls into a provider. The
provider table must be immutable and process-lifetime because the runtime does
not unload modules. There is no lease or reference-count mechanism yet; a
future hot-unload design needs one. See [`REGISTRY.md`](REGISTRY.md) for the
ABI, result codes, pointer lifetime, early-order limits and examples.

The compatibility adapter forwards `trinity.registry` to a native
`NxModApi` v6 `get_interface` if present, then to the loaded Trinity module. It
sets the advisory `NXP_CAP_REGISTRY` bit. Its `nxmod_early` export is opt-in
with `NXP_ENABLE_EARLY` so an existing plugin's own early export is not
shadowed.

## 11. Prefixes

Canonical names use a dotted, lowercase namespace. The first segment is the owner.

- `trinity.` is portable shared functionality.
- `nxp.` is the compatibility ABI.
- `emblemweave.`, `fefw-recomp.` and `obeliskchamber.` are host-owned.
- Short aliases are accepted as input but not written as canonical names.
- Reserved names such as `core`, `ui`, `settings`, `files` and `frame` cannot be claimed as a first segment by a plugin.

This follows the lookup shape proposed in fefw-recomp issue #165 while keeping NXP's host lookup separate from `NxModApi.get_interface`. The static catalog and the runtime third-party provider policy are related but not identical; see `PREFIXES.md` section 4a.

## 12. Cross-platform

The ABI is C and the public header uses only fixed-width integers, size types and function pointers. That removes C++ name mangling and object layout, but not every binary risk.

Windows:

- `LoadLibraryExW` with a restricted search path;
- `GetProcAddress` for `nxp_get_plugin`;
- UTF-8 at the boundary and UTF-16 for Win32 calls;
- one binary per architecture.

Linux:

- `dlopen` with `RTLD_NOW | RTLD_LOCAL`;
- `dlsym`;
- `-fvisibility=hidden` plus explicit default visibility for the entry point;
- one `.so` per architecture;
- path and case behaviour tested on the target runtime.

Unresolved risks:

- structure packing and alignment;
- floating-point ABI differences;
- exception handling across the boundary;
- sanitizer or control-flow instrumentation;
- CRT and allocator differences;
- ARM64 support;
- host and plugin built against different copies of the header.

Linux x64 is built as `libTrinity.so` and loaded by the native `dlopen` harness and by EmblemWeave's native Linux runtime (which loads ELF `.so` code mods and prefers them over `.dll` in multi-platform packages). `trinity-compat` inspects PE/ELF modules without executing them, and `ports/` holds real Linux source ports built against the POSIX Win32 shim. See [`LINUX-CODE-MODS.md`](LINUX-CODE-MODS.md). No single-binary-for-everything claim is made, and Linux gameplay with ported mods has not been verified here.

## 13. Security model

A native plugin runs with the host's full rights. The file sandbox and manifest checks reduce accidents; they do not contain malicious code. The ecosystem must treat native plugins as trusted software.

The launcher should still:

- reject absolute paths, `..`, symlinks and zip-slip entries;
- verify package hashes;
- stage an install before replacing a working version;
- preserve user settings on upgrade;
- show the exact incompatibility reason;
- link to runtime diagnostics.

Code signing, a reviewed registry and automatic revocation are future work.

## 14. Component map

| Component | Location | Status |
| --- | --- | --- |
| Public ABI | `include/nxp/nxp.h` | v1 implemented |
| Registry ABI | `include/trinity/registry.h` | v1 implemented |
| Registry service | `src/registry.cpp` | Implemented; process-wide singleton in the runtime module |
| Registry discovery client | `src/registry_client.cpp` | Implemented; no module loading |
| Compatibility host | `hosts/compat/nxmod_adapter.cpp` | Implemented; size-safe API 3–7 mapping, validated native notice forwarding, `nxmod_shutdown`; loaded in EmblemWeave, fefw-recomp 0.2.13 and ObeliskChamber 0.3.2 historically |
| Player notices | `include/nxp/nxp.h` (`NxpNoticeApi`), adapter notice forwarding, `examples/notice_demo/` | NXP v1 optional interface, host-owned queue/rendering and log fallback; fake-host harnesses plus native Linux EmblemWeave API 7 title-screen visual run and API 6 host-surface fallback (COMPATIBILITY.md section 2f) |
| Registry examples | `examples/registry_provider/`, `examples/registry_consumer/` | Separate native modules; cross-module test |
| Registry tests | `tests/registry_test.cpp`, `tests/registry_module_test.cpp` | State machine and separate-module harness |
| Reference plugin | `plugins/trinity_core/` | Implemented; build and reload after migration |
| Minimal example | `examples/hello_panel/` | Implemented |
| Host harness | `tests/nxp_host_test.cpp` | Implemented |
| Linux x64 binary | `build-linux/libTrinity.so` | Built; ELF and export checks plus the native harness pass |
| Manifest validator | `tools/validate_plugin.py` | Implemented |
| ModWeave contract | `include/trinity/modweave.h` | v1 implemented |
| ModWeave engine | `src/modweave/` (static library `trinity_modweave`) | Implemented; composed from a host or the CLI |
| ModWeave CLI | `tools/modweave/main.cpp` | Implemented; EmblemWeave's launcher invokes `trinity-modweave compose` |
| Host input ownership | `hosts/input/` | Implemented; tested by `host_input_ownership` |
| Host capture queue | `hosts/capture/` | Implemented; tested by `host_capture_requests` |
| Input and capture example | `examples/nxp_input_test/` | Implemented; the host harness drives hold, capture and release |
| Installer and packager | `tools/install_trinity.py`, `tools/package_release.py` | Implemented |
| Prefix core | `shared/prefix-core.mjs` | Implemented |
| Catalog | `shared/catalog.json` | Source of truth for launcher listings |
| Launcher surface | `ui/` | Shared content and styling hooks |
| Native EmblemWeave page | Host checkout | Not implemented here |
| Native NXP adapters | Host checkouts | Not implemented |
| Gameplay interface | None | Not designed |

## 15. Decisions still open

1. Whether a native host exposes NXP through `NxpHostApi` directly or through `NxModApi.get_interface` underneath.
2. The final neutral name for ObeliskChamber's list-screen interface.
3. Whether `plugin.json` is accepted as the common launcher manifest alongside host-specific metadata.
4. The support window for `nxmod_init` after native NXP adoption.
5. The ownership and shape of a future gameplay interface.
6. ARM64 Linux support and its toolchain.
7. Whether package signing is required before a public registry exists.

## 16. ModWeave: host-side asset composition

ModWeave is a second, independent contract in this repository. It does not run inside the game and a plugin never
sees it: a launcher calls it when several switched-on mods edit the same game asset.

| Boundary | Owner |
| --- | --- |
| Discovery, orchestration, rebuilds, presentation | The host |
| Asset identity, adapters, change representation, comparison, conflicts, determinism, provenance | Trinity |

An asset is identified by canonical game path, the SHA-256 of the baseline bytes, the game id and the adapter
name/version/format, so two files with the same name are never assumed equal. Adapters are the only format-aware
component; `fixed-record` is manifest-driven and `byte-region` is a byte-level fallback that must be allowed
explicitly. The engine diffs every mod against the same baseline, groups changes by `record/field`, refuses
`overlapping-field` writes, applies through the adapter, validates, then hashes. Mods are canonically ordered and
writes sorted by offset, so the same inputs produce the same bytes and the same fingerprint; the cache stores output
under that fingerprint and verifies the stored hash on load. It links as the static library `trinity_modweave` and
runs as `trinity-modweave compose`.

See [`MODWEAVE.md`](MODWEAVE.md) for the conflict classes, resolution options and the measured
Firebird's Weave / Weapon Durability case.
