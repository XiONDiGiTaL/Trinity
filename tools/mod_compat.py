#!/usr/bin/env python3
"""The code-mod compatibility rules, mirrored from the launcher module.

`integrations/launcher-plugins/mod_compat.rs` is the copy of EmblemWeave's
`modclass.rs` that Trinity shares with the launchers. This file carries the
same rules for Trinity's Python tools, so the validator and the launcher
classify a package the same way:

    python tools/mod_compat.py PATH     # what a package holds, as JSON

The rules cover a mod's parts (RomFS, code, patch), the patch formats the
build applies, the build a patch names, and the native-library entry points
the runtime loads (`.dll` and `.so`). A library without one of those exports
is not a code mod.

Run from the repository root. The values here must stay in step with the Rust
module; `EmblemWeave/tools/check_mod_compat.py` compares them.
"""

import json
import sys
from dataclasses import dataclass, field
from pathlib import Path

DLL_ENTRY_POINTS = (b"nxp_get_plugin", b"nxmod_init", b"nxmod_early")
PATCH_EXTENSIONS = ("ips", "ips32", "pchtxt")
EXECUTABLE_EXTENSIONS = (
    "exe", "bat", "cmd", "com", "msi", "ps1", "sh", "py", "js", "elf", "so", "nro",
)

ROMFS = "romfs"
CODE = "code"
PATCH = "patch"


@dataclass
class Component:
    part: str
    files: int
    detail: str
    needs_build: bool

    def label(self):
        return {ROMFS: "game files", CODE: "code", PATCH: "patch"}[self.part]


@dataclass
class Report:
    components: list = field(default_factory=list)
    build: str | None = None
    unsupported: list = field(default_factory=list)
    notes: list = field(default_factory=list)

    def has(self, part):
        return any(c.part == part for c in self.components)

    def installable(self):
        """At least one part can be installed."""
        return bool(self.components)

    def needs_build(self):
        return any(c.needs_build for c in self.components)

    def kind_label(self):
        romfs, code, patch = self.has(ROMFS), self.has(CODE), self.has(PATCH)
        if romfs and not code and not patch:
            return "RomFS"
        if code and not romfs and not patch:
            return "Code mod"
        if patch and not romfs and not code:
            return "Patch"
        if not (romfs or code or patch):
            return "Unknown"
        return "RomFS + code"

    def summary(self):
        if not self.components:
            return "nothing this launcher can install"
        return f"{self.kind_label()}: " + ", ".join(c.detail for c in self.components)


def extension(name):
    base = name.rsplit("/", 1)[-1]
    return base.rsplit(".", 1)[1].lower() if "." in base else ""


def is_metadata(name):
    base = name.rsplit("/", 1)[-1].lower()
    return (
        base in ("plugin.json", "emblemweave.json", "mod.toml")
        or base.startswith("readme")
        or base.startswith("license")
        or base.startswith("changelog")
        or base.endswith(".md")
        or base.endswith(".txt")
    )


def is_executable(ext):
    """A file the launcher never installs or runs, whatever folder it is in."""
    return ext.lower() in EXECUTABLE_EXTENSIONS


def build_from_name(name):
    """A build ID a patch file name carries: 32 or 40 hex digits."""
    stem = name.rsplit("/", 1)[-1]
    stem = stem.rsplit(".", 1)[0] if "." in stem else stem
    text = stem.strip().upper()
    if len(text) in (32, 40) and all(c in "0123456789ABCDEF" for c in text):
        return text
    return None


def build_from_pchtxt(data):
    """The build a `.pchtxt` names in its `@nsobid-…` line."""
    for line in data.decode("utf-8", "replace").splitlines():
        line = line.strip()
        if line.startswith("@nsobid-"):
            text = line[len("@nsobid-"):].split()[0].upper() if line[len("@nsobid-"):].split() else ""
            if len(text) in (32, 40) and all(c in "0123456789ABCDEF" for c in text):
                return text
    return None


