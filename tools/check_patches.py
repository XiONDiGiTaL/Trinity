#!/usr/bin/env python3
"""Check every patch in integrations/patches against the base it documents.

`integrations/patches/bases.json` records, for each patch, the repository and
the exact commit the patch was cut against. The check fetches that commit into
a throwaway repository, checks out only the files the patch touches and runs
`git apply --check`, so a corrupt patch or a base that has moved fails here
instead of rotting quietly.

Each entry also names the page that records the base for a person applying the
patch (`documented_in`). That page must name the same commit: a guide that sends
a reader to a commit the manifest does not use fails here, even when the patch
still applies.

Run from the repository root:

    python tools/check_patches.py

Exit status is 0 only when every patch applies to its recorded base.

`--self-test` proves the guard above still fails when a guide names the wrong
commit. A guard that silently stopped failing looks exactly like a passing
check, so the workflow runs the self-test before every real check.
"""

import argparse
import json
import os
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
        for key in ("repository", "commit", "base", "documented_in"):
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


def check_documented(name, entry):
    """The guide that records this base must name its commit.

    `bases.json` says what the check fetches; `documented_in` says what a person
    reads before applying the patch. When the two name different commits, the
    guide sends the reader to a commit the patch was not cut against.
    """
    relative = entry["documented_in"]
    page = (ROOT / relative).resolve()
    try:
        page.relative_to(ROOT)
    except ValueError:
        raise CheckError(f"{relative} is outside the repository") from None
    if not page.is_file():
        raise CheckError(f"{relative} is missing")
    text = page.read_text(encoding="utf-8", errors="replace").lower()
    commit = entry["commit"].lower()
    if commit not in text:
        raise CheckError(
            f"{relative} does not name {commit}, the base recorded for {name}"
        )


def run(entries, selected, workroot):
    """Check each selected patch and report it. Returns how many failed."""
    failures = 0
    print(f"patch-check: {len(selected)} patch(es) against their documented bases")
    for name in selected:
        entry = entries[name]
        try:
            check(name, entry, PATCHES / name, workroot / name)
        except CheckError as error:
            failures += 1
            report(name, entry, error)
        else:
            report(name, entry)
    if failures:
        print(
            f"patch-check: {failures} of {len(selected)} patch(es) failed their checks",
            file=sys.stderr,
        )
    return failures


def self_test():
    """Prove the `documented_in` guard still fails when it should.

    It runs the same failure path as the real check, with a throwaway guide
    inside the repository: the wrong commit must fail, the right commit must
    pass, and a missing guide must fail. Only one of those three tells a
    working guard from one that never fails.
    """
    right = "b" * 40
    wrong = "a" * 40
    folder = ROOT / f".patch-check-self-test-{os.getpid()}"
    workroot = Path(tempfile.mkdtemp(prefix="trinity-self-test-"))
    entry = {
        "commit": right,
        "base": "self-test",
        "documented_in": (folder / "guide.md").relative_to(ROOT).as_posix(),
    }
    try:
        folder.mkdir()
        guide = folder / "guide.md"
        guide.write_text(f"# Guide\n\nBase: {wrong}\n", encoding="utf-8")
        # The guard's own message, not just any failure: a crash or a later
        # step that fails would also give a non-zero status.
        try:
            check_documented("self-test.patch", entry)
        except CheckError as error:
            if right not in str(error):
                print(
                    f"patch-check self-test: the wrong commit failed without naming it: {error}",
                    file=sys.stderr,
                )
                return 1
        else:
            print(
                "patch-check self-test: a guide naming the wrong commit passed",
                file=sys.stderr,
            )
            return 1
        try:
            failures = run({"self-test.patch": entry}, ["self-test.patch"], workroot)
        except Exception as error:  # noqa: BLE001 - any crash is a failed self-test
            print(
                f"patch-check self-test: the check raised {type(error).__name__} instead of reporting the wrong commit: {error}",
                file=sys.stderr,
            )
            return 1
        if failures != 1:
            print(
                "patch-check self-test: a wrong commit left the failure count at "
                f"{failures}",
                file=sys.stderr,
            )
            return 1
        guide.write_text(f"# Guide\n\nBase: {right}\n", encoding="utf-8")
        try:
            check_documented("self-test.patch", entry)
        except CheckError as error:
            print(
                f"patch-check self-test: a guide naming the right commit failed: {error}",
                file=sys.stderr,
            )
            return 1
        guide.unlink()
        try:
            check_documented("self-test.patch", entry)
        except CheckError:
            pass
        else:
            print("patch-check self-test: a missing guide passed", file=sys.stderr)
            return 1
    finally:
        shutil.rmtree(folder, ignore_errors=True)
        shutil.rmtree(workroot, ignore_errors=True)
    print(
        "patch-check self-test: ok (wrong commit fails, right commit passes, missing guide fails)"
    )
    return 0


def check(name, entry, patch, work):
    check_documented(name, entry)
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
    parser.add_argument(
        "--self-test", action="store_true",
        help="prove the documented_in guard still fails on a guide with the wrong commit",
    )
    args = parser.parse_args(argv)

    if args.self_test:
        return self_test()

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
    try:
        failures = run(entries, selected, workroot)
    finally:
        if args.keep:
            print(f"patch-check: bases kept in {workroot}")
        else:
            shutil.rmtree(workroot, ignore_errors=True)

    if failures:
        return 1
    print("patch-check: every patch applies to its documented base")
    return 0


if __name__ == "__main__":
    sys.exit(main())
