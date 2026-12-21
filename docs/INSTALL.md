# Install Trinity 0.4.0

End users do not need Visual Studio, CMake, a compiler, an SDK or any other
development tool. Use the published archives or the installer below. The 0.4.0
payload is release-ready in source and adds the NxModApi 7 notice adapter and
notice example plugin; v0.3.0 is the latest published release, and its binaries
predate the notice implementation.

Trinity is maintained for three launchers only: EmblemWeave, fefw-recomp and ObeliskChamber. This document covers their existing installation paths; it is not a guide for unrelated applications to incorporate Trinity.

## Official release assets

| Platform | Archive | Payload |
| --- | --- | --- |
| Windows x64 | `Trinity-v0.4.0-windows-x64.zip` | `TrinityCore/exefs/Trinity.dll`, `TrinityCore/examples/notice_demo/NxpNoticeDemo.dll`, `TrinityCore/examples/notice_demo/plugin.json` |
| Linux x64 | `Trinity-v0.4.0-linux-x64.tar.gz` | `TrinityCore/lib/libTrinity.so`, `TrinityCore/examples/notice_demo/libNxpNoticeDemo.so`, `TrinityCore/examples/notice_demo/plugin.json` |

Both archives also carry the plugin-author files inside `TrinityCore`: `include/nxp/nxp.h`, `include/trinity/registry.h`, `include/trinity/registry_client.h`, `src/registry_client.cpp`, `plugin.json` and the public docs under `docs/`. The notice demo is packaged under `examples/notice_demo/` and is not loaded automatically alongside Trinity Core.

`SHA256SUMS` sits beside the archives. The install helper downloads that file
first and refuses an archive whose SHA-256 does not match:

```bash
curl -fLO https://github.com/XiONDiGiTaL/Trinity/releases/download/v0.4.0/SHA256SUMS
sha256sum -c SHA256SUMS
```

If the v0.4.0 release has not been published yet, use version 0.3.0 for the
currently available archive.

## Drop-in install: launcher root or plugins/

Launchers that include the discovery integration accept a payload beside their
own executable. Place the DLL in either place:

```text
<launcher>\Trinity.dll
<launcher>\plugins\Trinity.dll
```

A package folder also works:

```text
<launcher>\TrinityCore\exefs\Trinity.dll
<launcher>\TrinityCore\plugin.json
<launcher>\plugins\TrinityCore\exefs\Trinity.dll
<launcher>\plugins\TrinityCore\plugin.json
```

The launcher stages the payload into the game runtime's existing mods folder
and never loads the DLL itself. The runtime loads it on Play through its normal
code-mod loader.

| Host | Drop-in locations | Staged to |
| --- | --- | --- |
| EmblemWeave | `Trinity.dll`, `plugins\Trinity.dll` | `data\play\mods\TrinityCore\exefs\Trinity.dll` |
| fefw-recomp | `<install>\Trinity.dll`, `<install>\plugins\Trinity.dll` | `<install>\mods\TrinityCore\exefs\Trinity.dll` |
| ObeliskChamber | `<install>\Trinity.dll`, `<install>\plugins\Trinity.dll` | `<install>\mods\TrinityCore\exefs\Trinity.dll` |

A bare DLL is enough; `plugin.json` is copied when supplied. An installed newer
version is not downgraded by an older package, and `.nxp-settings.ini` is
preserved. Each launcher retains its own installation and update implementation.

This path was verified on all three hosts on 25 November 2026: root and
`plugins/` placements (including a nested `TrinityCore/exefs` package) restored
the 0.2.0 payload, and each game runtime logged `Trinity Core 0.2.0 on
<host>`. The 0.3.0 registry build was loaded later by the installed EmblemWeave
runtime in a headless provider/consumer run; it has not yet been loaded by the
fefw-recomp or ObeliskChamber game runtimes. See
[COMPATIBILITY](COMPATIBILITY.md) section 2d. A second EmblemWeave install also
staged a root DLL. With a generated valid INI that reuses the first install's
game dump, its runtime loaded Trinity on API 4. Its shader cache was empty, so
translated draws were skipped; that is not a visual result.

## fefw-recomp and ObeliskChamber

The public helper is dependency-free Python 3 and installs only
`<host>/mods/TrinityCore`:

```powershell
python Trinity/tools/install_trinity.py --host-dir "C:\path\to\fefw-recomp" --version 0.4.0
python Trinity/tools/install_trinity.py --host-dir "C:\path\to\ObeliskChamber" --version 0.4.0
```

It downloads from the official GitHub release, verifies the archive against
`SHA256SUMS`, rejects absolute or traversal paths, and keeps an installed newer
version unless `--force` is passed. A local archive can be used for an offline
installation; the checksum file is still mandatory:

```powershell
python Trinity/tools/install_trinity.py --archive .\Trinity-v0.4.0-windows-x64.zip --checksums .\SHA256SUMS --mods-dir .\mods
```

The fefw-recomp 0.2.13 runtime is `NxModApi` 3, so it installs and runs the
plugin headless: settings, files and frame work, but no panel. ObeliskChamber
0.3.2 is API 5; the prepared runtime loaded the same payload, registered the
panel and reached the first frame headless, without drawing or interacting with
it. Current fefw-recomp `v0.7.0-beta.1`/master and ObeliskChamber `v0.5.0`/master
headers are API 6 but neither exposes an NxModApi 7 `notice` callback or native
`nxp.notice` table, so the notice demo falls back to logging there; on-screen
notices require a native host runtime change. See
[COMPATIBILITY.md](COMPATIBILITY.md) before claiming a panel, notice or gameplay
result in either host.

