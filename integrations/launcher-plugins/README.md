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

`mod_compat.rs` mirrors EmblemWeave's `apps/emblemweave/src/modclass.rs`; `tools/mod_compat.py` provides the matching Python implementation. `EmblemWeave/tools/check_mod_compat.py` checks that these copies remain synchronized. This classification code is shared maintenance for the three projects and does not load or execute a mod.

## Synchronization and validation

`integrations/sync-trinity.ps1` synchronizes the shared launcher-facing catalog and prefix data into the fefw-recomp and ObeliskChamber checkouts. EmblemWeave maintains its corresponding embedded copies in its own repository.

The patch checker validates the recorded base revisions and ensures that the prepared host patches still apply. Treat patches as synchronization artifacts for the named repositories, not as generic instructions for another project.

Update this reference only when the three supported launcher implementations or their shared synchronization process changes. Do not add instructions for unrelated hosts.