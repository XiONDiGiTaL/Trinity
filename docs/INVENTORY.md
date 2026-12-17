# Development inventory and migration record

Date: 25 November 2026

This is the audit that established Trinity as the central development home. It records what was found, what was migrated, what was deliberately left in place, and what remains only a design.

## 1. Workspaces inspected

| Workspace | What it contains | State |
| --- | --- | --- |
| `unified-plugin-sdk/` in the development workspace | Phase 0 NXP header, compatibility adapter, demo plugin, harness, build scripts, assessment, proposal and runtime evidence | Not a Git repository. All useful files migrated here. |
| `EmblemWeave/` | The GPL-3.0-or-later EmblemWeave checkout, its egui launcher and the fefw-recomp runtime subtree | Branch `main`, commit `c302f0abc73c4d1afa13f75ae1462bbe4cacb058`. Native Trinity page added in the host tree; launcher rebuilt for the capture. One untracked build directory, preserved. Other worktrees and a stash exist and were not touched. |
| `X:\fefw-recomp-0.2.13` | Packaged Windows release, no source or Git metadata | Launcher replaced with a 0.2.13 build carrying Trinity; game runtime and data untouched. |
| `X:\ObeliskChamber-0.3.2` | Packaged Windows release, no source or Git metadata | Launcher replaced with a 0.3.2 build carrying Trinity; game runtime and data untouched. |
| `.tmp/upstream-fefw/` | Shallow clone of metrist38/fefw-recomp, current `master` | Used to inspect and integrate the Tauri launcher. A separate `v0.2.13` worktree was built with Trinity for the actual window. |
| `.tmp/upstream-oc/` | Shallow clone of xinthefreefallxai/ObeliskChamber, current `master` | Used to inspect, integrate and build the actual 0.3.2 Tauri window. |
| `X:\FCC Desktop` | Electron application used as visual reference | Design tokens and model-library layout inspected. No code copied. |

The host repositories keep their own branches, worktrees, stashes and recovery folders. No reset, clean, checkout or history rewrite was performed.

## 2. Material that was migrated

| Source | Destination | Reason |
| --- | --- | --- |
| `unified-plugin-sdk/include/nxp/nxp.h` | `include/nxp/nxp.h` | The public ABI is the foundation of the shared framework. |
| `unified-plugin-sdk/src/nxmod_adapter.cpp` | `hosts/compat/nxmod_adapter.cpp` | It is the only currently runtime-validated bridge to all three existing loaders. |
| `unified-plugin-sdk/examples/hello_panel/` | `examples/hello_panel/` | Minimal working example and the loader smoke test. |
| `unified-plugin-sdk/tests/host_test.cpp` | `tests/nxp_host_test.cpp` | Portable host harness. It now exercises both the demo and Trinity Core. |
| `unified-plugin-sdk/scripts/build-windows.ps1` | `tools/build-windows.ps1` | Reproducible Windows build path. |
| `unified-plugin-sdk/ASSESSMENT.md` | `docs/ASSESSMENT.md` | Technical assessment and verification ledger. |
| `unified-plugin-sdk/PROPOSAL.md` | `docs/PROPOSAL.md` | Maintainer-facing proposal. Not posted, not accepted. |
| `unified-plugin-sdk/docs/evidence/` | `docs/evidence/` | Real EmblemWeave F1 menu, panel capture and runtime log. |
| Launcher page prototype from the earlier Trinity work | `ui/`, `shared/`, `hosts/launchers/` | Shared catalog, prefix registry, host-specific launcher presentation. |
| Trinity brand work | `assets/brand/` | Authoritative logo supplied by the project owner. |

The migrated NXP files keep their `GPL-3.0-or-later` SPDX identifiers. The top-level repository license remains the MIT license established by the repository owner. See `THIRD_PARTY.md`.

## 3. Material that was deliberately not copied

| Material | Reason |
| --- | --- |
| The full EmblemWeave, fefw-recomp or ObeliskChamber repositories | Trinity is a shared framework, not a fork or replacement. Copying a host would duplicate its history, assets and unrelated changes. |
| Host game dumps, saves, logs, build products and binaries | Not source, potentially large or private, and not needed by the framework. |
| The packaged launchers from `X:\fefw-recomp-0.2.13` and `X:\ObeliskChamber-0.3.2` | Binary artifacts, not source. Their launcher executables were replaced for the page captures; game runtimes and data were not copied. |
| Generated files under `EmblemWeave/target/` and `_recovery/` | Build output and preserve-only working material. |
| FCC Desktop application code | Only its visual language informed the launcher surface. No code or assets were copied. |

## 4. Host API inventory

| Property | EmblemWeave | fefw-recomp | ObeliskChamber |
| --- | --- | --- | --- |
| Local source | Full checkout | Upstream clone, newer than the package | Upstream clone, newer than the package |
| Packaged version inspected | Development build from current source | 0.2.13 | 0.3.2 |
| `NXMOD_API_VERSION` | 4 in the phase 0 source; 6 in the installed runtime | 3 in the packaged 0.2.13; 6 on upstream master | 5 |
| Entry points | `nxmod_early`, `nxmod_init` | Same | Same |
| Panel API | `add_panel`, `panel_visible` | Absent in the packaged API 3 | Present; `open_list` shares the same table slot |
| Panel rendering | ImGui F1 menu, Advanced > Mods | Not available on API 3 | ImGui menu and overlay; the headless run registered the panel, which was not drawn |
| Frame callback | `on_frame` | `on_frame` | `on_frame` |
| File APIs | Raw host paths | Same | Same |
| Hook kinds | `inline`, `midhook`, `entryhook` | Same | Same |
| Unload | No; DLL stays mapped | Same | Same |
| NXP runtime evidence | Loaded, panel registered, settings persisted | Loaded headless on API 3 | Loaded headless on API 5; panel registered |

