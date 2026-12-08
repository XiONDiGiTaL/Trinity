#!/usr/bin/env python3
"""Check every patch in integrations/patches against the base it documents.

`integrations/patches/bases.json` records, for each patch, the repository and
the exact commit the patch was cut against. The check fetches that commit into
a throwaway repository, checks out only the files the patch touches and runs
`git apply --check`, so a corrupt patch or a base that has moved fails here
instead of rotting quietly.

Run from the repository root:

    python tools/check_patches.py

Exit status is 0 only when every patch applies to its recorded base.
"""

import argparse
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PATCHES = ROOT / "integrations" / "patches"
MANIFEST = PATCHES / "bases.json"


class CheckError(Exception):
    """A patch or its base could not be checked."""


def git(*args, cwd, check=True):
    result = subprocess.run(
        ["git", *args],
        cwd=cwd,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    if check and result.returncode:
        detail = (result.stderr or result.stdout).strip()
        raise CheckError(f"git {' '.join(args)} failed: {detail}")
    return result


def load_manifest():
    """Every patch on disk must have a base, and every base a patch."""
    if not MANIFEST.is_file():
        raise CheckError(f"{MANIFEST.relative_to(ROOT)} is missing")
    try:
        data = json.loads(MANIFEST.read_text(encoding="utf-8"))
    except json.JSONDecodeError as error:
        raise CheckError(f"{MANIFEST.name} is not valid JSON: {error}") from error
    entries = data.get("patches")
    if not isinstance(entries, dict) or not entries:
        raise CheckError(f"{MANIFEST.name} has no patches object")
    for name, entry in entries.items():
        for key in ("repository", "commit", "base"):
            if not isinstance(entry.get(key), str) or not entry[key]:
                raise CheckError(f"{MANIFEST.name}: {name} has no {key}")
    on_disk = {path.name for path in PATCHES.glob("*.patch")}
    unlisted = sorted(on_disk - set(entries))
    absent = sorted(set(entries) - on_disk)
    problems = []
    if unlisted:
        problems.append("no base recorded for " + ", ".join(unlisted))
    if absent:
        problems.append("base recorded for missing " + ", ".join(absent))
    if problems:
        raise CheckError("; ".join(problems))
    return entries


def touched_paths(patch):
    """The files a patch writes, read from the patch itself.

    `--numstat` parses a patch without a work tree, so a corrupt patch fails
    here rather than at apply time.
    """
    result = git("apply", "--numstat", str(patch), cwd=ROOT, check=False)
    if result.returncode:
        detail = (result.stderr or result.stdout).strip().splitlines()
        raise CheckError(detail[0] if detail else "cannot read patch")
    paths = []
    for line in result.stdout.splitlines():
        fields = line.split("\t")
        if len(fields) >= 3:
            paths.append(fields[-1])
    if not paths:
        raise CheckError("patch touches no files")
    return paths


def fetch_base(work, entry):
    """Fetch the recorded commit into an empty repository and return it."""
    work.mkdir(parents=True)
    git("init", "-q", cwd=work)
    git("remote", "add", "origin", entry["repository"], cwd=work)
    filtered = git(
        "fetch", "-q", "--depth", "1", "--filter=blob:none", "origin", entry["commit"],
        cwd=work, check=False,
    )
    if filtered.returncode:
        # Servers without partial-clone support still serve the commit itself.
        git("fetch", "-q", "--depth", "1", "origin", entry["commit"], cwd=work)
    head = git("rev-parse", "FETCH_HEAD", cwd=work).stdout.strip()
    if head != entry["commit"]:
        raise CheckError(f"base resolved to {head[:12]}, expected {entry['commit'][:12]}")


def check(entry, patch, work):
    fetch_base(work, entry)
    for path in touched_paths(patch):
        present = git("cat-file", "-e", f"FETCH_HEAD:{path}", cwd=work, check=False)
        if present.returncode == 0:
            git("checkout", "-q", "FETCH_HEAD", "--", path, cwd=work)
    result = git("apply", "--check", str(patch), cwd=work, check=False)
    if result.returncode:
        detail = (result.stderr or result.stdout).strip().splitlines()
        raise CheckError("; ".join(detail) if detail else "git apply --check failed")


def report(name, entry, error=None):
    label = entry.get("base", entry["commit"][:12])
    if error is None:
        print(f"  ok    {name}  ({label})")
        return
    lines = str(error).splitlines() or ["failed"]
    print(f"  FAIL  {name}  ({label})")
    for line in lines:
        print(f"        {line}")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument(
        "--patch", action="append", metavar="NAME",
        help="check only this patch; repeat for several",
    )
    parser.add_argument(
        "--keep", action="store_true",
        help="keep the fetched bases instead of deleting them",
    )
    args = parser.parse_args(argv)

    try:
        entries = load_manifest()
    except CheckError as error:
        print(f"patch-check: {error}", file=sys.stderr)
        return 1

    selected = args.patch or sorted(entries)
    unknown = [name for name in selected if name not in entries]
    if unknown:
        print(f"patch-check: not in {MANIFEST.name}: {', '.join(unknown)}", file=sys.stderr)
        return 1

    workroot = Path(tempfile.mkdtemp(prefix="trinity-patches-"))
    failures = 0
    print(f"patch-check: {len(selected)} patch(es) against their documented bases")
    try:
        for name in selected:
            entry = entries[name]
            try:
                check(entry, PATCHES / name, workroot / name)
            except CheckError as error:
                failures += 1
                report(name, entry, error)
            else:
                report(name, entry)
    finally:
        if args.keep:
            print(f"patch-check: bases kept in {workroot}")
        else:
            shutil.rmtree(workroot, ignore_errors=True)

    if failures:
        print(
            f"patch-check: {failures} of {len(selected)} patch(es) do not apply to their base",
            file=sys.stderr,
        )
        return 1
    print("patch-check: every patch applies to its documented base")
    return 0


if __name__ == "__main__":
    sys.exit(main())
