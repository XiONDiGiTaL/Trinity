# Installing Trinity in the supported launchers

Trinity is a shared component of EmblemWeave, fefw-recomp and ObeliskChamber. End users should use the installation or update path provided by the relevant launcher or its official project instructions. This document covers only those three projects; it is not a guide for unrelated applications to incorporate Trinity.

The latest published Trinity release is 0.3.0. The 0.4.0 source and package changes are being prepared for a later release and are not published yet. Do not use a development artifact as though it were an official release.

## Release artifacts

| Platform | Archive | Runtime payload |
| --- | --- | --- |
| Windows x64 | `Trinity-v<version>-windows-x64.zip` | `TrinityCore/exefs/Trinity.dll` |
| Linux x64 | `Trinity-v<version>-linux-x64.tar.gz` | `TrinityCore/lib/libTrinity.so` |

The archives include the shared plugin headers, manifest, public documentation and examples. The notice demo is an example plugin and is not loaded automatically with Trinity Core. `SHA256SUMS` and `release.json` accompany an official release; verify the archive checksum before extracting it.

The Windows DLL and Linux ELF shared object are different binaries. Never rename one to produce the other.

`SHA256SUMS` sits beside the archives. The install helper downloads that file first and refuses an archive whose SHA-256 does not match. After checksum verification, `tools/install_trinity.py` checks every archive path before extraction. It rejects absolute paths, `..` traversal, drive or colon paths, duplicate entries (compared case-insensitively so Windows and Linux cannot disagree), symlinks, hardlinks and special files. It also enforces per-member and total size limits. Before changing the target, installation preflights the whole payload and refuses any symlink in it; it then copies over the existing folder without removing `.nxp-settings.ini` or other player-added files. A failed archive check stops the install with an explicit error.

## EmblemWeave

EmblemWeave integrates Trinity into its own Mods and play-mod workflow. Its launcher selects the platform-appropriate runtime artifact and stages it in the existing mod directory. Use EmblemWeave's in-app installation/update path when available. The launcher owns version selection, checksum validation and preservation of user settings.

For native Linux, the runtime artifact must be the Linux ELF build. The Windows DLL is not loadable by the native Linux runtime. Proton/Wine behavior must follow the actual game execution backend and must not be inferred solely from the launcher operating system.

## fefw-recomp and ObeliskChamber

These launchers retain their own API 6 host implementations. Their Trinity integration uses the shared compatibility adapter's API 6 path; they do not need to upgrade to NxModApi 7 to continue using Trinity.

Where a launcher's current installation flow uses the repository helper, it installs only the Trinity package into that launcher's existing mods directory:

```powershell
python Trinity/tools/install_trinity.py --host-dir "C:\path\to\fefw-recomp" --version <published-version>
python Trinity/tools/install_trinity.py --host-dir "C:\path\to\ObeliskChamber" --version <published-version>
```

Use a published version and its matching checksum file. Do not point end users at an unpublished 0.4.0 development artifact. Preserve the existing settings file and installed package when it is newer than the package being offered.

## Optional capabilities

Trinity does not manufacture host functionality. An optional interface is available only when the runtime implements it.

In particular, the NxModApi 7 `notice` callback is currently an EmblemWeave capability. fefw-recomp and ObeliskChamber remain on API 6 and do not expose an equivalent native notice service. Trinity therefore reports `nxp.notice` as unavailable on those hosts and plugins fall back to the host log. No API 7 upgrade is required for their existing Trinity integration.

## Troubleshooting

| Symptom | Explanation |
| --- | --- |
| Trinity is not listed | Check that the launcher installed the package into its expected mod location and that the runtime platform matches the artifact. |
| Module fails to load | Check the launcher/runtime log, package checksum and platform binary. |
| A panel is unavailable | The host may not provide the required panel slot or may be running an older runtime API. |
| On-screen notices do not appear | `nxp.notice` is optional. fefw-recomp and ObeliskChamber currently use the logging fallback. |
| An update appears to do nothing | Native modules are not unloaded during a session; restart the game runtime after updating. |

## Verification boundaries

A successful package copy does not prove that the runtime loaded Trinity. A load does not prove that a panel rendered or that a plugin worked during gameplay. See [COMPATIBILITY.md](COMPATIBILITY.md) for the exact evidence and limitations for each of the three launchers.