# Compatibility matrix

Status: 30 November 2026. The public claims in the README and the launcher catalog must match this file. The launcher descriptions in section 4 were checked against the EmblemWeave source on 8 December 2026.

## 1. Evidence levels

Every claim uses one of these labels:

| Label | Meaning |
| --- | --- |
| S | Read from source code, public headers or repository files |
| P | Read from a packaged binary by file inspection or string search |
| C | Compiled successfully in this workspace |
| L | Loaded by a host and reported as loaded |
| R | Observed at runtime through logs, settings or UI |
| V | Visually inspected in a host window |
| N | Not tested, or not testable with the available packages |

Compilation is not loading. Loading is not rendering. Rendering is not gameplay.

## 2. Host matrix

| Area | EmblemWeave | fefw-recomp 0.2.13 | ObeliskChamber 0.3.2 |
| --- | --- | --- | --- |
| Source inspected | S, full checkout at `c302f0a` | S, v0.2.13 tag and current master | S, current 0.3.2 source |
| Package inspected | S, development build | P | P |
| `NXMOD_API_VERSION` | 4 in the 0.2.0 runs; 6 in the 30 November 2026 installed runtime | 3 in the packaged 0.2.13; 6 on upstream master | 5 |
| `nxmod_init` | Present, S and L | Present, P | Present, P |
| `nxmod_early` | Present, S | Present, P | Present, P |
| `on_frame` | Present, S and R | Present, P | Present, P |
| `add_panel` | Present, S and R | Absent in API 3 package, P | Present, P and R |
| `panel_visible` | Present, S and R | Absent in package strings, P | Not confirmed in package strings; the panel registration path was observed |
| `open_list` slot collision | No | No | Yes, API 5; runtime distinguishes by first argument |
| NXP compatibility adapter | Loaded, R and V | Loaded, R | Loaded, R |
| Native NXP adapter | Not implemented | Not implemented | Not implemented |
| Panel in NXP | Registered; the demo panel was rendered, the Trinity 0.2.0 panel capture is pending | Unavailable on API 3 | Registered in a headless run; not drawn or interacted with |
| Settings persistence through NXP | Checkbox and slider changed file, R | Settings file created; no UI on API 3, R | Not exercised, N |
| Launcher adapter source | Native page in the host tree | Tauri page source in this repo | Tauri page source in this repo |
| Launcher window verified | Native page captured from the release launcher | Actual 0.2.13 Tauri window built from the tag | Actual 0.3.2 Tauri window built from current source |
| Gameplay effect | None; Trinity changes no game state | None | None |

The EmblemWeave column records two runtime builds. The 0.2.0 rows above were
observed on an API 4 development runtime. The 0.3.0 run in section 2d used the
installed runtime, which reported `nxmod-api-6`. Each claim names the runtime
that produced it; the older rows are not retroactive API 6 results.

## 2a. Published code mods alongside Trinity

The original GameBanana DLLs were tested, not recompiled copies. Both target
`NxModApi` directly; neither is an NXP client, so this is coexistence with the
same host loader, not a test through Trinity's compatibility adapter.

The GameBanana IDs are easy to swap: `742827` is Turn Control and `745602` is
Quicksave. The hashes below were checked against the installed DLLs in both
prepared hosts.