The fefw-recomp v0.2.13 tag and the current ObeliskChamber 0.3.2 source were built with Trinity and installed as launchers. The game runtimes and their API layouts were left unchanged.

## 5. Current repository components

Status was corrected after the 0.3.0 runtime runs; `COMPATIBILITY.md` is the authoritative matrix.

| Component | State | Evidence |
| --- | --- | --- |
| NXP ABI v1 | Implemented | Header compiles; harness exercises it |
| Compatibility adapter | Implemented | Loaded by EmblemWeave, fefw-recomp 0.2.13 and ObeliskChamber 0.3.2 |
| Trinity Core plugin 0.3.0 | Implemented in this repository | Built; loaded in all three game runtimes; registered a panel in EmblemWeave and ObeliskChamber |
| Trinity registry (`trinity.registry` v1) | Implemented | CTest `registry_state_machine` and `registry_cross_module`; a headless EmblemWeave run published, read and withdrew an example provider interface (`docs/evidence/emblemeweave-registry-runtime.log`) |
| Hello panel demo | Implemented | CTest harness |
| Manifest validator | Implemented | Python unit tests |
| Prefix classifier | Implemented in JavaScript | Node tests |
| Prefix classifier in C++ | Implemented inside Trinity Core | Registry check logs on init |
| Launcher catalog surface | Implemented and captured in actual fefw-recomp 0.2.13 and ObeliskChamber 0.3.2 windows | Tauri builds pass; captures are in `docs/evidence/` |
| EmblemWeave native launcher surface | Implemented in the host tree as a section of the Mods page | Captured from the 0.1.43 release launcher; drift tests pass |
| Native NXP host adapter | EmblemWeave's runtime serves `nxp.host`, `nxp.input`, `nxp.capture`, `nxp.render`, `nxp.notice` and `nxp.graphics` through its v6 `get_interface`; no host loads `nxp_get_plugin` yet | EmblemWeave `runtime/src/services/mod_nxp_*.cpp`; `docs/NXP.md` |
| Graphics compatibility analyzer | Implemented in `trinity-compat graphics FILE [--json]` for PE and ELF inspection | `src/compat/graphics.cpp`; CTest `graphics_compat` |
| Gameplay interface | Not designed beyond a boundary note | No gameplay claim |
| Linux x64 binary | Built; ELF/export checks and native `dlopen` harness pass | `docs/evidence/linux-host.txt` |
| Launcher drop-in discovery | Implemented in `integrations/launcher-plugins/` and in all three launchers | Drop-in runtime logs in `docs/evidence/` |

## 6. First implementation milestone

The first milestone is a repository that can produce a real plugin, validate its package, exercise it through the host harness, and load the same DLL in the one available runtime. The next milestone is a native EmblemWeave adapter that calls `nxp_get_plugin` without `nxmod_init`.

The launcher UI is deliberately not on the critical path for the ABI. It consumes the same catalog, but a launcher cannot prove runtime compatibility.

## 7. Preservation record

- The consolidation itself copied no host source. The EmblemWeave native page is a separate host-tree change; the `.tmp` launcher checkouts carry local Trinity integrations used for the captures.
- No host branch or stash was changed. A separate worktree was created at the fefw-recomp v0.2.13 tag for the build.
- The untracked `engine/fefw-recomp/runtime/build_full/` directory was left in place.
- The source assessment and proposal were retained verbatim apart from a migration banner and path corrections.
- The historical F1 menu, mod panel and runtime logs were preserved. The three launcher page images were replaced with actual window captures.
- The supplied logo is committed as `assets/brand/trinity.png` and is the only Trinity brand artwork used by the repository.

## 8. 0.2.0 update

- The plugin is versioned 0.2.0 and builds as `Trinity.dll` on Windows x64 and
  `libTrinity.so` on Linux x64.
- The Windows build loaded alongside the original Quicksave 1.0.0 and Turn
  Control 0.3.0 DLLs in the EmblemWeave development runtime. This is load/init
  evidence; no save, turn, facility or other gameplay action was exercised.
- The Linux build is a native ELF64 shared object, checked with `readelf` and
  `nm -D` and loaded by the native `nxp_host_test` harness. There is still no
  Linux game launcher in this workspace, so Linux gameplay remains unverified.
- EmblemWeave embeds the Windows payload and installs or updates only
  `TrinityCore` on first start. Three Rust tests cover install, version guard
  and settings preservation.
- The official-release helpers and the archive checksums are in `tools/` and
  `docs/INSTALL.md`.

## 9. 0.3.0 update

- The plugin is versioned 0.3.0 (`plugins/trinity_core/plugin.json` and the
  CMake project version) and still builds as `Trinity.dll` on Windows x64
  and `libTrinity.so` on Linux x64.
- NXP gained `nxp.host`, `nxp.nxmod`, `nxp.input`, `nxp.capture` and
  `nxp.render` beside the four original interfaces, and Trinity Core
  publishes the `trinity.registry` plugin-to-plugin interface registry.
- CTest registers fourteen cases on Windows and fifteen on Linux (the extra
  case is the Linux `registry_client_cache` regression), including the registry
  state machine, the separate-module registry harness, the ABI layout check, the
  input and capture host services and the API 3, 4, 5 and 6 adapter mappings.
- Launchers stage a drop-in payload through
  `integrations/launcher-plugins/`, and EmblemWeave hosts the catalog as a
  section of its Mods page rather than a separate page.
