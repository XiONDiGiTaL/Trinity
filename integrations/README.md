# Vendoring the shared launcher surface

`trinity-ui.js`, `trinity.css`, `prefix-core.mjs`, `catalog.json` and
`prefixes.json` are kept in `Trinity/ui` and `Trinity/shared`. The two Tauri
launchers vendor them under `launcher/src/trinity/` so a release build does not
read outside its own project root. EmblemWeave keeps compiled-in snapshots of
`catalog.json` and `prefixes.json` in `apps/emblemweave/src/pages/`.

From the repository root:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Trinity/integrations/sync-trinity.ps1
```

The script takes optional `-FefwRoot`, `-ObeliskRoot` and `-EmblemWeaveRoot`
paths; by default it looks for sibling checkouts named `fefw-recomp`,
`ObeliskChamber` and `EmblemWeave`. It copies only the shared files and the host
adapters, updates EmblemWeave's embedded catalog and prefix snapshots, and
prints the changed paths.

Pass `-Check` to compare existing mirrors with the working-tree shared files
without writing; it exits non-zero when one differs. EmblemWeave's embedded
snapshots are intentionally pinned to the stable `0.3.0` commit
`a74e9bd4cf10b34f1583f0c1b930ae104f09b6d1` and are checked by EmblemWeave's own
tests, so `-Check` skips them by default. Pass `-IncludeEmblemWeave` with
`-Check` to compare them against the working tree when preparing a snapshot
update.

The checked-in host patches in `integrations/patches/` own the navigation entry,
the imports and the locale keys, so re-running the sync cannot silently add a
second page. Apply the matching patch with `git apply` before the sync:

- `fefw-launcher.patch` for fefw-recomp launcher 0.2.13.
- `obelisk-launcher.patch` for ObeliskChamber launcher 0.3.2.

The patches were generated from local clones at the commits recorded in
`integrations/patches/bases.json` and each host's `INTEGRATION.md`. If the host
has moved, apply the same edits by hand. The host repositories themselves have
not been modified.

The EmblemWeave adapter is native Rust and embeds the snapshots at compile time,
so it has no runtime dependency on this folder.

`tests/test_sync_trinity.ps1` creates fixture launcher checkouts and checks the
aligned, drift, pinned EmblemWeave skip and repair paths. The `Launcher patches`
workflow runs it on Linux with PowerShell.
