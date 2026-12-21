#!/usr/bin/env python3
"""Verify a published Trinity release from its live GitHub assets.

The release workflow downloads the release metadata and uploaded assets with
gh, then runs this script. It checks that the release is public, that the
uploaded asset list, sizes and GitHub digests match the downloads, that
SHA256SUMS and release.json agree with the archives, that both archives have
the expected layout and binary markers, and that packaged Markdown docs do not
carry stale release-status text.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import re
import stat
import sys
import tarfile
import zipfile
from datetime import datetime, timedelta
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from tools.validate_plugin import validate

ABI_MIN = 1
ABI_MAX = 1
NXMOD_API = 7
NOTICE_DEMO_ID = "org.trinity.notice-demo"
REPOSITORY_URL = "https://github.com/XiONDiGiTaL/Trinity"

COMMON_REQUIRED = (
    "plugin.json",
    "emblemweave.json",
    "README.md",
    "LICENSE",
    "docs/INSTALL.md",
    "docs/COMPATIBILITY.md",
    "include/nxp/nxp.h",
    "include/trinity/registry.h",
    "include/trinity/compat.h",
    "src/registry_client.cpp",
)
WINDOWS_REQUIRED = (
    "exefs/Trinity.dll",
    "examples/notice_demo/plugin.json",
    "examples/notice_demo/NxpNoticeDemo.dll",
)
LINUX_REQUIRED = (
    "lib/libTrinity.so",
    "examples/notice_demo/plugin.json",
    "examples/notice_demo/libNxpNoticeDemo.so",
    "tools/trinity-compat",
)
CORE_SYMBOLS = (
    b"trinity_get_interface",
    b"trinity.compat",
    b"trinity_version_string",
    b"trinity_abi_version",
    b"trinity_version_info",
    b"nxp.notice",
    b"nxmod_init",
    b"nxmod_shutdown",
    b"nxp_get_plugin",
)
DEMO_SYMBOLS = (b"nxp_get_plugin", b"nxmod_init", b"nxp.notice")

LATEST_PUBLISHED_RE = re.compile(
    r"\blatest\s+published\s+(?:Trinity\s+)?release\b[^\d]{0,120}?v?(\d+\.\d+\.\d+)\b",
    re.IGNORECASE,
)
LATEST_RELEASE_RE = re.compile(
    r"\blatest\s+(?:stable\s+)?release\s*(?:is\b|:)?\s*[*_`\[]*(?:Trinity\s+)?v?(\d+\.\d+\.\d+)\b",
    re.IGNORECASE,
)
STALE_RELEASE_PATTERNS = (
    (
        re.compile(
            r"\bnot\s+yet\s+(?:tagged|published|released)(?:\s+or\s+(?:tagged|published|released))?\b",
            re.IGNORECASE,
        ),
        "says the release is not yet tagged, published, or released",
    ),
    (
        re.compile(r"\bnot\s+(?:tagged|published|released)\s+yet\b", re.IGNORECASE),
        "says the release is not yet tagged, published, or released",
    ),
    (
        re.compile(
            r"\b(?:v?\d+\.\d+\.\d+|the\s+release|this\s+release|release)\b[^.\n]{0,80}?\bhas\s+not\s+(?:yet\s+)?been\s+(?:tagged|published|released)(?:\s+yet)?\b",
            re.IGNORECASE,
        ),
        "says the release has not yet been tagged, published, or released",
    ),
    (
        re.compile(r"\bbeing\s+prepared\s+for\s+a\s+(?:later|future)\s+release\b", re.IGNORECASE),
        "says the release is still being prepared",
    ),
    (
        re.compile(
            r"\bunpublished\s+(?:v?\d+\.\d+\.\d+\s+)?(?:development\s+)?(?:artifact|build|package|release)\b",
            re.IGNORECASE,
        ),
        "calls a release artifact unpublished",
    ),
)


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def _line_snippet(text: str, position: int) -> str:
    start = text.rfind("\n", 0, position) + 1
    end = text.find("\n", position)
    if end == -1:
        end = len(text)
    line = text[start:end].strip()
    return line if len(line) <= 160 else line[:157] + "..."


def _line_number(text: str, position: int) -> int:
    return text.count("\n", 0, position) + 1


def stale_release_text(text: str, version: str) -> list[tuple[int, str]]:
    """Return (line, message) findings for stale release-status wording."""
    findings: list[tuple[int, str]] = []
    for match in LATEST_PUBLISHED_RE.finditer(text):
        found = match.group(1)
        if found != version:
            findings.append(
                (
                    _line_number(text, match.start()),
                    f"latest published release names {found}, expected {version}: "
                    f"{_line_snippet(text, match.start())}",
                )
            )
    for match in LATEST_RELEASE_RE.finditer(text):
        found = match.group(1)
        if found != version:
            findings.append(
                (
                    _line_number(text, match.start()),
                    f"latest release names {found}, expected {version}: "
                    f"{_line_snippet(text, match.start())}",
                )
            )
    for pattern, description in STALE_RELEASE_PATTERNS:
        for match in pattern.finditer(text):
            findings.append(
                (
                    _line_number(text, match.start()),
                    f"{description}: {_line_snippet(text, match.start())}",
                )
            )
    return findings


def _safe_archive_path(name: str) -> bool:
    if not name or "\\" in name or name.startswith("/") or re.match(r"^[A-Za-z]:", name):
        return False
    return all(part not in ("", ".", "..") for part in name.split("/"))


def _check_timestamp(value: object, label: str, fail) -> None:
    if not isinstance(value, str) or not value:
        fail(f"{label} is missing")
        return
    try:
        parsed = datetime.fromisoformat(value.replace("Z", "+00:00"))
    except ValueError:
        fail(f"{label} {value!r} is not an ISO 8601 timestamp")
        return
    if parsed.tzinfo is None or parsed.utcoffset() != timedelta(0):
        fail(f"{label} {value!r} is not a UTC timestamp")


def _is_pe_x64_dll(data: bytes) -> bool:
    if len(data) < 0x100 or data[:2] != b"MZ":
        return False
    pe = int.from_bytes(data[0x3c:0x40], "little")
    if pe + 26 > len(data) or data[pe:pe + 4] != b"PE\0\0":
        return False
    if int.from_bytes(data[pe + 4:pe + 6], "little") != 0x8664:
        return False
    if int.from_bytes(data[pe + 22:pe + 24], "little") & 0x2000 == 0:
        return False
    if int.from_bytes(data[pe + 24:pe + 26], "little") != 0x20b:
        return False
    return True


def _is_elf_x64(data: bytes, shared: bool) -> bool:
    if len(data) < 20 or data[:4] != b"\x7fELF" or data[4] != 2 or data[5] != 1:
        return False
    expected_type = 3 if shared else 2
    if int.from_bytes(data[16:18], "little") != expected_type:
        return False
    return int.from_bytes(data[18:20], "little") == 62


def _check_bytes_present(name: str, data: bytes, symbols: tuple[bytes, ...], fail) -> None:
    for symbol in symbols:
        if symbol not in data:
            fail(f"{name} does not carry {symbol.decode('ascii', 'replace')}")


def _validate_manifest(platform: str, rel: str, manifest: object, version: str, fail) -> dict | None:
    full = f"TrinityCore/{rel}"
    if rel in ("plugin.json", "examples/notice_demo/plugin.json"):
        for error in validate(manifest, None):
            fail(f"{platform} archive {full} is invalid: {error}")
    if not isinstance(manifest, dict):
        if rel == "emblemweave.json":
            fail(f"{platform} archive {full} must be a JSON object")
        return None
    if rel == "plugin.json":
        if manifest.get("version") != version:
            fail(f"{platform} archive {full} says version {manifest.get('version')!r}, expected {version}")
        entry = manifest.get("entry") if isinstance(manifest.get("entry"), dict) else {}
        if entry.get("windows") != "Trinity.dll":
            fail(f"{platform} archive {full} entry.windows is not Trinity.dll")
        if entry.get("linux") != "libTrinity.so":
            fail(f"{platform} archive {full} entry.linux is not libTrinity.so")
        capabilities = manifest.get("capabilities")
        if not isinstance(capabilities, list) or "nxp.notice" not in capabilities:
            fail(f"{platform} archive {full} does not declare nxp.notice")
        if manifest.get("abi") != {"min": ABI_MIN, "max": ABI_MAX}:
            fail(f"{platform} archive {full} ABI is {manifest.get('abi')!r}, expected {ABI_MIN}-{ABI_MAX}")
    elif rel == "emblemweave.json":
        for key in ("title", "author", "description", "source"):
            if not isinstance(manifest.get(key), str) or not manifest.get(key, "").strip():
                fail(f"{platform} archive {full} {key} must be a non-empty string")
        if manifest.get("version") != version:
            fail(f"{platform} archive {full} says version {manifest.get('version')!r}, expected {version}")
    elif rel == "examples/notice_demo/plugin.json":
        if manifest.get("id") != NOTICE_DEMO_ID:
            fail(f"{platform} archive {full} id is {manifest.get('id')!r}, expected {NOTICE_DEMO_ID}")
        entry = manifest.get("entry") if isinstance(manifest.get("entry"), dict) else {}
        if entry.get("windows") != "NxpNoticeDemo.dll":
            fail(f"{platform} archive {full} entry.windows is not NxpNoticeDemo.dll")
        if entry.get("linux") != "libNxpNoticeDemo.so":
            fail(f"{platform} archive {full} entry.linux is not libNxpNoticeDemo.so")
        capabilities = manifest.get("capabilities")
        if not isinstance(capabilities, list) or "nxp.notice" not in capabilities:
            fail(f"{platform} archive {full} does not declare nxp.notice")
    return manifest


def _check_common_files(platform: str, files: dict[str, bytes], version: str, fail) -> dict:
    for rel in COMMON_REQUIRED:
        full = f"TrinityCore/{rel}"
        if full not in files:
            fail(f"{platform} archive is missing {full}")
    docs: dict[str, str] = {}
    for name, data in files.items():
        if not name.startswith("TrinityCore/") or not name.lower().endswith(".md"):
            continue
        rel = name[len("TrinityCore/"):]
        try:
            text = data.decode("utf-8")
        except UnicodeDecodeError as exc:
            fail(f"{platform} archive {name} is not UTF-8: {exc}")
            continue
        docs[rel] = text
    manifests: dict[str, dict] = {}
    for rel in ("plugin.json", "emblemweave.json", "examples/notice_demo/plugin.json"):
        full = f"TrinityCore/{rel}"
        if full not in files:
            continue
        try:
            data = json.loads(files[full].decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError) as exc:
            fail(f"{platform} archive {full} cannot be parsed as JSON: {exc}")
            continue
        manifest = _validate_manifest(platform, rel, data, version, fail)
        if isinstance(manifest, dict):
            manifests[rel] = manifest
    return {"docs": docs, "manifests": manifests, "members": set(files)}


def _check_packaged_docs(docs_by_platform: dict[str, dict[str, str]], version: str, fail) -> None:
    grouped: dict[tuple[str, int, str], list[str]] = {}
    for platform, docs in docs_by_platform.items():
        for rel, text in docs.items():
            for line, message in stale_release_text(text, version):
                key = (rel, line, message)
                platforms = grouped.setdefault(key, [])
                if platform not in platforms:
                    platforms.append(platform)
    for (rel, line, message), platforms in sorted(grouped.items()):
        label = " and ".join(platforms) + (" archives" if len(platforms) > 1 else " archive")
        fail(f"packaged docs in {label}: TrinityCore/{rel}:{line} contains stale release-status text: {message}")


def verify_windows_archive(path: Path, version: str, fail) -> dict:
    files: dict[str, bytes] = {}
    try:
        with zipfile.ZipFile(path) as archive:
            bad = archive.testzip()
            if bad is not None:
                fail(f"Windows archive failed its integrity check at {bad}")
                return {"docs": {}, "manifests": {}, "members": set()}
            seen: set[str] = set()
            for info in archive.infolist():
                name = info.filename
                is_dir = info.is_dir()
                check_name = name.rstrip("/") if is_dir else name
                if not _safe_archive_path(check_name) or not check_name.startswith("TrinityCore/"):
                    fail(f"Windows archive has an unsafe path: {name!r}")
                    continue
                key = check_name.lower()
                if key in seen:
                    fail(f"Windows archive has a duplicate path: {name!r}")
                    continue
                seen.add(key)
                mode = (info.external_attr >> 16) & 0xFFFF
                kind = stat.S_IFMT(mode)
                if is_dir:
                    if kind not in (0, stat.S_IFDIR):
                        fail(f"Windows archive entry {name!r} is not a directory")
                    continue
                if stat.S_ISLNK(mode) or kind not in (0, stat.S_IFREG):
                    fail(f"Windows archive entry {name!r} is not a regular file")
                    continue
                if info.flag_bits & 0x1:
                    fail(f"Windows archive entry {name!r} is encrypted")
                    continue
                files[check_name] = archive.read(info)
    except (OSError, zipfile.BadZipFile) as exc:
        fail(f"Windows archive cannot be read: {exc}")
        return {"docs": {}, "manifests": {}, "members": set()}
    result = _check_common_files("Windows", files, version, fail)
    for rel in WINDOWS_REQUIRED:
        full = f"TrinityCore/{rel}"
        if full not in files:
            fail(f"Windows archive is missing {full}")
    core_name = "TrinityCore/exefs/Trinity.dll"
    if core_name in files:
        data = files[core_name]
        if not _is_pe_x64_dll(data):
            fail(f"{core_name} is not a 64-bit x86-64 Windows DLL")
        marker = f"TRINITY_CORE:version={version};abi={ABI_MIN};".encode("ascii")
        if marker not in data:
            fail(f"{core_name} does not carry {marker.decode('ascii')}")
        _check_bytes_present(core_name, data, CORE_SYMBOLS, fail)
    demo_name = "TrinityCore/examples/notice_demo/NxpNoticeDemo.dll"
    if demo_name in files:
        data = files[demo_name]
        if not _is_pe_x64_dll(data):
            fail(f"{demo_name} is not a 64-bit x86-64 Windows DLL")
        _check_bytes_present(demo_name, data, DEMO_SYMBOLS, fail)
    return result


def verify_linux_archive(path: Path, version: str, fail) -> dict:
    files: dict[str, bytes] = {}
    modes: dict[str, int] = {}
    try:
        with tarfile.open(path, "r:gz") as archive:
            seen: set[str] = set()
            for member in archive:
                name = member.name
                is_dir = member.isdir()
                check_name = name.rstrip("/") if is_dir else name
                if not _safe_archive_path(check_name) or not check_name.startswith("TrinityCore/"):
                    fail(f"Linux archive has an unsafe path: {name!r}")
                    continue
                key = check_name.lower()
                if key in seen:
                    fail(f"Linux archive has a duplicate path: {name!r}")
                    continue
                seen.add(key)
                if is_dir:
                    continue
                if not member.isfile():
                    fail(f"Linux archive entry {name!r} is not a regular file")
                    continue
                stream = archive.extractfile(member)
                if stream is None:
                    fail(f"Linux archive entry {name!r} cannot be read")
                    continue
                files[check_name] = stream.read()
                modes[check_name] = member.mode
    except (OSError, EOFError, tarfile.TarError) as exc:
        fail(f"Linux archive cannot be read: {exc}")
        return {"docs": {}, "manifests": {}, "members": set()}
    result = _check_common_files("Linux", files, version, fail)
    for rel in LINUX_REQUIRED:
        full = f"TrinityCore/{rel}"
        if full not in files:
            fail(f"Linux archive is missing {full}")
    core_name = "TrinityCore/lib/libTrinity.so"
    if core_name in files:
        data = files[core_name]
        if not _is_elf_x64(data, shared=True):
            fail(f"{core_name} is not a 64-bit x86-64 ELF shared object")
        marker = f"TRINITY_CORE:version={version};abi={ABI_MIN};".encode("ascii")
        if marker not in data:
            fail(f"{core_name} does not carry {marker.decode('ascii')}")
        _check_bytes_present(core_name, data, CORE_SYMBOLS, fail)
        if modes.get(core_name, 0) & 0o111 == 0:
            fail(f"{core_name} is not executable")
    demo_name = "TrinityCore/examples/notice_demo/libNxpNoticeDemo.so"
    if demo_name in files:
        data = files[demo_name]
        if not _is_elf_x64(data, shared=True):
            fail(f"{demo_name} is not a 64-bit x86-64 ELF shared object")
        _check_bytes_present(demo_name, data, DEMO_SYMBOLS, fail)
        if modes.get(demo_name, 0) & 0o111 == 0:
            fail(f"{demo_name} is not executable")
    compat_name = "TrinityCore/tools/trinity-compat"
    if compat_name in files:
        if not _is_elf_x64(files[compat_name], shared=False):
            fail(f"{compat_name} is not a 64-bit x86-64 ELF executable")
        if modes.get(compat_name, 0) & 0o111 == 0:
            fail(f"{compat_name} is not executable")
    return result


def _validate_release_json(metadata: object, version: str, tag: str, repo: str, fail) -> dict | None:
    if not isinstance(metadata, dict):
        fail("release.json root is not an object")
        return None
    if metadata.get("version") != version:
        fail(f"release.json version is {metadata.get('version')!r}, expected {version}")
    if metadata.get("tag") != tag:
        fail(f"release.json tag is {metadata.get('tag')!r}, expected {tag}")
    expected_repository = REPOSITORY_URL if repo == "XiONDiGiTaL/Trinity" else f"https://github.com/{repo}"
    if metadata.get("repository") != expected_repository:
        fail(f"release.json repository is {metadata.get('repository')!r}, expected {expected_repository}")
    _check_timestamp(metadata.get("built_utc"), "release.json built_utc", fail)
    if metadata.get("architectures") != ["windows-x64", "linux-x64"]:
        fail(
            f"release.json architectures are {metadata.get('architectures')!r}, "
            "expected ['windows-x64', 'linux-x64']"
        )
    if metadata.get("abi") != {"min": ABI_MIN, "max": ABI_MAX}:
        fail(f"release.json abi is {metadata.get('abi')!r}, expected {ABI_MIN}-{ABI_MAX}")
    if metadata.get("nxmod_api") != NXMOD_API:
        fail(f"release.json nxmod_api is {metadata.get('nxmod_api')!r}, expected {NXMOD_API}")
    expected_notice = {
        "interface": "nxp.notice",
        "version": 1,
        "capability": "NXP_CAP_NOTICE",
        "nxmod_api": NXMOD_API,
    }
    if metadata.get("notice") != expected_notice:
        fail(f"release.json notice metadata is {metadata.get('notice')!r}, expected {expected_notice!r}")
    return metadata


def _check_metadata_components(metadata: dict, version: str, archives: dict[str, dict], fail) -> None:
    components = metadata.get("components")
    if not isinstance(components, list) or len(components) != 2:
        fail(f"release.json components must list Trinity Core and Notice Demo, got {components!r}")
        return
    by_name: dict[str, dict] = {}
    for component in components:
        if not isinstance(component, dict) or not isinstance(component.get("name"), str):
            fail(f"release.json has an invalid component entry: {component!r}")
            continue
        name = component["name"]
        if name in by_name:
            fail(f"release.json lists component {name} more than once")
            continue
        by_name[name] = component
    if set(by_name) != {"Trinity Core", "Notice Demo"}:
        fail(f"release.json component names are {sorted(by_name)!r}, expected Trinity Core and Notice Demo")
    core = by_name.get("Trinity Core")
    if isinstance(core, dict):
        if core.get("version") != version:
            fail(f"release.json Trinity Core version is {core.get('version')!r}, expected {version}")
        if core.get("windows") != "TrinityCore/exefs/Trinity.dll":
            fail(f"release.json Trinity Core windows path is {core.get('windows')!r}")
        if core.get("linux") != "TrinityCore/lib/libTrinity.so":
            fail(f"release.json Trinity Core linux path is {core.get('linux')!r}")
    notice = by_name.get("Notice Demo")
    if isinstance(notice, dict):
        if notice.get("id") != NOTICE_DEMO_ID:
            fail(f"release.json Notice Demo id is {notice.get('id')!r}, expected {NOTICE_DEMO_ID}")
        if notice.get("windows") != "TrinityCore/examples/notice_demo/NxpNoticeDemo.dll":
            fail(f"release.json Notice Demo windows path is {notice.get('windows')!r}")
        if notice.get("linux") != "TrinityCore/examples/notice_demo/libNxpNoticeDemo.so":
            fail(f"release.json Notice Demo linux path is {notice.get('linux')!r}")
    for platform, archive in archives.items():
        manifest = archive.get("manifests", {}).get("examples/notice_demo/plugin.json")
        if isinstance(notice, dict) and isinstance(manifest, dict):
            if notice.get("version") != manifest.get("version"):
                fail(
                    f"release.json Notice Demo version is {notice.get('version')!r}, "
                    f"but the {platform} archive manifest says {manifest.get('version')!r}"
                )
        members = archive.get("members", set())
        for component in by_name.values():
            path = component.get(platform)
            if isinstance(path, str) and path not in members:
                fail(
                    f"release.json component {component.get('name')!r} {platform} path "
                    f"{path!r} is missing from the {platform} archive"
                )


def verify_release(
    version: str,
    tag: str,
    repo: str,
    release_view: object,
    assets_dir: Path | str,
) -> list[str]:
    errors: list[str] = []

    def fail(message: str) -> None:
        errors.append(message)

    if tag != f"v{version}":
        fail(f"tag {tag!r} does not match version {version!r}")
    if not isinstance(release_view, dict):
        return ["release metadata is not a JSON object"]

    windows_name = f"Trinity-v{version}-windows-x64.zip"
    linux_name = f"Trinity-v{version}-linux-x64.tar.gz"
    archive_names = [windows_name, linux_name]
    expected_assets = archive_names + ["SHA256SUMS", "release.json"]

    if release_view.get("tagName") != tag:
        fail(f"published release tagName is {release_view.get('tagName')!r}, expected {tag!r}")
    if release_view.get("name") != f"Trinity {version}":
        fail(f"published release name is {release_view.get('name')!r}, expected {'Trinity ' + version!r}")
    if release_view.get("isDraft") is not False:
        fail("published release is still a draft (or isDraft is missing)")
    if release_view.get("isPrerelease") is not False:
        fail("published release is marked prerelease (or isPrerelease is missing)")
    _check_timestamp(release_view.get("publishedAt"), "published release publishedAt", fail)
    expected_release_url = f"https://github.com/{repo}/releases/tag/{tag}"
    if release_view.get("url") != expected_release_url:
        fail(f"published release url is {release_view.get('url')!r}, expected {expected_release_url!r}")

    asset_metadata: dict[str, dict] = {}
    assets = release_view.get("assets")
    if not isinstance(assets, list):
        fail("published release metadata has no asset list")
    else:
        for asset in assets:
            if not isinstance(asset, dict) or not isinstance(asset.get("name"), str):
                fail(f"published release has an invalid asset entry: {asset!r}")
                continue
            name = asset["name"]
            if name in asset_metadata:
                fail(f"published release lists asset {name!r} more than once")
                continue
            asset_metadata[name] = asset
        missing = [name for name in expected_assets if name not in asset_metadata]
        extra = sorted(set(asset_metadata) - set(expected_assets))
        if missing:
            fail(f"published release is missing assets: {', '.join(missing)}")
        if extra:
            fail(f"published release has unexpected assets: {', '.join(extra)}")
        for name in expected_assets:
            asset = asset_metadata.get(name)
            if asset is None:
                continue
            if asset.get("state") != "uploaded":
                fail(f"published asset {name} state is {asset.get('state')!r}, expected 'uploaded'")
            if not isinstance(asset.get("size"), int) or isinstance(asset.get("size"), bool) or asset["size"] <= 0:
                fail(f"published asset {name} has an invalid size: {asset.get('size')!r}")
            digest = asset.get("digest")
            if not isinstance(digest, str) or not digest.startswith("sha256:"):
                fail(f"published asset {name} has no sha256 digest")

    assets_path = Path(assets_dir)
    if not assets_path.is_dir():
        fail(f"assets directory does not exist: {assets_path}")
        return errors
    on_disk = {path.name: path for path in assets_path.iterdir()}
    extra_files = sorted(set(on_disk) - set(expected_assets))
    if extra_files:
        fail(f"downloaded assets include unexpected files: {', '.join(extra_files)}")
    hashes: dict[str, str] = {}
    sizes: dict[str, int] = {}
    for name in expected_assets:
        path = on_disk.get(name)
        if path is None:
            fail(f"downloaded asset {name} is missing")
            continue
        if path.is_symlink() or not path.is_file():
            fail(f"downloaded asset {name} is not a regular file")
            continue
        sizes[name] = path.stat().st_size
        hashes[name] = sha256_file(path)
        asset = asset_metadata.get(name)
        if asset is not None:
            if isinstance(asset.get("size"), int) and not isinstance(asset.get("size"), bool):
                if asset["size"] != sizes[name]:
                    fail(
                        f"published asset {name} size is {asset['size']}, "
                        f"but the download is {sizes[name]} bytes"
                    )
            digest = asset.get("digest")
            if isinstance(digest, str) and digest.startswith("sha256:"):
                if digest[len("sha256:"):] != hashes[name]:
                    fail(f"published asset {name} GitHub sha256 digest does not match the download")
    if len(hashes) != len(expected_assets):
        return errors

    try:
        sums_text = (assets_path / "SHA256SUMS").read_bytes().decode("utf-8")
    except (OSError, UnicodeDecodeError) as exc:
        fail(f"SHA256SUMS cannot be read: {exc}")
        sums_text = None
    if sums_text is not None:
        sums: dict[str, str] = {}
        for line_number, line in enumerate(sums_text.splitlines(), 1):
            if not line.strip():
                fail(f"SHA256SUMS line {line_number} is blank")
                continue
            match = re.fullmatch(r"([0-9a-f]{64})  (\S+)", line)
            if match is None:
                fail(f"SHA256SUMS line {line_number} is not '<sha256>  <file>'")
                continue
            digest, name = match.groups()
            if name in sums:
                fail(f"SHA256SUMS lists {name} more than once")
                continue
            sums[name] = digest
        expected_sum_names = set(archive_names)
        if set(sums) != expected_sum_names:
            missing = sorted(expected_sum_names - set(sums))
            extra = sorted(set(sums) - expected_sum_names)
            if missing:
                fail(f"SHA256SUMS is missing entries for: {', '.join(missing)}")
            if extra:
                fail(f"SHA256SUMS has unexpected entries: {', '.join(extra)}")
        for name in archive_names:
            if name in sums and sums[name] != hashes[name]:
                fail(f"SHA256SUMS checksum for {name} does not match the downloaded file")

    metadata: dict | None = None
    try:
        raw_metadata = json.loads((assets_path / "release.json").read_text(encoding="utf-8"))
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as exc:
        fail(f"release.json cannot be read: {exc}")
        raw_metadata = None
    if raw_metadata is not None:
        metadata = _validate_release_json(raw_metadata, version, tag, repo, fail)

    if isinstance(metadata, dict):
        artifacts = metadata.get("artifacts")
        if not isinstance(artifacts, list) or len(artifacts) != 2:
            fail(f"release.json artifacts must list the Windows and Linux archives, got {artifacts!r}")
        else:
            by_name: dict[str, dict] = {}
            for entry in artifacts:
                if not isinstance(entry, dict) or not isinstance(entry.get("name"), str):
                    fail(f"release.json has an invalid artifact entry: {entry!r}")
                    continue
                name = entry["name"]
                if name in by_name:
                    fail(f"release.json lists artifact {name!r} more than once")
                    continue
                by_name[name] = entry
            if set(by_name) != set(archive_names):
                fail(f"release.json artifact names are {sorted(by_name)!r}, expected {archive_names!r}")
            for name in archive_names:
                entry = by_name.get(name)
                if entry is None:
                    continue
                if not isinstance(entry.get("bytes"), int) or isinstance(entry.get("bytes"), bool):
                    fail(f"release.json artifact {name} has invalid bytes: {entry.get('bytes')!r}")
                elif entry["bytes"] != sizes.get(name):
                    fail(
                        f"release.json artifact {name} bytes is {entry['bytes']}, "
                        f"but the download is {sizes.get(name)} bytes"
                    )
                if entry.get("sha256") != hashes.get(name):
                    fail(f"release.json artifact {name} sha256 does not match the download")

    windows = verify_windows_archive(assets_path / windows_name, version, fail)
    linux = verify_linux_archive(assets_path / linux_name, version, fail)
    if isinstance(metadata, dict):
        _check_metadata_components(metadata, version, {"windows": windows, "linux": linux}, fail)
    _check_packaged_docs({"Windows": windows.get("docs", {}), "Linux": linux.get("docs", {})}, version, fail)
    return errors


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--version", required=True, help="release version without the leading v")
    parser.add_argument("--tag", required=True, help="release tag, for example v0.4.0")
    parser.add_argument("--repo", required=True, help="GitHub repository, for example XiONDiGiTaL/Trinity")
    parser.add_argument("--release-json", required=True, type=Path, help="saved gh release view --json output")
    parser.add_argument("--assets-dir", required=True, type=Path, help="directory holding all downloaded release assets")
    args = parser.parse_args(argv)
    try:
        release_view = json.loads(args.release_json.read_text(encoding="utf-8"))
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as exc:
        print(f"FAIL: cannot read release metadata {args.release_json}: {exc}", file=sys.stderr)
        return 2
    errors = verify_release(args.version, args.tag, args.repo, release_view, args.assets_dir)
    if errors:
        for error in errors:
            print(f"FAIL: {error}", file=sys.stderr)
        return 1
    print(f"PASS: published release {args.tag} assets, checksums, metadata and packaged docs verified")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
