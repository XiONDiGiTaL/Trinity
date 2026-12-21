# Three-launcher package discovery reference

This directory contains the shared package-discovery implementation and synchronized host patches maintained for EmblemWeave, fefw-recomp and ObeliskChamber. It is an internal maintenance reference for keeping those three integrations consistent, not a tutorial or reusable integration kit for unrelated launchers.

## Ownership

Each launcher keeps its own startup, update, mods-directory and UI implementation. The discovery helper only identifies a Trinity package beside the launcher and stages it into that launcher's existing runtime mods directory. The game runtime remains responsible for loading the native module.

| Launcher | Runtime mods folder | Staged package |
| --- | --- | --- |
| EmblemWeave | `data/play/mods` or its user profile equivalent | `TrinityCore` |
| fefw-recomp | `<install>/mods` | `TrinityCore` |
| ObeliskChamber | `<install>/mods` | `TrinityCore` |

EmblemWeave maintains its native implementation in `apps/emblemweave/src/trinity_bundle.rs`. The Tauri launcher adapters and patches are kept here only to synchronize the two supported Tauri integrations.

## Shared behavior

- Resolve the same documented package placements across the three launchers.
- Select the platform-matching artifact: Windows `Trinity.dll`, Linux `libTrinity.so`.
- Preserve `.nxp-settings.ini` and player-added files.
- Do not downgrade a newer installed package.
- Use an atomic staging operation so a failed copy cannot leave a truncated runtime module.
- Never load plugin code in the launcher process.

## Mod classification

`mod_compat.rs` mirrors EmblemWeave's `apps/emblemweave/src/modclass.rs`; `tools/mod_compat.py` provides the matching Python implementation. `EmblemWeave/tools/check_mod_compat.py --trinity PATH` (or `TRINITY_ROOT`) checks that these copies remain synchronized. EmblemWeave's CI runs it against this repository's `main` branch. Trinity's CI runs `tools/check_emblemweave_compat.py`, which checks out the latest EmblemWeave `main` and retries a failing check for a short grace period so a simultaneous push to EmblemWeave does not cause a false failure. It refuses to update a checkout with modified tracked files. This classification code is shared maintenance for the three projects and does not load or execute a mod.

## Synchronization and validation

`integrations/sync-trinity.ps1` synchronizes the shared launcher-facing catalog and prefix data into the fefw-recomp and ObeliskChamber checkouts, and copies `shared/catalog.json` and `shared/prefixes.json` into EmblemWeave's embedded `trinity_catalog.json` and `trinity_prefixes.json`. Pass `-Check` to compare all three mirrors with the canonical shared files without writing; it exits non-zero on drift. EmblemWeave's embedded copies intentionally hold the stable `0.3.0` snapshot at pinned commit `a74e9bd4cf10b34f1583f0c1b930ae104f09b6d1` while Trinity `main` carries unreleased metadata; refresh them with this script only when release preparation updates that snapshot. EmblemWeave's tests compare its embedded catalog and prefixes with the pinned commit, and its CI runs the mod-classification mirror check against `main`.

## Prepared patches

Patches under `integrations/patches/` are isolated synchronization artifacts for the named repositories, not instructions for other projects. Each patch is recorded in `integrations/patches/bases.json`; `python tools/check_patches.py` fetches the recorded base, checks out the files the patch touches and runs `git apply --check`, and fails when the guide named by `documented_in` does not name the same commit.

| Patch | Recorded base |
| --- | --- |
| `emblemweave-plugin-discovery.patch` | EmblemWeave `14acd796^`, `7652aaf24ebd04480dcca75eb577bbb8cd353381` |
| `fefw-launcher.patch` | fefw-recomp `v0.2.13`, `bab923d981d867c72883be132410f9fc16d17c67` |
| `fefw-launcher-plugin-discovery.patch` | fefw-recomp `v0.2.13`, `bab923d981d867c72883be132410f9fc16d17c67` |
| `obelisk-launcher.patch` | ObeliskChamber `v0.3.2`, `37a5718ac540c2ca4f888b2fbfde7f95c07036ca` |
| `obelisk-launcher-plugin-discovery.patch` | ObeliskChamber `v0.3.2`, `37a5718ac540c2ca4f888b2fbfde7f95c07036ca` |

Update this reference only when the three supported launcher implementations or their shared synchronization process changes. Do not add instructions for unrelated hosts.