def dll_has_entry(data):
    """Whether a library carries a mod entry point name (ASCII export/dynamic strings)."""
    return any(name in data for name in DLL_ENTRY_POINTS)


def classify(paths, dll_ok):
    """Classify a package from its relative paths (`romfs/…`, `exefs/…`, `lib/…`).

    `dll_ok` takes the path of an `exefs/*.dll`, `exefs/*.so` or `lib/*.so` and
    says whether it exports a mod entry point.
    """
    report = Report()
    romfs = code = patches = 0
    dlls, sites, patch_detail = [], 0, []
    builds = []
    for path in paths:
        p = path.lower()
        if p.startswith("romfs/"):
            romfs += 1
            continue
        if p.startswith("exefs/"):
            rel, in_lib = p[len("exefs/"):], False
        elif p.startswith("lib/"):
            rel, in_lib = p[len("lib/"):], True
        else:
            if not is_metadata(p):
                report.notes.append(f"kept as the mod's own file: {path}")
            continue
        ext = extension(rel)
        is_library = (ext == "dll" and not in_lib) or ext == "so"
        if is_library:
            if dll_ok(path):
                code += 1
                dlls.append(rel.rsplit("/", 1)[-1])
            else:
                report.unsupported.append(
                    f"{path}: the library exports no mod entry point "
                    "(nxp_get_plugin, nxmod_init or nxmod_early)"
                )
        elif ext == "sites" and not in_lib:
            code += 1
            sites += 1
        elif ext in PATCH_EXTENSIONS:
            patches += 1
            fmt = {"ips32": "IPS32", "ips": "IPS"}.get(ext, "PCHTXT")
            build = build_from_name(rel)
            if build:
                builds.append(build)
            patch_detail.append(f"{fmt} for build {build}" if build else f"{fmt} patch")
        elif ext == "nro":
            report.unsupported.append(
                f"{path}: an NRO plugin runs only on an emulator's plugin loader"
            )
        elif is_executable(ext):
            report.unsupported.append(f"{path}: an executable or script is never installed")
        else:
            report.notes.append(f"kept with the mod: {path}")
    if romfs:
        report.components.append(
            Component(ROMFS, romfs, f"{romfs} game file" + ("" if romfs == 1 else "s"), False)
        )
    if code:
        detail = []
        if dlls:
            detail.append(", ".join(dlls))
        if sites:
            detail.append(f"{sites} hook-site file" + ("" if sites == 1 else "s"))
        report.components.append(Component(CODE, code, ", ".join(detail), sites > 0))
    if patches:
        report.components.append(Component(PATCH, patches, ", ".join(patch_detail), True))
    builds = sorted(set(builds))
    if len(builds) == 1:
        report.build = builds[0]
    elif len(builds) > 1:
        report.notes.append("the patches name several builds: " + ", ".join(builds))
    return report


def inventory(root):
    """Classify a folder on disk, as a launcher would."""
    root = Path(root)
    paths = []
    # The rules work on lower-case paths; a Linux file system is not.
    actual = {}
    for path in sorted(root.rglob("*")):
        if path.is_file():
            rel = path.relative_to(root).as_posix().lower()
            paths.append(rel)
            actual[rel] = path

    def dll_ok(rel):
        try:
            return dll_has_entry(actual[rel.lower()].read_bytes())
        except (KeyError, OSError):
            return False

    return classify(paths, dll_ok)


def main(argv):
    if len(argv) != 2:
        print(__doc__.strip().splitlines()[0], file=sys.stderr)
        return 2
    report = inventory(argv[1])
    print(
        json.dumps(
            {
                "kind": report.kind_label(),
                "summary": report.summary(),
                "installable": report.installable(),
                "needs_build": report.needs_build(),
                "build": report.build,
                "unsupported": report.unsupported,
                "notes": report.notes,
            },
            indent=2,
        )
    )
    return 0 if report.installable() else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
