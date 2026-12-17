#!/usr/bin/env python3
"""Build the two public Trinity plugin packages and their checksums.

    python tools/package_release.py --version 0.3.0 \
        --windows build/Trinity.dll --linux build-linux/libTrinity.so --out dist

The Windows archive is a ready-to-copy `TrinityCore` mod folder. The Linux
archive carries the native library, plugin manifest and public headers. Both
archives include the registry client source, install notes and compatibility
limits; the sidecar SHA256SUMS is what the installer and host release checks
verify.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import tarfile
import tempfile
import zipfile
from datetime import datetime, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def add_zip_tree(zipf: zipfile.ZipFile, src: Path, arc_root: str = "") -> None:
    for item in sorted(src.rglob("*")):
        if item.is_file():
            rel = item.relative_to(src).as_posix()
            zipf.write(item, f"{arc_root}{rel}" if arc_root else rel)


def add_tar_tree(tar: tarfile.TarFile, src: Path, arc_root: str = "") -> None:
    for item in sorted(src.rglob("*")):
        if item.is_file():
            rel = item.relative_to(src).as_posix()
            info = tar.gettarinfo(str(item), f"{arc_root}{rel}" if arc_root else rel)
            info.uid = info.gid = 0
            info.uname = info.gname = "root"
            info.mtime = int(os.environ.get("SOURCE_DATE_EPOCH", info.mtime))
            if item.suffix == ".so" or item.name == "trinity-compat":
                info.mode = 0o755
            with item.open("rb") as f:
                tar.addfile(info, f)


def stage_common(version: str, plugin_dir: Path) -> None:
    plugin_dir.mkdir(parents=True, exist_ok=True)
    shutil.copy2(ROOT / "plugins" / "trinity_core" / "plugin.json", plugin_dir / "plugin.json")
    (plugin_dir / "emblemweave.json").write_text(
        json.dumps(
            {
                "title": "Trinity Core",
                "author": "XiONDiGiTaL",
                "version": version,
                "description": "Shared NXP services for EmblemWeave, fefw-recomp and ObeliskChamber: host discovery, settings, a native panel, a frame hook and the trinity.registry plugin interface registry.",
                "source": "https://github.com/XiONDiGiTaL/Trinity",
            },
            indent=2,
        )
        + "\n",
        encoding="utf-8",
    )
    for name in ("README.md", "LICENSE"):
        src = ROOT / name
        if src.is_file():
            shutil.copy2(src, plugin_dir / name)
    docs = plugin_dir / "docs"
    docs.mkdir(exist_ok=True)
    for name in ("INSTALL.md", "COMPATIBILITY.md", "NXP.md", "REGISTRY.md",
                 "PREFIXES.md", "COMPAT.md", "LINUX-CODE-MODS.md"):
        src = ROOT / "docs" / name
        if src.is_file():
            shutil.copy2(src, docs / name)
    evidence = docs / "evidence"
    evidence.mkdir(exist_ok=True)
    for name in ("fefw-runtime.log", "mod-compat-runtime.log", "linux-host.txt"):
        src = ROOT / "docs" / "evidence" / name
        if src.is_file():
            shutil.copy2(src, evidence / name)

    # Plugin authors need the C headers; they do not need a compiler or SDK to
    # consume the prebuilt runtime. Package both headers on both platforms so a
    # Windows or Linux plugin can compile against the same installed contract.
    for relative in ("include/nxp/nxp.h", "include/trinity/registry.h",
                     "include/trinity/registry_client.h", "include/trinity/compat.h",
                     "include/trinity/compat_interface.h", "include/trinity/portable_mod.h",
                     "include/trinity/version.h", "src/registry_client.cpp"):
        src = ROOT / relative
        if src.is_file():
            dst = plugin_dir / relative
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src, dst)


def publish_service(binary: Path, data: bytes, version: str, abi_min: int, abi_max: int,
                    legacy_windows: bool = False) -> None:
    """A release must carry its services, release version and ABI marker.

    The original tested 0.3.0 Windows DLL predates the trinity.compat service
    and the version exports. It stays packageable as an explicitly labelled
    legacy payload; any newer build must carry every interface and the marker.
    """
    required = [b"trinity_get_interface"]
    if not legacy_windows:
        required += [b"trinity.compat", b"trinity_version_string",
                     b"trinity_abi_version", b"trinity_version_info"]
    for symbol in required:
        if symbol not in data:
            raise SystemExit(
                f"{binary} does not carry {symbol.decode()}; "
                "this release would not publish the required interface"
            )
    if legacy_windows:
        if version != "0.3.0" or b"trinity_version_string" in data:
            raise SystemExit("legacy Windows fallback is only valid for the original version 0.3.0 DLL")
    else:
        marker = f"TRINITY_CORE:version={version};abi={abi_min};".encode("ascii")
        if marker not in data:
            raise SystemExit(
                f"{binary} does not carry the version marker {marker.decode()}; "
                "build it from this version's source before packaging"
            )
    if abi_min != 1 or abi_max != 1:
        raise SystemExit("the packaged NXP ABI range must be 1-1 for this release")


def build_windows(version: str, dll: Path, out: Path, abi_min: int = 1, abi_max: int = 1) -> Path:
    data = dll.read_bytes()
    if data[:2] != b"MZ" or len(data) < 0x100:
        raise SystemExit(f"{dll} is not a PE image")
    pe = int.from_bytes(data[0x3c:0x40], "little")
    if pe + 26 > len(data) or data[pe:pe + 4] != b"PE\0\0":
        raise SystemExit(f"{dll} is not a Windows PE image")
    if int.from_bytes(data[pe + 4:pe + 6], "little") != 0x8664:
        raise SystemExit(f"{dll} is not an x86-64 Windows PE image")
    if int.from_bytes(data[pe + 22:pe + 24], "little") & 0x2000 == 0:
        raise SystemExit(f"{dll} is not a Windows DLL")
    if int.from_bytes(data[pe + 24:pe + 26], "little") != 0x20b:
        raise SystemExit(f"{dll} is not a 64-bit Windows PE image")
    legacy = b"trinity_version_string" not in data
    publish_service(dll, data, version, abi_min, abi_max, legacy_windows=legacy)
    archive = out / f"Trinity-v{version}-windows-x64.zip"
    with tempfile.TemporaryDirectory(prefix="trinity-win-") as tmp:
        root = Path(tmp) / "TrinityCore"
        stage_common(version, root)
        (root / "exefs").mkdir(exist_ok=True)
        shutil.copy2(dll, root / "exefs" / "Trinity.dll")
        with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as z:
            add_zip_tree(z, root, "TrinityCore/")
    return archive


def build_linux(version: str, so: Path, out: Path, compat: Path | None = None,
                abi_min: int = 1, abi_max: int = 1) -> Path:
    data = so.read_bytes()
    if data[:4] != b"\x7fELF" or len(data) < 20 or data[4] != 2 or int.from_bytes(data[18:20], "little") != 62:
        raise SystemExit(f"{so} is not a 64-bit x86-64 ELF shared object")
    if int.from_bytes(data[16:18], "little") != 3:
        raise SystemExit(f"{so} is not an ELF shared object")
    publish_service(so, data, version, abi_min, abi_max)
    if compat is not None and compat.read_bytes()[:4] != b"\x7fELF":
        raise SystemExit(f"{compat} is not an ELF executable")
    archive = out / f"Trinity-v{version}-linux-x64.tar.gz"
    with tempfile.TemporaryDirectory(prefix="trinity-linux-") as tmp:
        root = Path(tmp) / "TrinityCore"
        stage_common(version, root)
        (root / "lib").mkdir(exist_ok=True)
        shutil.copy2(so, root / "lib" / "libTrinity.so")
        if compat is not None:
            tools = root / "tools"
            tools.mkdir(exist_ok=True)
            shutil.copy2(compat, tools / "trinity-compat")
        # Linux port authors need the POSIX shim headers; Windows builds keep the SDK headers.
        for relative in ("include/trinity/win32_compat/windows.h", "include/trinity/win32_compat/bcrypt.h"):
            src = ROOT / relative
            if src.is_file():
                dst = root / relative
                dst.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(src, dst)
        with tarfile.open(archive, "w:gz") as tar:
            add_tar_tree(tar, root, "TrinityCore/")
    return archive


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--version", required=True)
    ap.add_argument("--windows", required=True, type=Path)
    ap.add_argument("--linux", type=Path, default=None, help="optional; its archive is skipped when absent")
    ap.add_argument("--compat", type=Path, default=None, help="optional Linux trinity-compat tool for the Linux archive")
    ap.add_argument("--out", default="dist", type=Path)
    args = ap.parse_args()

    manifest = json.loads((ROOT / "plugins" / "trinity_core" / "plugin.json").read_text(encoding="utf-8"))
    if manifest.get("version") != args.version:
        raise SystemExit(f"plugin.json says {manifest.get('version')}, package says {args.version}")
    if manifest.get("entry", {}).get("windows") != "Trinity.dll":
        raise SystemExit("plugin.json does not name Trinity.dll")
    if manifest.get("entry", {}).get("linux") != "libTrinity.so":
        raise SystemExit("plugin.json does not name libTrinity.so")
    if not args.windows.is_file():
        raise SystemExit("the Windows DLL is required")
    if args.linux is not None and not args.linux.is_file():
        raise SystemExit(f"{args.linux} is not there")
    if args.compat is not None and args.linux is None:
        raise SystemExit("--compat needs --linux")
    if args.compat is not None and not args.compat.is_file():
        raise SystemExit(f"{args.compat} is not there")

    args.out.mkdir(parents=True, exist_ok=True)
    abi = manifest.get("abi") if isinstance(manifest.get("abi"), dict) else {}
    abi_min = int(abi.get("min", 1))
    abi_max = int(abi.get("max", 1))
    win = build_windows(args.version, args.windows, args.out, abi_min, abi_max)
    archives = [win]
    if args.linux is not None:
        archives.append(build_linux(args.version, args.linux, args.out, args.compat, abi_min, abi_max))
    sums = args.out / "SHA256SUMS"
    # Write LF explicitly: the checksum file is consumed by both Windows and
    # Linux, and CRLF makes `sha256sum -c` fail on native Linux.
    sums.write_bytes(("\n".join(f"{sha256(p)}  {p.name}" for p in archives) + "\n").encode("utf-8"))
    metadata = {
        "version": args.version,
        "tag": f"v{args.version}",
        "repository": "https://github.com/XiONDiGiTaL/Trinity",
        "built_utc": datetime.now(timezone.utc).replace(microsecond=0).isoformat(),
        "architectures": ["windows-x64", "linux-x64"] if args.linux is not None else ["windows-x64"],
        "abi": manifest.get("abi"),
        "artifacts": [
            {
                "name": p.name,
                "bytes": p.stat().st_size,
                "sha256": sha256(p),
            }
            for p in archives
        ],
    }
    (args.out / "release.json").write_text(json.dumps(metadata, indent=2) + "\n", encoding="utf-8")
    print(sums.read_text(encoding="utf-8"), end="")
    print(args.out / "release.json")


if __name__ == "__main__":
    main()