## EmblemWeave

EmblemWeave builds that contain this integration first look for a drop-in
package beside `EmblemWeave.exe` or under `plugins/`. If one is present, it is
staged into the same runtime folder and takes precedence over the embedded
release. Otherwise the launcher embeds the Windows payload. On first start it
writes:

```text
%APPDATA%\EmblemWeave\play\mods\TrinityCore\exefs\Trinity.dll
%APPDATA%\EmblemWeave\play\mods\TrinityCore\plugin.json
%APPDATA%\EmblemWeave\play\mods\TrinityCore\emblemweave.json
```

A portable copy uses `data\play\mods\TrinityCore` instead. The version in
`plugin.json` is compared with the embedded version; an older install or a
missing payload is replaced, an equal or newer install is kept, and
`.nxp-settings.ini` is never removed. The existing runtime DLL loader then
starts it on Play. No other mod folder, hook site or loader path is changed.

Manual installation is the same folder copied under `data/play/mods`. Use the
canonical `Trinity.dll` name; Windows is case-insensitive, but release packages
must not rely on that. A drop-in DLL is version-checked the same way: an older
package does not replace a newer installed copy, and the settings file is left
alone.

### Updating from EmblemWeave's Mods page

EmblemWeave builds that include this integration put Trinity Core in an
expandable section of the Mods page. **Check for updates** reads the official GitHub `releases/latest`
endpoint; it does not use a hardcoded version. The **Update** or **Reinstall**
action downloads the Windows x64 runtime archive even when the launcher itself
runs on Linux, because the game executable is the Windows runtime under Proton.
The launcher then:

- verifies the archive against the release's `SHA256SUMS` and GitHub's asset
  digest before extraction;
- rejects absolute paths, traversal, links and files outside the known
  `TrinityCore/` payload;
- keeps `.nxp-settings.ini` and other user-created files;
- stages the new folder, moves the old one to `mods-removed`, and restores it if
  the replacement or final verification fails;
- refuses a downgrade or an update while the game is running.

The version in the section is the manifest version on disk. The runtime
indicator is separate: it reports whether the last game log shows the DLL
loaded, Trinity initialized, the registry came online and the panel was
registered. A file check is not gameplay evidence. See the host's
[docs/TRINITY.md](https://github.com/XiONDiGiTaL/EmblemWeave/blob/main/docs/TRINITY.md)
for the UI and recovery details; the updater's release asset selection and
checksum rules are implemented in `apps/emblemweave/src/trinity_update.rs`.

## Existing launcher package handling

The three supported launchers may bundle a verified payload in their own release when required for offline operation:

```bash
python Trinity/tools/install_trinity.py --version 0.4.0 --platform windows-x64 \
  --bundle vendor/trinity
```

This verifies the official archive and stages only `TrinityCore/`; it does not
write to a host profile. The launcher copies that folder into its existing bundled mods location
(for example `mods/` for fefw-recomp or ObeliskChamber, or `data/play/mods/`
for EmblemWeave). At first run, compare `plugin.json` with the installed copy,
write the payload if the installed copy is older or absent, and keep the user's
settings. Pin the release version and checksum in the host build; do not fetch a
floating `latest` during startup.

## Linux

The Linux archive is a native x86-64 shared object, not a renamed Windows DLL.
A native host loads it with `dlopen` and resolves `nxp_get_plugin`; the NXMod
compatibility adapter also exports `nxmod_init` and `nxmod_shutdown` for an
ABI-compatible loader. There is no Linux GUI game launcher in the validation
environment, so the verified Linux level is build, ELF/export inspection and a
native `dlopen` harness (including notice forwarding, concurrency, fallback and
shutdown), not gameplay or visual notice rendering. Lua/Python hosts are not
supported by this binary.

## Known limits

- The Windows plugin was loaded by the installed EmblemWeave 0.1.43 runtime and
  the prepared fefw-recomp 0.2.13 runtime with `Quicksave`
  1.0.0 and `Turn Control` 0.3.0; that proves loading and initialization, not
  gameplay. The EmblemWeave payload was supplied as a drop-in beside the
  launcher and staged by the launcher, not embedded at build time.
- Those two mods target `NxModApi` directly. They do not load through Trinity's
  NXP adapter; they coexist with Trinity under the same host loader.
- The fefw-recomp run was headless on API 3, so Trinity had no panel and no
  save, turn or facility action was exercised. Quicksave reported that it could
  not find the save folder in that profile.
- An ObeliskChamber 0.3.2 game runtime was prepared for a headless run. The
  same binary loaded on API 5 with Quicksave and Turn Control, and Trinity
  registered its panel; the panel was not drawn and no gameplay was exercised.
- The Trinity panel registers, but a windowed capture of the panel is still
  pending.
- A live native Linux EmblemWeave window copy was checked on 21 December 2026:
  its API 7 run rendered the notice demo's cards on the title screen, and an
  API 6 host-surface copy logged the fallback with no card. The panel, gameplay
  past the title screen and ObeliskChamber/fefw-recomp on-screen notices remain
  unverified; those hosts log the fallback. See COMPATIBILITY.md section 2f.
- No gameplay hooks, guest memory access or save behavior are added by Trinity.
