<p align="center">
  <img src="assets/brand/trinity.png" alt="Trinity" width="360">
</p>

# Trinity

**A shared code-mod contract for three independent *Fire Emblem: Fortune's Weave* projects.**

Trinity is a native plugin framework. It gives compatible code mods one versioned C ABI instead of a separate build per
launcher, and it gives host projects one place to load, sandbox and draw those mods. It also ships a format-independent
asset-composition engine, ModWeave, that hosts can call when two mods edit the same game file.

Trinity is not a launcher, a mod manager, a game runtime or a fork of any host project. Each host keeps its own shell,
input model, settings, release path and identity.

| Project | Role |
| --- | --- |
| [EmblemWeave](https://github.com/XiONDiGiTaL/EmblemWeave) | egui/Rust launcher plus the Windows game runtime that loads and draws code mods |
| [fefw-recomp](https://github.com/metrist38/fefw-recomp) | Tauri/Vite launcher and its recompiled game runtime |
| [ObeliskChamber](https://github.com/xinthefreefallxai/ObeliskChamber) | Tauri/Vite launcher and its recompiled game runtime |

Trinity is maintained in this repository. The three hosts remain their own work.

## Table of contents

- [Project status](#project-status)
- [What Trinity provides](#what-trinity-provides)
- [Architecture](#architecture)
- [NXP interfaces](#nxp-interfaces)
- [Plugin-to-plugin registry](#plugin-to-plugin-registry)
- [ModWeave](#modweave)
- [Host services](#host-services)
- [Supported hosts](#supported-hosts)
- [Platforms](#platforms)
- [Installation](#installation)
- [Building from source](#building-from-source)
- [Testing](#testing)
- [Using Trinity in a plugin](#using-trinity-in-a-plugin)
- [Configuration](#configuration)
- [Troubleshooting](#troubleshooting)
- [Known limitations](#known-limitations)
- [Project structure](#project-structure)
- [Documentation](#documentation)
- [Contributing](#contributing)
- [Credits](#credits)
- [License](#license)

## Project status

Latest published release: **0.3.0** (its binaries predate the notice implementation). Current source version:
**0.4.0**, release-ready but not yet tagged or published. The public ABI is **NXP v1**, `trinity.registry` is
version 1, the ModWeave contract is `kApiVersion` 1, and the compatibility adapter supports `NxModApi` tables 3, 4,
5, 6 and 7, including the size-safe NxModApi 7 `notice` callback and the optional `nxp.notice` interface.

Support is claimed only at the level that was actually observed:

| Level | Meaning |
| --- | --- |
| Compiled | The target builds and links. |
| Loaded | A host runtime loaded the module and `init` returned success. |
| Rendered | A panel was drawn in a host window. |
| Played | A mod changed something during gameplay. |

A build is not a load, a load is not a render, and a render is not gameplay. The authoritative record, with the exact
tested host versions and the evidence for each row, is [docs/COMPATIBILITY.md](docs/COMPATIBILITY.md). Anything older in
this repository is history, not a status claim.

## What Trinity provides

| Capability | Detail |
| --- | --- |
| One plugin contract | A C ABI (`include/nxp/nxp.h`) with a single discovery entry point, `nxp_get_plugin`, and optional interface tables discovered by name and version. |
| Existing mods keep working | The compatibility adapter (`hosts/compat/nxmod_adapter.cpp`) maps `NxModApi` 3–6 onto NXP and forwards NxModApi 7 notices, so an existing `nxmod_init` mod loads beside NXP plugins without a host API change. |
| Host-owned user interface | A plugin supplies content and ordering; the host owns fonts, colours, spacing, clipping, keyboard, mouse and controller navigation. |
| Shared services | Persisted per-plugin settings, plugin-scoped files, a per-frame callback, host-rendered player notices with log fallback, input lending, asynchronous frame capture and host-owned render effects. |
| Plugin-to-plugin registry | `trinity.registry`: process-wide, provider-owned, versioned tables so independent mods can publish and consume interfaces without linking to each other. |
| ModWeave | Composition of several mods' edits to one game asset, with conflict classes, determinism, a cache and provenance; usable as a static library or the `trinity-modweave` CLI. |
| Prefix policy | Canonical `<owner>.<project>` names; `trinity.` and `nxp.` are reserved, and host prefixes stay protected. |
| Prebuilt releases | Windows x64 `Trinity.dll` and Linux x64 `libTrinity.so` plus the notice example plugin, packaged with `SHA256SUMS` and `release.json`; consuming the binaries needs no compiler. |
| Evidence-based support | Every claim names the level reached and the host version it was reached on. |

## Architecture

```text
Launcher process                         Game runtime process
  scan / validate / install                loader finds the module
  enable / disable / explain                 -> resolve nxp_get_plugin
  read plugin.json, never load code          -> validate descriptor (ABI, size)
  optionally call trinity-modweave           -> optional nxmod_early (adapter)
        |                                    -> build NxpHostApi + interfaces
        | files only                         -> registry exists once loaded
        v                                    -> plugin init(host)
   data/play/mods/ or mods/                     -> panel / frame / settings
        ------------------------------------->        |
                                                     v
                                             host draws the panel in its
                                             own UI over the game
```

Four rules shape the design:

1. The host owns its process, UI, game state and update path.
2. A plugin declares what it needs and degrades when a host lacks an interface.
3. Existing `NxModApi` mods keep working through the compatibility adapter.
4. Every compatibility claim names the level verified, not the level hoped for.

The launcher never loads plugin code. The runtime never treats a launcher manifest as proof of an ABI. Modules are not
unloaded: an update takes effect on restart, and that is why the adapter's bindings and registry tables can be
process-lifetime. Details, threading rules and the versioning policy are in
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## NXP interfaces

All interfaces are version 1 and every table starts with `size` and `version`. A host returns the requested version, a
compatible later one, or `NULL`; a missing optional interface is not an initialization failure. A plugin must check the
capability bits, the table size and each function pointer it uses.

| Interface | Purpose | Availability |
| --- | --- | --- |
| `nxp.ui` | Add a panel, query whether it is visible, draw through the v1 canvas | Hosts with a panel slot (`NxModApi` 4+) |
| `nxp.settings` | Integer and string get/set, flush | Compatibility adapter and native adapters |
| `nxp.files` | Read and write files inside the plugin directory | Compatibility adapter and native adapters |
| `nxp.frame` | One callback per presented frame | Compatibility adapter and native adapters |
| `nxp.host` | Host identity, ABI version, capabilities, log, game language | Every host |
| `nxp.nxmod` | The host's exact `NxModApi` table, not a wrapper | Hosts that expose `get_interface` |
| `nxp.notice` | Host-rendered, thread-safe player notices with info/warn/error/debug/success levels and host-owned queueing | Only when the host implements NxModApi 7 `notice` or a validated native `nxp.notice` table; otherwise absent and plugins fall back to `log` |
| `nxp.input` | Lend controller/keyboard/mouse input to one plugin at a time | Hosts that implement input ownership |
| `nxp.capture` | Queue a PNG capture of the presented frame and poll its status | Hosts with a bound renderer |
| `nxp.render` | Host-owned frame effects: a colour grade and picture controls | Hosts that advertise render capability |
| `trinity.registry` | Publish, look up, enumerate and withdraw versioned tables | Whenever the Trinity module is loaded |

The interface reference with signatures, ordering rules and examples is [docs/NXP.md](docs/NXP.md). `nxp.input`,
`nxp.capture` and `nxp.render` are documented there and in [docs/RENDERING.md](docs/RENDERING.md).

### Exported version and ABI metadata

Hosts that load the module directly can read its release version separately from its NXP ABI through the appended C
interface in `include/trinity/version.h`: `trinity_version_string()` returns the human-readable release (for example
`0.4.0`), `trinity_abi_version()` returns the highest supported NXP ABI (`1`), `trinity_version_info()` returns a static
table with the size, ABI range, numeric version and release string, and `trinity_version_marker()` returns the embedded
ASCII marker `TRINITY_CORE:version=<release>;abi=<n>;`. Existing exports and table layouts are unchanged, so older
hosts and plugins keep working. The marker lets a launcher or packager verify a binary's release version and ABI without
executing it; release version and ABI are distinct values.

## Plugin-to-plugin registry

`trinity.registry` is one process-wide service owned by the loaded `Trinity.dll` / `libTrinity.so`. No plugin embeds a
second table. Reach it through `host->get_interface(host, "trinity.registry", 1)` or the exported
`trinity_get_interface`; the client in `src/registry_client.cpp` finds the already-loaded module and never loads a second
copy.

First registration of a name wins; an identical repeat is idempotent and any other collision is rejected. Lookup takes a
minimum compatible version, enumeration supports capacity and stride, withdrawal is owner-only, and returned table
pointers and registry strings stay valid for the process lifetime. Registration is possible from `nxmod_early` only when
Trinity is already loaded, which depends on folder order; otherwise the provider retries at `nxmod_init`.

Full ABI, result codes and complete C examples: [docs/REGISTRY.md](docs/REGISTRY.md).

## ModWeave

ModWeave composes several mods' independent edits to one game asset, refuses when they are not independent, and records
what it did. A host owns discovery, orchestration and presentation; Trinity owns asset identity, adapters, change
representation, three-way comparison, conflicts, determinism and provenance.

| Piece | Location |
| --- | --- |
| Public contract | `include/trinity/modweave.h` |
| Engine and adapters | `src/modweave/engine.cpp`, `src/modweave/adapters.cpp` |
| Static library | `trinity_modweave` |
| Host front end | `trinity-modweave compose …` (`tools/modweave/main.cpp`) |
| Test | `tests/modweave_test.cpp` (`ctest -R modweave`) |

An asset is identified by canonical game path, the SHA-256 of the baseline bytes, the game id and the adapter
name/version/format, so two files with the same name are never assumed equal. Two adapters ship: `fixed-record` (a
manifest-driven table of fixed-size records with declared fields and an optional key) and `byte-region` (maximal runs of
differing bytes, refused unless binary regions are explicitly allowed). Conflicts are classified as `compatible`,
`identical`, `overlapping-field`, `structural`, `different-base`, `missing-baseline`, `unsupported-format`,
`invalid-modification` or `ambiguous`; everything except the first two blocks composition until resolved. Output is
deterministic: mods are canonically ordered, writes are sorted by offset, and the fingerprint covers every input that
changes the result. The cache writes `<fingerprint>.bin` and `.json` through a temporary file and rename, and verifies the
stored output hash on load.

EmblemWeave's launcher invokes the CLI instead of linking C++, which keeps the engine in Trinity. The measured
Firebird's Weave / Weapon Durability case and the exact refusal text are in [docs/MODWEAVE.md](docs/MODWEAVE.md).

## Host services

Not every host-side rule belongs in an interface table. Two small services are reusable as plain C++:

| Service | Location | Responsibility |
| --- | --- | --- |
| Input ownership | `hosts/input/input_owner.{h,cpp}` | One exclusive holder at a time, idempotent hold, owner-only release, release on shutdown or failed init. |
| Capture requests | `hosts/capture/capture_queue.{h,cpp}` | Queue a PNG request, hand it a stable id, move it pending → written/failed exactly once, remember recent requests. |

They back `nxp.input` and `nxp.capture` in a host and are tested directly (`host_input_ownership`,
`host_capture_requests`) without needing a game.

## Supported hosts

| Host | Launcher | Code-mod API (source / tested runtime) | Native player notices | Trinity integration |
| --- | --- | --- | --- | --- |
| EmblemWeave | Native egui / Rust | `NxModApi` 7 in `v0.1.48-beta.1` and current source; API 6 in the 0.3.0 runtime run and API 6 host-surface copy; API 4 in 0.2.0 runs | API 7 `notice` callback and native `nxp.notice`; 21 December 2026 live native Linux window copy rendered ERROR, WARNING, INFO and SUCCESS demo cards on the title screen, while an API 6 host-surface copy logged the fallback and drew no card | Native Trinity page; compatibility adapter; NXP panel registered and live API 7/API 6 adaptation observed in window copies; notice calls forward to the per-mod callback on API 7 and fall back to logs on API 6 |
| fefw-recomp | Tauri 2 / Vite | `NxModApi` 6 in `v0.7.0-beta.1` and master; API 3 in the 0.2.13 runtime run | None exposed; only the `nxp.nxmod` lookup resolver | Host-styled Tauri page adapter; Trinity Core loaded headless on 0.2.13; `nxp.notice` is absent and plugins log a fallback until the host adds native notice support |
| ObeliskChamber | Tauri 2 / Vite | `NxModApi` 6 in `v0.5.0` and master; API 5 in the 0.3.2 runtime run | None exposed; only `obeliskchamber.list` and the `nxp.nxmod` lookup resolver | Panel-styled Tauri page adapter; Trinity Core panel registered headless on 0.3.2; `nxp.notice` is absent and plugins log a fallback until the host adds native notice support |

The launcher surface presents the catalog and prefix registry; the runtime module provides the interfaces and draws the
panel. Status per host, with the evidence and the limits of each run, is [docs/COMPATIBILITY.md](docs/COMPATIBILITY.md).
Captures of the launcher surface are in [docs/evidence/](docs/evidence/).

## Platforms

| Platform | Artifact | Architecture | Runtime dependencies | Level reached |
| --- | --- | --- | --- | --- |
| Windows | `Trinity.dll` | PE32+ x86-64 | No third-party libraries; the x64 Microsoft C/C++ runtime (a bare system may need the VC++ Redistributable) | 0.3.0 loaded and initialized by EmblemWeave's installed runtime (API 6) and by all three prepared test hosts (0.2.0); 0.4.0 builds and passes 26/26 tests on Windows x64 in the release workflow (21 December 2026; 33/33 on Linux x64) |
| Linux | `libTrinity.so` | ELF64 x86-64 | The standard `libstdc++`, `libgcc_s` and `libc` | Built; exports checked; loaded by the native `dlopen` harness and tested with notice forwarding, concurrency, fallback and shutdown; ELF `.so` mods load in the native EmblemWeave runtime |

The two artifacts are different binary formats; renaming one does not produce the other. Windows DLLs are not executed
by the native Linux runtime: Trinity inspects them with `trinity-compat` and provides Linux source ports built against
its POSIX Win32 shim ([`docs/LINUX-CODE-MODS.md`](docs/LINUX-CODE-MODS.md)). EmblemWeave's native Linux runtime loads
ELF `.so` code mods; eight real mods were compiled, loaded and entered with a synthetic host, but Linux gameplay with
ported mods has not been verified. Steam Deck and Proton are untested here.

## Installation

End users do not need a compiler, CMake, an SDK or Visual Studio. The latest published archives are
[Trinity 0.3.0](https://github.com/XiONDiGiTaL/Trinity/releases/tag/v0.3.0); its binaries predate the notice
implementation. The next release-ready 0.4.0 build is produced by the release workflow (not published yet) and adds
the notice adapter and example plugin:

| Platform | Asset | Payload |
| --- | --- | --- |
| Windows x64 | `Trinity-v<version>-windows-x64.zip` | `TrinityCore/exefs/Trinity.dll`, `TrinityCore/examples/notice_demo/NxpNoticeDemo.dll`, `TrinityCore/plugin.json`, NXP and registry headers/docs |
| Linux x64 | `Trinity-v<version>-linux-x64.tar.gz` | `TrinityCore/lib/libTrinity.so`, `TrinityCore/examples/notice_demo/libNxpNoticeDemo.so`, `TrinityCore/plugin.json`, NXP and registry headers/docs |

`SHA256SUMS` and `release.json` sit beside the archives; verify before extracting. For 0.4.0 `release.json` also
records the NxModApi version, notice interface metadata and both components.

For fefw-recomp and ObeliskChamber the dependency-free installer writes only `<host>/mods/TrinityCore`:

```powershell
python tools/install_trinity.py --host-dir "C:\path\to\fefw-recomp" --version 0.4.0
python tools/install_trinity.py --host-dir "C:\path\to\ObeliskChamber" --version 0.4.0
```

Use `--version 0.3.0` while 0.4.0 is not yet published; the newer payload includes the notice implementation and
preserves `.nxp-settings.ini` and the existing folder layout.

Launchers with drop-in discovery also accept a payload beside their own executable or under `plugins/`; for EmblemWeave
the module is staged into `data/play/mods` (or `%APPDATA%\EmblemWeave\play\mods`). A drop-in DLL takes precedence over an
embedded payload. Offline bundles, host bundles and checksum verification are in [docs/INSTALL.md](docs/INSTALL.md);
the host-side hookup is in [integrations/launcher-plugins](integrations/launcher-plugins/README.md).

## Building from source

Requirements: **CMake 3.20+**, **Ninja**, and a C++17 compiler. The compatibility adapter also needs the public host
headers from an EmblemWeave API 7 checkout (`v0.1.48-beta.1` or later); configuration fails if the selected
`mod_api.h` is older than API 7, so a stale checkout cannot silently omit notice support. A native adapter that only
includes `include/nxp/nxp.h` and `include/trinity/*.h` does not need the host header.

**Windows x64** — Visual Studio 2022+ with the `clang-cl`/`lld-link` binaries the workspace uses:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File Trinity/tools/build-windows.ps1
```

**Linux x64**:

```bash
cmake -S . -B build-linux -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DNXP_NXMOD_ROOT=../EmblemWeave/engine/fefw-recomp
cmake --build build-linux
ctest --test-dir build-linux --output-on-failure
```

Both builds produce the plugin (`Trinity.dll` / `libTrinity.so`), the demo plugin, the registry provider and consumer
modules, the host harnesses and the `trinity-modweave` CLI. CMake options:

| Option | Default | Effect |
| --- | --- | --- |
| `NXP_NXMOD_ROOT` | `../EmblemWeave/engine/fefw-recomp` | Checkout that supplies the NxModApi 7 `runtime/include/nxrt/mod_api.h` and `recomp/include/nxrecomp/ctx.h`; older API headers fail configuration |
| `TRINITY_BUILD_TESTS` | `ON` | Host harnesses, ABI tests, notice concurrency/fallback tests, registry and ModWeave tests |
| `TRINITY_BUILD_DEMO` | `ON` | `NxpDemo` hello-panel plugin, `NxpNoticeDemo` notice example and the `nxp.input` example |
| `TRINITY_BUILD_EXAMPLES` | `ON` | Separate registry provider and consumer modules |
| `TRINITY_BUILD_RUNTIME_PROBE` | `OFF` | Windows-only EmblemWeave registry probe |

Full per-platform notes, including the exact output files: [docs/BUILDING.md](docs/BUILDING.md).

## Player notices and developer recipes

Code mods can submit host-rendered player notifications through NxModApi 7 `notice` or the
optional `nxp.notice` interface (`NXP_CAP_NOTICE`). The host owns rendering, placement,
timing, queueing and shutdown; the call is thread-safe and copies and sanitises the UTF-8 text before returning.
The compatibility adapter forwards to the per-mod v7 callback or a validated native `nxp.notice` table. A host
without either mechanism gets no capability bit, returns `NULL` from `get_interface`, and plugins fall back to
logging. EmblemWeave's API 7 runtime implements the callback, native table, bounded queue and overlay; a 21 December
2026 copy of the native Linux developer runtime rendered the demo's error, warning, info and success cards on the
game's title screen, while an API 6 host-surface copy logged the fallback with no card. The current ObeliskChamber and
fefw-recomp runtimes expose no notice mechanism, so installing Trinity alone does not enable on-screen notices there.
See [`docs/NXP.md`](docs/NXP.md) section 4.0, [`docs/COMPATIBILITY.md`](docs/COMPATIBILITY.md) section 2f,
[`examples/notice_demo/`](examples/notice_demo/notice_demo.cpp) and [`docs/DEVELOPING.md`](docs/DEVELOPING.md)
for notice, background-work, capability-check, legacy-compatibility and Windows/Linux build recipes.

## Testing

```powershell
ctest --test-dir Trinity/build --output-on-failure
node --test Trinity/shared/prefix-core.test.mjs
python Trinity/tools/validate_plugin.py Trinity/plugins/trinity_core/plugin.json --allow-missing-entry
python -m unittest discover -s Trinity/tests -p "test_*.py"
```

`--allow-missing-entry` is for a source tree, where `plugin.json` exists but the built binaries sit elsewhere; run the
validator without it against an extracted release to check that the entry files are present.

CTest covers the registry state machine, the cross-module provider/consumer harness, the NXP ABI layout, the two host
services, the exported version/ABI interface and marker, the plugin host harness, Trinity Core's notice discovery and
fallback modes, the compatibility adapter against truncated simulated `NxModApi` 3/4/5/6/7 tables (including native
notice validation, concurrency, buffer reuse, declined init and shutdown), the notice demo through notice and
fallback hosts, ModWeave, the compatibility tools and a Linux-only `dlopen` cache regression. The harnesses prove the
ABI, the adapter and the reference plugin; they do not prove a game session or visual notice rendering. Bounded
`fefw.exe` runs can be checked with `tools/check_fefw_deadline.py`, which treats the runtime's own `124` deadline exit
as expected.

## Using Trinity in a plugin

A plugin is a native module exporting one function and one descriptor:

```c
const NxpPluginDesc* nxp_get_plugin(uint32_t host_abi_version);
```

The descriptor carries the ABI version, its own size, the stable plugin id, name, version, description, and `init` /
`shutdown`. After `init` the plugin asks for what it needs:

```c
const NxpSettingsApi* s = nxp_get_interface(host, NXP_INTERFACE_SETTINGS, 1);
const NxpUiApi*       u = nxp_get_interface(host, NXP_INTERFACE_UI, 1);
if (!s || !u) { /* run degraded, or return an error from init */ }

const void* raw = nxp_get_interface(host, NXP_INTERFACE_NOTICE, 1);
const NxpNoticeApi* notice = NULL;
if (raw && ((const NxpNoticeApi*)raw)->size >= NXP_NOTICE_API_V1_SIZE &&
    ((const NxpNoticeApi*)raw)->version >= 1 && ((const NxpNoticeApi*)raw)->post)
    notice = (const NxpNoticeApi*)raw;
if (notice) notice->post(NXP_NOTICE_SUCCESS, "Background task finished.");
else host->log(host, NXP_LOG_INFO, "Background task finished.");
```

A package adds `plugin.json` (schema 1: id, name, version, ABI range, hosts, entry files per platform, capabilities,
dependencies) and `assets/`. The reference implementation is `plugins/trinity_core/`; the smallest complete plugin is
`examples/hello_panel/`; the notice example is `examples/notice_demo/`; the input and capture example is
`examples/nxp_input_test/`. Validate a manifest with `tools/validate_plugin.py`.

## Configuration

- **Plugin metadata** lives in `plugin.json` next to the module: identity, version, ABI range, supported hosts, entry
  points and declared capabilities. Validate it before packaging.
- **Plugin settings** are stored by the compatibility adapter in `.nxp-settings.ini` beside the plugin; every set flushes
  immediately and the map is mutex-protected. A native adapter should use a stable per-plugin data directory instead.
- **Plugin files** are scoped to the plugin directory by the adapter: absolute paths, drive paths, `.` and `..` are
  rejected. This prevents accidents; it is not a security boundary, because native code can call the platform APIs.
- **Enabling and disabling** use the shared lineage convention: a `_` or `-` folder prefix disables a mod. The launcher
  renames the folder rather than writing a second flag.
- **Registry names** must be canonical dotted lowercase: `<owner>.<project>` for a provider and at least one more local
  segment for an interface.

## Troubleshooting

| Symptom | Likely cause and check |
| --- | --- |
| The module loads but no panel appears | The host's code-mod API has no panel slot (`NxModApi` 3). Check `nxp_get_interface(host, "nxp.ui", 1)` and the log line naming the API version. |
| A plugin's `init` returns an error | The host must not call `shutdown` for a failed init. Read the host log; `NXP_ERR_HOST_ABI` means the host's ABI is below the descriptor's minimum. |
| Settings do not persist | The adapter writes `.nxp-settings.ini` beside the plugin. A read-only plugin folder makes every set fail. |
| `trinity.registry` returns `NULL` | Trinity is not loaded, an older major version was requested, or the adapter cannot resolve the module. Registering from `nxmod_early` also requires Trinity to be loaded already. |
| A render grade does nothing | `nxp.render` is optional. Check `capabilities()` and call `set_grade` with a size the host understands; an out-of-range value rejects the whole call. |
| A notice never appears on screen | `nxp.notice` is optional and host-rendered. Check the log for `nxp.notice unavailable`/fallback and `get_interface(host, "nxp.notice", 1)`. EmblemWeave API 7 source provides it; ObeliskChamber and fefw-recomp runtimes currently have no notice callback or native interface, so they log the message instead of drawing it. |
| Two mods edit the same file | Use `trinity-modweave` and read the refusal. `different-base` means the mods were built on different revisions of the asset; ModWeave will not guess. |
| A game run ends with exit `124` | That is the runtime's own bounded deadline exit, not a timeout kill. Use `tools/check_fefw_deadline.py` to distinguish it. |

## Known limitations

- **No module unload.** An update applies on restart. The compatibility adapter and the registry rely on
  process-lifetime storage, which is only safe while this holds.
- **`NxModApi` 3 has no panel slot**, so a plugin on the fefw-recomp 0.2.13 runtime runs headless. The current fefw-recomp and ObeliskChamber `v0.7.0-beta.1`/`v0.5.0` source headers are API 6 but still expose no notice callback or native `nxp.notice`; actual on-screen notices on those hosts require a host runtime change.
- **Live notice checks cover the EmblemWeave title screen only.** On 21 December 2026 a native Linux API 7 EmblemWeave window copy rendered the demo's error, warning, background-warning, info and success cards, and an API 6 host-surface copy logged the fallback with no card. Panel drawing, the Test notice button, gameplay past the title screen and ObeliskChamber/fefw-recomp notice rendering remain unverified. The published 0.1.47 API 6 Linux runtime boots a window but cannot load ELF `.so` mods.
- **No gameplay interface.** Trinity exposes no game-state or gameplay hooks; a mod that needs them uses the host's own
  API directly.
- **`nxp.render` is host-owned effects only.** No image, device, queue or shader handle crosses the boundary, and no
  window run with a plugin driving the grade has been recorded yet.
- **`nxp.capture` needs a bound renderer.** A launcher-only or headless process returns `NULL` and a plugin must ask
  again when play starts.
- **Linux gameplay with code mods is unverified.** The `.so` builds, exports and loads in the native harness, and native Linux EmblemWeave window copies reached the title screen with code mods (COMPATIBILITY.md section 2f), but no gameplay run with a ported mod has been exercised. Steam Deck and Proton are untested.
- **Native plugins are trusted code.** Path checks and manifest validation reduce accidents; they do not contain
  malicious DLLs.
- **Registry names are a cooperative claim, not authentication.** Any loaded module can claim a canonical provider name
  first.
- **Desktop UI only from the host.** A panel cannot draw images or text inputs in v1; compositions are documented instead.

## Project structure

```text
include/nxp/nxp.h              public plugin ABI (v1)
include/trinity/               registry, registry client and ModWeave headers
src/                           registry service and client, ModWeave engine and adapters
plugins/trinity_core/          the reference plugin (metadata + implementation)
hosts/compat/                  NxModApi 3-7 compatibility adapter
hosts/input/ hosts/capture/    host-side input-ownership and capture-request services
hosts/emblemweave/ fefw-recomp/ obelisk-chamber/ launchers/
                               per-host notes and launcher page adapters
examples/                      hello panel, notice demo, input+capture example, registry provider/consumer
tests/                         CTest harnesses and Python deadline checks
tools/                         build, install, package, validate, deadline and ModWeave CLI
ui/ shared/                    shared launcher surface, prefix policy and catalog
docs/                          architecture, ABI, registry, compatibility, build and evidence
integrations/                  vendoring script and host patches
dist/                          built release artifacts
```

## Documentation

| Document | Purpose |
| --- | --- |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | Layers, lifecycle, ABI rules, threading, UI, security, cross-platform plan |
| [docs/NXP.md](docs/NXP.md) | The public plugin contract, every interface and the rules for native adapters |
| [docs/REGISTRY.md](docs/REGISTRY.md) | `trinity.registry` ABI, namespace policy, lifetime, early order, examples |
| [docs/MODWEAVE.md](docs/MODWEAVE.md) | Asset identity, adapters, conflict classes, determinism, cache, measured case |
| [docs/COMPATIBILITY.md](docs/COMPATIBILITY.md) | Exact host and platform matrix with evidence levels |
| [docs/BUILDING.md](docs/BUILDING.md) | Contributor build and test instructions |
| [docs/INSTALL.md](docs/INSTALL.md) | End-user installation, drop-in layouts, offline bundles |
| [docs/HOST-INTEGRATION.md](docs/HOST-INTEGRATION.md) | Bundling, loading, version checks, updates and errors for host maintainers |
| [docs/RENDERING.md](docs/RENDERING.md) | Render-hook research and the implemented `nxp.render` v1 |
| [docs/PREFIXES.md](docs/PREFIXES.md) | Shared namespace registry and third-party provider policy |
| [docs/THIRD_PARTY.md](docs/THIRD_PARTY.md) | Licensing and provenance |
| [docs/RELEASE-0.4.0.md](docs/RELEASE-0.4.0.md) | Release notes for the release-ready 0.4.0 source (not yet published) |
| [docs/RELEASE-0.3.0.md](docs/RELEASE-0.3.0.md) | Previous published release notes |
| [docs/evidence/](docs/evidence/README.md) | Launcher captures and what they show |
| [docs/README.md](docs/README.md) | Index of repository documentation |

## Contributing

Changes to a host repository go through that host's maintainers. Trinity changes belong here.

Guidelines:

1. Preserve the append-only ABI rule: add members, never reorder or remove them, and gate every new member behind `size`.
2. Keep the C boundary free of C++ objects, exceptions, RTTI, `std::string`, allocator pointers and `FILE*`.
3. Add a test with the change. Host-facing behaviour needs a host harness test, not only a unit test.
4. Update the document that owns the behaviour: `NXP.md` for an interface, `REGISTRY.md` for names and lifetime,
   `MODWEAVE.md` for composition rules, `COMPATIBILITY.md` for a new evidence level.
5. Do not claim a level that was not observed. "It compiles" is not a reason to raise a compatibility row.

## Credits

| Contributor | Project / contribution |
| --- | --- |
| [XiØN](https://github.com/XiONDiGiTaL) | EmblemWeave; Trinity's ABI, adapters, registry and launcher surface |
| [metrist38](https://github.com/metrist38) | fefw-recomp |
| [xinthefreefallx](https://github.com/xinthefreefallxai) | ObeliskChamber |
| [Mi-Kel](https://github.com/Mi-Kel) | EmblemWeave pull request #71 (`NxModApi` 4 Mods window) and the code mods used as compatibility references: [Quicksave](https://gamebanana.com/mods/745602) and [Turn Control](https://gamebanana.com/mods/742827) |

Those reference mods are original `NxModApi` binaries loaded beside Trinity to prove coexistence. They are not NXP
plugins. Listing a host here credits the person who leads it; it does not make every contributor an author of Trinity.

## License

The repository is MIT licensed as established by its owner. The NXP header, the compatibility adapter and the reference
plugin carry `GPL-3.0-or-later`, matching the host projects their ABI is derived from. Third-party and host-derived
material is listed in [docs/THIRD_PARTY.md](docs/THIRD_PARTY.md). Do not remove an SPDX identifier from a migrated file.