| Mod | Original binary SHA-256 | EmblemWeave API 4 | fefw-recomp API 3 | ObeliskChamber API 5 |
| --- | --- | --- | --- | --- |
| [Turn Control 0.3.0](https://gamebanana.com/mods/742827) | `a9aabf02dc56b53afeda57646d90ff352c4172063ae7d4f01f9c5faacff258c0` | Loaded; `[Turns] ready (mod API 4, Mods window F8 + hotkeys)`; no turn action | Loaded; `[Turns] ready (mod API 3, System menu + hotkeys)`; no turn action | Loaded; `[Turns] ready (mod API 5, Obelisk Chamber menu + hotkeys)`; no turn action |
| [Quicksave 1.0.0](https://gamebanana.com/mods/745602) | `fec36b1da9ae0ce64c59c3e92e0ff6a970189d9d44b6a15161500016b3c0f91e` | Loaded; `[Quick] ready (mod API 4, Mods window)`; found its save folder; no save/load action | Loaded; `[Quick] ready (mod API 3)`; save folder not found in the headless profile; no save/load action | Loaded; `[Quick] ready (mod API 5)`; save folder not found in the headless profile; no save/load action |
| Trinity Core 0.2.0 | `f873124ed90671c961decda9bcd2678269de47ec614379044e89a22e9bd81cfd` | Loaded; panel registered; 5 prefixes accepted, 1 rejected by design | Loaded headless; no UI on API 3; 5 prefixes accepted, 1 rejected | Loaded; panel registered; 5 prefixes accepted, 1 rejected |

Evidence: [mod-compat-runtime.log](evidence/mod-compat-runtime.log),
[fefw-runtime.log](evidence/fefw-runtime.log) and
[obelisk-runtime.log](evidence/obelisk-runtime.log). The game build was
`DB93B0125F4850601D61C3EDDE012F8EB2ECFE77` (version 131072).

The EmblemWeave run was headless load/init: all three mods reached their own
ready messages and no init declined. Quicksave found its save folder there, but
no save or load was exercised.

The fefw-recomp 0.2.13 run used the same original DLLs on API 3. Quicksave and
Turn Control reported `ready (mod API 3)`; Trinity reported `0.2.0 on
fefw-recomp (nxmod-api-3)` and stayed headless because that table has no
`nxp.ui`. Quicksave reported that its save folder was not found in the headless
profile. Turn Control registered its System submenu. No save, turn, facility or
panel action was performed.

The ObeliskChamber 0.3.2 run used the same original DLLs on API 5. Trinity
reported `0.2.0 on obelisk-chamber (nxmod-api-5)`, accepted the same prefix set
and registered the panel; Turn Control registered its list screen; Quicksave
reported `ready (mod API 5)` but no save folder. The run reached the first
frame. It was headless, so nothing was drawn and no save, turn, facility or
panel action was performed.

## 2b. Platform matrix

| Platform | Build | Load | Runtime observation |
| --- | --- | --- | --- |
| Windows x64 | C | L: EmblemWeave development runtime, prepared fefw-recomp 0.2.13 and prepared ObeliskChamber 0.3.2 | R: init with three mods in all three hosts; first frame in fefw-recomp and ObeliskChamber; panel registration in EmblemWeave and ObeliskChamber; demo panel rendered in EmblemWeave; settings written |
| Linux x64 | C | L: native `dlopen` harness | R: init, panel, settings, frame and shutdown in the harness; no game runtime |

The installed EmblemWeave runtime also loaded the 0.3.0 payload on 30 November
2026; that headless run is section 2d.

The Linux shared object is ELF64 x86-64 with `nxp_get_plugin` and `nxmod_init`.
It links only the standard C++/system libraries. This is not a Linux game host
result and does not prove a Linux launcher. Steam Deck and Proton were not
tested.

## 2c. Registry verification

The registry was built on Windows x64 and Linux x64 from the same source. With the
default options, `CMakeLists.txt` registers fourteen CTest cases on Windows and
fifteen on Linux: the registry state machine, the separate-module registry
harness, the ABI layout check, the input-ownership and capture-queue host
services, the Trinity Core, demo and `nxp.input` host harnesses, compatibility
adapter mappings for API 3, 4, 5 and 6, and ModWeave. Linux adds the
`registry_client_cache` dlopen regression. The state-machine test covers nulls,
invalid and reserved names, idempotent and conflicting registration, minimum
versions, unauthorized withdrawal, generation changes, enumeration capacities
and strides, pointer stability and concurrent registration/lookup/withdrawal.

The cross-module harness loads `Trinity.dll` / `libTrinity.so`, a legacy
provider module and an NXP consumer module as three separate native modules. It
proves:

- a provider and consumer loaded before Trinity return `NULL` without crashing;
- both retry after Trinity loads;
- the provider registers from `nxmod_init` through the exported discovery path;
- the provider registers from `nxmod_early` when Trinity is already loaded;
- the NXP consumer reaches the same registry through `host->get_interface`;
- the consumer validates the provider's table size, version and contents;
- a conflicting registration and a reserved namespace are rejected;
- withdrawal removes discoverability and the consumer degrades;
- loading the same Trinity path twice does not create a second module or table.

This is compilation, native module loading and runtime lookup through the actual
export. It is **not** itself a game-runtime test; section 2d is the separate
game-runtime session. It is not a visual panel test and does not claim that a
provider installed before `TrinityCore` can publish from `nxmod_early`; the
provider in 2d took the documented retry path. The 0.2.0 host evidence above is
unchanged.

## 2d. Trinity 0.3.0 provider/consumer session in EmblemWeave

On 30 November 2026 the official Windows x64 0.3.0 payload (zip SHA-256
`ed4c7797...e26a0`, `Trinity.dll` SHA-256 `fb2c1ac9...2590a1`) was installed in
the real EmblemWeave runtime at `E:\EmblemWeave\data\play\mods\TrinityCore`.
The existing `.nxp-settings.ini` was kept. The runtime was the installed
`E:\EmblemWeave\data\play\fefw.exe` (SHA-256 `47c00cf8...0af0c`), game update
131072, run headless with a 20-second deadline.

Two separate example modules were added as ordinary loader-visible mods:

| Folder | DLL | SHA-256 | Purpose |
| --- | --- | --- | --- |
| `ARegistryProvider` | `TrinityRegistryProvider.dll` | `1c1bfbbf...d55d94` | legacy NxModApi provider; exports `nxmod_early` and `nxmod_init` |
| `ZRegistryConsumer` | `TrinityRegistryConsumer.dll` | `f9722ed5...20ac56` | NXP consumer; asks the host for `trinity.registry` |

The provider folder sorted before `TrinityCore`, and the consumer after it. The
host loaded all three code mods in that order and called `nxmod_early`
immediately after each load. The log recorded:

```text
mods: ARegistryProvider/TrinityRegistryProvider.dll: nxmod_early: Trinity registry is not loaded; will retry at nxmod_init
mods: TrinityCore/Trinity.dll: registry online: generation 0, 0 registered interface(s)
mods: ZRegistryConsumer/TrinityRegistryConsumer.dll: registry consumer: provider is not registered yet
```

At the first frame boundary the host called `nxmod_init` in load order. The
provider's retry published; the consumer's retry read the table:

```text
mods: TrinityCore/Trinity.dll: registry published example.provider.roster v1 (example.provider)
mods: ARegistryProvider/TrinityRegistryProvider.dll: nxmod_init: published example.provider.roster v1 with 3 character(s)
mods: TrinityCore/Trinity.dll: Trinity Core 0.3.0 on emblemweave (nxmod-api-6), host prefix emblemweave., capabilities 0x000000ff
mods: TrinityCore/Trinity.dll: panel registered
mods: ZRegistryConsumer/TrinityRegistryConsumer.dll: registry consumer: 3 character(s), first=Alear
```

All three code mods logged `code mod started`. The consumer is an NXP plugin
and used `host->get_interface`, not a direct provider DLL lookup. The
compatibility adapter's source consults the host's native API 6 table first and
falls back to the loaded Trinity module; the log shows the consumer received
the example provider's table.

Evidence level: **L, R**. The 0.3.0 release DLL loaded and initialized in the
real host; the provider retried a pre-Trinity miss and published; the consumer
read the provider's three-character table through the host. The panel registered
but was not drawn or visually inspected (V: N). No UI interaction, settings
change, save, turn or gameplay action was exercised (N). Repeated-load
behavior was not rerun in the game host (N); the native module harness covers
it separately.

A second headless run added the opt-in
[`tests/runtime/registry_probe.cpp`](../tests/runtime/registry_probe.cpp) as a
separate code mod. After 120 frames it observed the ready consumer (3/3), then
verified a missing name and an incompatible version both return null, a
conflicting registration is rejected with `-5`, `withdraw_provider` returns
`0`, the interface is no longer discoverable, the consumer re-probes to
`provider missing` with count `0`, and the generation advances `1 -> 2`. The
exact log line and module hashes are in
[`evidence/emblemweave-registry-runtime.log`](evidence/emblemweave-registry-runtime.log).
This is still a headless example-module test: no third-party mod's interfaces
and no UI or gameplay action were exercised.

The host reported `nxmod-api-6`, not API 4. The older 0.2.0/API 4 evidence
above remains the evidence for that runtime and is not upgraded by this run.
This run also does not establish a 0.3.0 game-runtime result for fefw-recomp or
ObeliskChamber; the 0.2.0 evidence for those hosts is unchanged.

## 3. What the compatibility adapter exposes

The adapter is linked into a plugin and implements `nxmod_init`. It builds an `NxpHostApi` from the `NxModApi` the host passes.

| Host API | `nxp.ui` | `nxp.settings` | `nxp.files` | `nxp.frame` | `trinity.registry` | `nxp.notice` |
| --- | --- | --- | --- | --- | --- | --- |
| fefw-recomp API 3 | No | Yes | Yes | Yes | Forwarded when Trinity is loaded | No |
| EmblemWeave API 4 | Yes | Yes | Yes | Yes | Forwarded when Trinity is loaded | No |
| EmblemWeave API 6/7 | Yes, through `add_panel` | Yes | Yes | Yes | Native `get_interface` first, then Trinity discovery | API 7 `notice` forwarded; API 6 only with a native `nxp.notice` |
| ObeliskChamber API 5 | Yes, through `add_panel` | Yes | Yes | Yes | Forwarded when Trinity is loaded | No |
| Any other API 6/7 host | Host-defined | Host-defined | Host-defined | Host-defined | Native `get_interface` first, then Trinity discovery | API 7 `notice` forwarded; API 6 only with a native `nxp.notice` |

The adapter never invents an interface. A v3 host gets a headless plugin that can still use settings, files and frame work. A v4, v5, v6 or v7 host gets a panel if the table has `add_panel` and `panel_visible`. A v7 host gets `nxp.notice` only through its own `notice` member; if `get_interface("nxp.notice", 1)` returns `NULL`, the plugin logs a fallback. EmblemWeave's runtime serves `nxp.notice` and advertises `NXP_CAP_NOTICE`; the notice card is drawn by the overlay on the presenting thread.

The adapter deliberately keeps the canvas at version 1. Headings, selectable rows and progress bars remain plugin-side compositions of v1 widgets; no canvas v2 or extra capability bit is exposed for them. This preserves strict v1 plugins that check `version == 1`, and reserves a future canvas version for host primitives that v1 cannot express.

The adapter detects `host_id` from the module path. A renamed executable can fall back to `nxmod-compatible`. Native adapters must pass the true id. Plugins must use capabilities for behaviour, not the path-derived name.

## 4. Launcher compatibility

The two Tauri launchers, fefw-recomp and ObeliskChamber, use a `PAGES` map. The Trinity adapter adds one page module and one navigation entry without changing the host's existing pages. The shared page reads `shared/catalog.json` and `shared/prefixes.json`.

EmblemWeave's launcher is egui/Rust and hosts Trinity as a section of its Mods page rather than as its own page: `apps/emblemweave/src/pages/trinity.rs` is committed in that repository (`5e308e3a`) and embeds its own `trinity_catalog.json` and `trinity_prefixes.json`, and `apps/emblemweave/src/pages/mods.rs` calls `trinity::section`. There is no sidebar destination, and the `trinity_has_no_sidebar_destination` test keeps it that way. The release frame is captured in `docs/evidence/`. No other EmblemWeave behavior is changed by this repository.

The fefw-recomp v0.2.13 tag and the current ObeliskChamber 0.3.2 source were integrated with one Trinity page and built as Tauri release executables. Both were installed in their target folders and captured from their actual windows at 1180 x 1000. This verifies the page, host styling, catalog rendering and navigation in the real launcher process. The change has not been merged into either host repository.

### 4a. Drop-in discovery

Each launcher was rebuilt with the prepared discovery module. A copy of
`Trinity.dll` beside the launcher, under `plugins/`, or in a nested
`plugins/TrinityCore/exefs/` package is staged into the runtime's existing mods
folder. The launcher does not load the DLL. Before every run the staged payload
was replaced with a stale marker, so a matching hash after launch proves the
staging path, not a pre-existing file.

| Check | EmblemWeave 0.1.43 | fefw-recomp 0.2.13 | ObeliskChamber 0.3.2 |
| --- | --- | --- | --- |
| Root DLL recognised | C, R; `E:\EmblemWeave\Trinity.dll` and `X:\EmblemWeave\Trinity.dll` | C, R; root DLL | C, R; root DLL |
| `plugins/` DLL recognised | C, R; flat `plugins\Trinity.dll` | C, R; nested `plugins\TrinityCore\exefs\Trinity.dll` | C, R; flat `plugins\Trinity.dll` |
| Staged hash after launch | `f873124e...bd81cfd` | `f873124e...bd81cfd` | `f873124e...bd81cfd` |
| Manifest after staging | `0.2.0` | `0.2.0` | `0.2.0` |
| Runtime loaded after staging | L, `Trinity Core 0.2.0 on emblemweave (nxmod-api-4)` | L, `Trinity Core 0.2.0 on fefw-recomp (nxmod-api-3)` | L, `Trinity Core 0.2.0 on obelisk-chamber (nxmod-api-5)` |
| Second EmblemWeave install runtime | L, `X:\EmblemWeave` loaded the root DLL with a generated INI; empty shader cache prevented translated draws | — | — |
| Settings preserved | Unit test; no settings file in the fresh install | Existing `.nxp-settings.ini` remained | Existing `.nxp-settings.ini` remained |

Evidence: [emblemweave-dropin-runtime.log](evidence/emblemweave-dropin-runtime.log),
[fefw-dropin-runtime.log](evidence/fefw-dropin-runtime.log) and
[obelisk-dropin-runtime.log](evidence/obelisk-dropin-runtime.log). The staging
source and adaptation notes are in
[integrations/launcher-plugins](../integrations/launcher-plugins/README.md).
The runtime runs were headless and ended at the `--max-seconds` deadline; they
prove staging, loading and initialization, not panel drawing or gameplay.

### 4b. UNBURGER retranslation

The UNBURGER English retranslation (`v0.1.0`) is a RomFS and ExeFS mod, not a
code mod: it ships `romfs/` message tables and one `exefs/<build ID>.ips`, and it
uses no Trinity interface, so Trinity has nothing to load or adapt. EmblemWeave's
launcher installs it through its normal mod path, recognises the Honorifics and
No Honorifics variants, warns when both are switched on, and applies the IPS32
patch to its own copy of `main` for build
`DB93B0125F4850601D61C3EDDE012F8EB2ECFE77` (game version 1.0) only.

Evidence level: **S** (the release's files and EmblemWeave's source), **C** (its
tests install both published archives, compare every shipped path with the game's
RomFS and parse and check the patch). **R** and **V** for Trinity: N — Trinity
has no part in this mod. EmblemWeave 0.1.47 supports the release and its own
launcher and game session were verified on 9 December 2026 (Mods page captures
and in-game frames); that evidence belongs to EmblemWeave, not to Trinity. The
format, the checks and the limitations are in EmblemWeave's `docs/UNBURGER.md`.

### 4c. Code-mod classification shared with the launchers

EmblemWeave classifies a mod package by its files: RomFS game files, code in
`exefs/` (a DLL that exports `nxp_get_plugin`, `nxmod_init` or `nxmod_early`, or
hook sites), and patches (`.ips`, `.ips32`, `.pchtxt`, with the build ID in the
name or in a `.pchtxt` header). Trinity carries the same rules, so a package a
launcher accepts is a package Trinity's tools recognise:

- [`integrations/launcher-plugins/mod_compat.rs`](../integrations/launcher-plugins/mod_compat.rs)
  is a byte-identical copy of EmblemWeave's `modclass.rs`.
- [`tools/mod_compat.py`](../tools/mod_compat.py) is the same classifier in
  Python; `python tools/mod_compat.py PATH` prints what a folder holds, as JSON,
  and exits non-zero when nothing installable is found.

The shared code classifies and validates packages; it does not load them. A DLL
that passes this check is still loaded by the host runtime's normal code-mod
loader, at its normal entry point, and needs the API the host provides. Trinity's
runtime, API and plugin manifest rules are unchanged.

Evidence level: **C** (EmblemWeave's `modclass` tests and Trinity's
`tests/test_mod_compat.py`, which run the same cases independently: RomFS, code,
IPS/IPS32/PCHTXT, combined, missing metadata, executable and arbitrary-DLL
rejection). **L**, **R**, **V**: N — this section makes no runtime claim, and no
new code-mod DLL was loaded through Trinity for it. The launcher-side
verification is in EmblemWeave's `docs/MOD_FORMATS.md`.

## 5. Verification ledger

| Claim | Level | Evidence |
| --- | --- | --- |
| NXP header compiles | C | Build output |
| Demo and Trinity Core can be built | C | `tools/build-windows.ps1`, 25 November 2026 |
| Host harness exercises discovery, panel, settings, frame and shutdown | C, R | CTest 8/8 passed on Windows and 9/9 on Linux, 30 November 2026; the suite has grown since, and section 2c lists the registered cases |
| fefw-recomp upstream has moved to API 6 | S | `runtime/include/nxrt/mod_api.h` on master: `NXMOD_API_VERSION 6u`, with `add_panel`, `panel_visible` and `get_interface` |
| Registry state machine covers validation, conflicts, enumeration, lifetime and concurrency | C, R | `registry_state_machine` passed on Windows and Linux |
| Separate provider and consumer modules use the same registry through the exported path | C, L, R | `registry_cross_module` passed on Windows and Linux; provider and consumer are separate DLLs/shared objects |
| Official Trinity 0.3.0 DLL loads and initializes in the installed EmblemWeave runtime | L, R | `docs/evidence/emblemweave-registry-runtime.log`; `Trinity Core 0.3.0 on emblemweave (nxmod-api-6)` |
| Example provider retries a pre-Trinity miss at `nxmod_init` and publishes in EmblemWeave | R | `docs/evidence/emblemweave-registry-runtime.log` |
| Example NXP consumer reads the provider table through the host in EmblemWeave | L, R | Same log; 3 characters, first=Alear |
| EmblemWeave registry rejects missing, incompatible and conflicting entries, and handles provider withdrawal | C, L, R | `tests/runtime/registry_probe.cpp`; `RUNTIME REGISTRY PASS` in the same log |
| Trinity 0.3.0 panel is visually inspected in EmblemWeave | N | Panel registration is logged; the run was headless |
| Trinity 0.3.0 provider/consumer session in fefw-recomp or ObeliskChamber | N | Not tested |
| NXP adapter forwards a native v6 registry table | C, R | `nxmod_adapter_api6` passed |
| NXP adapter forwards NxModApi 7 `notice` and withholds `nxp.notice` when absent | C, R | `nxmod_adapter_api7` passed; `notice_demo_host_test` and `notice_demo_fallback_host_test` passed |
| `nxp.graphics` v1 ABI and service behaviour | C, R | `nxp_abi` passed; CTest 28/28; runtime `nxmod_nxp` 14/14 passed on Linux |
| NXMod adapter forwards native v6 `nxp.render` / `nxp.graphics` and their capabilities | C, R | `nxmod_adapter_api6` and `api7` passed |
| Trinity Core panel reads `nxp.graphics` from a host that serves it | C, R | `trinity_core_host_test` passed with a stub graphics table (`nxp_host_test`) |
| Launcher Graphics enhancements (FX library, Vulkan layer selection, profiles) | C | Rust unit tests pass; no game window run in this environment |
| Compatibility adapter maps simulated API 3, 4, 5, 6 and 7 tables | C, R | `nxmod_adapter_api3`, `api4`, `api5`, `api6`, `api7` passed |
| Adapter settings and file callbacks round-trip through fake host | C, R | `nxmod_adapter_test` |
| `nxp.host` identity and capabilities match the root table | C, R | `nxmod_adapter_api3` through `api7` |
| `nxp.nxmod` returns the exact host table and forwards a v6 lookup | C, R | `nxmod_adapter_api6`; API 3-5 return the table without a lookup |
| EmblemWeave development build loads `nxmod_init` | L | Runtime log in `docs/evidence/` |
| Trinity Core 0.2.0 loads, identifies the host and registers a panel in EmblemWeave | L | `docs/evidence/trinity-core-runtime.log`, `docs/evidence/mod-compat-runtime.log` |
| Trinity Core prefix classifier accepts five and rejects one unknown name at runtime | R | `docs/evidence/mod-compat-runtime.log` |
| A package's parts (RomFS, code, patch) and a patch's build ID are classified by the same rules in EmblemWeave and Trinity | C | `modclass.rs` tests; `tests/test_mod_compat.py`; `tools/check_mod_compat.py` |
| Turn Control 0.3.0 and Quicksave 1.0.0 load and initialize alongside Trinity in EmblemWeave | L, R | `docs/evidence/mod-compat-runtime.log` |
| The same DLL loads in fefw-recomp 0.2.13 and runs headless | L, R | `docs/evidence/fefw-runtime.log` |
| The same DLL loads in ObeliskChamber 0.3.2 and registers its panel headless | L, R | `docs/evidence/obelisk-runtime.log` |
| Turn Control 0.3.0 and Quicksave 1.0.0 load and initialize alongside Trinity in fefw-recomp and ObeliskChamber | L, R | `docs/evidence/fefw-runtime.log`, `docs/evidence/obelisk-runtime.log` |
| EmblemWeave first-run bundle installs, preserves settings and refuses a downgrade | C, R | 3 `trinity_bundle` tests passed |
| Trinity Core settings file is created | R | `trinity.enabled=1`, `trinity.prefix_guard=1` in the plugin folder |
| Demo panel renders in F1 > Advanced > Mods | V | `docs/evidence/emblemweave-mod-panel.png` |
| Trinity Core panel renders in F1 > Advanced > Mods | N | Panel registration is logged; a windowed capture is pending |
| Trinity Core panel renders in ObeliskChamber | N | Panel registration is logged; the run was headless |
| Checkbox and slider persist through the adapter | R | Settings file read back, recorded in evidence README |
| Launcher page builds in both upstream Tauri sources | C | Vite and Tauri production builds, 25 November 2026 |
| Trinity page renders in both launcher windows | V | Actual 0.2.13 and 0.3.2 Tauri captures in `docs/evidence/` |
| Launcher navigation opens the Trinity page | V | Actual window captures, 25 November 2026 |
| Launcher recognises a root `Trinity.dll` and stages it | C, R | Root-dropin runs in all three installed launchers, 25 November 2026 |
| Launcher recognises `plugins/Trinity.dll` (flat and nested) and stages it | C, R | Plugins-dropin runs in all three installed launchers, 25 November 2026 |
| Staged drop-in loads in the game runtime | L | `emblemweave-dropin-runtime.log`, `fefw-dropin-runtime.log`, `obelisk-dropin-runtime.log` |
| `X:\EmblemWeave` runtime loads a launcher-staged root DLL | L | `x-emblemweave-dropin-runtime.log` |
| Launcher change is merged into either host repository | N | Local checkouts only |
| Native EmblemWeave page | V | `emblemweave-trinity.png`, EmblemWeave 0.1.43 |
| Linux `.so` builds, exports the NXP and registry entry points and loads | C, L, R | ELF/readelf/nm output; CTest 9/9 on 30 November 2026; native harness and separate-module PASS |
| Steam Deck or Proton compatibility | N | Not tested |
| UNBURGER retranslation installs and is checked by the EmblemWeave launcher | S, C | Both `v0.1.0` archives; 522 shipped paths matched the game RomFS; IPS32 accepted for build `DB93B0125F4850601D61C3EDDE012F8EB2ECFE77` and refused for another build |
| UNBURGER retranslation played in a game session | N | Not performed with Trinity; EmblemWeave's own session is in its `docs/UNBURGER.md` |
| Gameplay changes | N | No gameplay interface |

## 6. Unknowns that matter

### EmblemWeave installed runtime

The installed EmblemWeave 0.1.43 runtime at `E:\EmblemWeave\data\play\fefw.exe`
loads code mods and was used for the drop-in run: it staged and loaded the 0.2.0
payload, identified `emblemweave` / `nxmod-api-4`, registered the panel and ran
the prefix classifier. On 30 November 2026 the same installed runtime loaded
the 0.3.0 payload and reported `nxmod-api-6`; that run is section 2d. It used a
provider and consumer example pair and did not change the older API 4 rows.
The panel was not visually inspected and no gameplay was exercised.

The second 0.1.43 install at `X:\EmblemWeave` has its own `fefw.exe` (SHA-256
`8a2d0af5...8a77ef6`) and also loads code mods. It had no game INI, so a valid
INI was generated from the E configuration, reusing the E exefs/ROMFS dump and
pointing mods/saves/work at X. The runtime loaded the root-staged 0.2.0 payload
and reported the same API 4 host identity. Its shader cache was empty, so
translated draws were skipped; that is a rendering setup limit, not a Trinity
load failure. A future EmblemWeave release must keep a runtime with
`nxmod_init`; the launcher package alone is not the loader.

### fefw-recomp upstream API 6

The packaged 0.2.13 is API 3 and has no panel path. Upstream master has gone past the API 4 step issue #165 proposed: its header is `NXMOD_API_VERSION` 6 and carries `add_panel`, `panel_visible` and the version 6 `get_interface`. A native adapter should expose `nxp.ui` through those panel members and the registry through `get_interface`; on an API 3 runtime it must expose neither. No fefw-recomp runtime newer than 0.2.13 was run here, so this is a source-level reading, not a runtime result.

### ObeliskChamber version 5

The API 5 table places `open_list` where the other ports place `add_panel`, and the runtime distinguishes the call by the first argument. The adapter calls `add_panel` with a title, which is the non-`Ctx` path. The packaged 0.3.2 runtime loaded the adapter and logged `added the panel "Trinity" to the Mods window` and `panel registered`, so the loading and registration path is runtime-observed. The panel was not drawn in the headless run, and the exact packaged table has not been probed member by member. A native adapter should expose panels through `nxp.ui` and the list screen through an explicit `obeliskchamber.list` interface rather than relying on a version number.

### Single Windows binary

One Windows x64 plugin built against this header and the compatibility adapter loaded in the EmblemWeave development runtime, the prepared fefw-recomp 0.2.13 runtime and the prepared ObeliskChamber 0.3.2 runtime, alongside the same two published mods. That proves loading and initialization on three host implementations, not gameplay, and not a panel drawn in every host.

### Linux is not a Linux game result

The ELF shared object is native and the Trinity host harness exercises the full
NXP lifecycle, including host-rendered notice forwarding on 17 December 2026.
EmblemWeave's native Linux runtime now loads ELF `.so` code mods and publishes
`nxp.host`/`nxp.notice`; its loader test loads all eight Trinity Linux source
ports with no error (recorded as loaded/waiting), and a headless overlay test
draws a real notice in the presented frame. There is still no decoded game data
or engine build on the audit machine, so this is not gameplay verification and
no live window or exclusive-fullscreen notice was observed. Steam Deck and
Proton were not tested.

## 7. Next verification steps

1. Capture the Trinity panel in a windowed EmblemWeave run and exercise its settings and the Test notice button; registration and a headless notice card are not a live visual check.
2. Draw and interact with the Trinity panel in a windowed ObeliskChamber run.
3. Run one native Linux host or game runtime against `libTrinity.so`; the harness is not a game.
4. Add a native EmblemWeave adapter that calls `nxp_get_plugin` directly.
5. Exercise a Quicksave and a Turn Control action in gameplay after backing up saves; do not infer it from initialization.
6. Re-test the panel path in a fefw-recomp runtime newer than the packaged 0.2.13; upstream master is already API 6 and can forward API 7 notices if it implements `notice`.
7. Expose `nxp.input` / `nxp.capture` from a native host adapter, then test a hold
   across plugin init failure, shutdown and a second plugin's request. The ABI,
   host-side ownership rule and capture queue are tested (`host_input_ownership`,
   `host_capture_requests`, `nxp_abi_layout`, and the example plugin in
   `nxp_input_host_test` and `nxp_no_optional_host_test`); the EmblemWeave development runtime answers both names
   through `nxmod::interfaces()`, but no run has held input or captured a frame in
   gameplay, so no gameplay claim is made for them.
8. Rebuild `Trinity.dll` on Windows from the updated Trinity source (this machine
   has no Windows SDK/compiler) so the bundled Windows payload also carries API 7
   notice forwarding; the checked-in DLL is the legacy 0.3.0 build.

## 8. Reporting rule

A future update must append evidence, not replace a lower level with a higher one without a test. "Source integrated" is not "runtime verified". "Panel rendered" is not "gameplay works". The matrix is the public claim.
