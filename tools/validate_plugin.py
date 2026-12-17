#!/usr/bin/env python3
"""Validate a Trinity plugin manifest without third-party dependencies.

The manifest is launcher metadata, not a security boundary. The runtime still
validates the loaded module and its NXP descriptor.
"""
from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

SEMVER = re.compile(r"^(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)(?:-[0-9A-Za-z.-]+)?(?:\+[0-9A-Za-z.-]+)?$")
PLUGIN_ID = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._-]{2,127}$")
CAPABILITY = re.compile(r"^[a-z0-9][a-z0-9-]*\.[a-z0-9][a-z0-9.-]*$")
KNOWN_HOSTS = {"emblemweave", "fefw-recomp", "obelisk-chamber"}
PLATFORMS = {"windows", "linux", "macos", "windows-x64", "linux-x64", "linux-arm64"}


def safe_relative(path: str) -> bool:
    if not isinstance(path, str) or not path:
        return False
    if path.startswith(("/", "\\")) or re.match(r"^[A-Za-z]:", path):
        return False
    parts = re.split(r"[\\/]", path)
    return all(part not in ("", ".", "..") for part in parts)


def validate(data: object, manifest_dir: Path | None = None) -> list[str]:
    errors: list[str] = []
    if not isinstance(data, dict):
        return ["manifest root must be an object"]

    if data.get("schema") != 1:
        errors.append("schema must be 1")
    plugin_id = data.get("id")
    if not isinstance(plugin_id, str) or not PLUGIN_ID.match(plugin_id):
        errors.append("id must be a stable identifier of 3 to 128 characters")
    for key in ("name", "description"):
        if not isinstance(data.get(key), str) or not data.get(key, "").strip():
            errors.append(f"{key} must be a non-empty string")
    version = data.get("version")
    if not isinstance(version, str) or not SEMVER.match(version):
        errors.append("version must be semantic versioning")
    if not isinstance(data.get("authors"), list) or not data.get("authors"):
        errors.append("authors must be a non-empty array")
    if not isinstance(data.get("license"), str) or not data.get("license"):
        errors.append("license must be a non-empty SPDX expression")

    abi = data.get("abi")
    if not isinstance(abi, dict):
        errors.append("abi must be an object with min and max")
    else:
        lo, hi = abi.get("min"), abi.get("max")
        if not isinstance(lo, int) or not isinstance(hi, int) or lo < 1 or hi < lo:
            errors.append("abi.min and abi.max must be positive integers with min <= max")

    hosts = data.get("hosts")
    if not isinstance(hosts, list) or not hosts:
        errors.append("hosts must be a non-empty array")
    else:
        for host in hosts:
            if host not in KNOWN_HOSTS:
                errors.append(f"unknown host id: {host}")

    entry = data.get("entry")
    if not isinstance(entry, dict) or not entry:
        errors.append("entry must be a non-empty object")
    else:
        for platform, path in entry.items():
            if platform not in PLATFORMS:
                errors.append(f"unknown entry platform: {platform}")
            if not safe_relative(path):
                errors.append(f"entry.{platform} must be a safe relative path")
            elif manifest_dir and not any(
                (manifest_dir / base / path).is_file() for base in (Path("."), Path("exefs"), Path("lib"))
            ):
                errors.append(f"entry.{platform} does not exist: {path}")
        if not any(platform.split("-", 1)[0] in ("windows", "linux") for platform in entry):
            errors.append("entry must provide windows or linux")

    capabilities = data.get("capabilities")
    if not isinstance(capabilities, list):
        errors.append("capabilities must be an array")
    else:
        for capability in capabilities:
            if not isinstance(capability, str) or not CAPABILITY.match(capability):
                errors.append(f"invalid capability name: {capability}")

    dependencies = data.get("dependencies", [])
    if not isinstance(dependencies, list):
        errors.append("dependencies must be an array")
    else:
        for dependency in dependencies:
            if not isinstance(dependency, str) or not dependency:
                errors.append("every dependency must be a non-empty id")

    # Optional cross-platform metadata. Older manifests without these stay valid.
    requires = data.get("requires", [])
    if not isinstance(requires, list):
        errors.append("requires must be an array of host capability names")
    else:
        for requirement in requires:
            if not isinstance(requirement, str) or not CAPABILITY.match(requirement):
                errors.append(f"invalid required capability: {requirement}")

    game_builds = data.get("game_builds", [])
    if not isinstance(game_builds, list):
        errors.append("game_builds must be an array of build ids")
    else:
        for build in game_builds:
            if not isinstance(build, str) or not re.match(r"^[0-9A-Fa-f]{16,64}$", build):
                errors.append(f"invalid game build id: {build}")

    hook_sites = data.get("hook_sites", [])
    if not isinstance(hook_sites, list):
        errors.append("hook_sites must be an array")
    else:
        for site in hook_sites:
            if isinstance(site, str):
                if not site.strip():
                    errors.append("hook site names must be non-empty")
            elif isinstance(site, dict):
                if not isinstance(site.get("name"), str) or not site.get("name", "").strip():
                    errors.append("hook site objects must carry a non-empty name")
                if "build" in site and (not isinstance(site["build"], str) or not site["build"]):
                    errors.append("hook site build must be a non-empty string")
            else:
                errors.append("every hook site must be a name or an object")

    return errors


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("--allow-missing-entry", action="store_true",
                        help="validate metadata without requiring the binary to exist")
    args = parser.parse_args(argv)
    try:
        data = json.loads(args.manifest.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 2
    errors = validate(data, None if args.allow_missing_entry else args.manifest.parent)
    if errors:
        for error in errors:
            print(f"FAIL: {error}", file=sys.stderr)
        return 1
    print(f"PASS: {args.manifest} is a valid Trinity plugin manifest")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
