#!/usr/bin/env python3
"""Check Trinity's classifier mirror against the latest EmblemWeave main.

EmblemWeave owns the canonical code-mod classifier. Trinity carries a byte
copy at `integrations/launcher-plugins/mod_compat.rs` and a Python mirror at
`tools/mod_compat.py`. EmblemWeave's `tools/check_mod_compat.py` compares them.

The two repositories are often pushed together. A CI run can check out
EmblemWeave `main` just before a simultaneous EmblemWeave push lands, and then
fail on the previous commit. This wrapper checks out the latest `main` in the
EmblemWeave checkout before each attempt. When a check fails, it retries for a
short grace period in case the matching EmblemWeave push is still landing. When
a check passes, it confirms that `main` did not move during the check and reruns
against the newer commit if it did. It refuses to update a checkout that has
modified tracked files.

Run with an EmblemWeave checkout beside the Trinity repository:

    python tools/check_emblemweave_compat.py --emblemweave EmblemWeave --trinity .
"""

import argparse
import os
import subprocess
import sys
import time
from pathlib import Path

DEFAULT_TRINITY = Path(__file__).resolve().parents[1]


class GitError(Exception):
    pass


class DirtyCheckout(Exception):
    pass


def git(repo: Path, args: list[str], timeout: int = 120) -> subprocess.CompletedProcess:
    env = os.environ.copy()
    env["GIT_TERMINAL_PROMPT"] = "0"
    try:
        return subprocess.run(
            ["git", "-C", str(repo), *args],
            capture_output=True,
            text=True,
            env=env,
            timeout=timeout,
        )
    except (OSError, subprocess.TimeoutExpired) as exc:
        raise GitError(f"git {' '.join(args)}: {exc}") from exc


def require_git(args: list[str], result: subprocess.CompletedProcess) -> None:
    if result.returncode != 0:
        detail = (result.stderr or result.stdout).strip()
        raise GitError(f"git {' '.join(args)} failed: {detail or f'exit {result.returncode}'}")


def valid_sha(text: str) -> bool:
    return len(text) == 40 and all(c in "0123456789abcdef" for c in text)


def ensure_clean(repo: Path) -> None:
    """Refuse to overwrite modified tracked files in the checkout."""
    args = ["status", "--porcelain", "--untracked-files=no"]
    result = git(repo, args, timeout=60)
    require_git(args, result)
    changes = [line.strip() for line in result.stdout.splitlines() if line.strip()]
    if changes:
        sample = ", ".join(changes[:4])
        more = "" if len(changes) <= 4 else f" and {len(changes) - 4} more"
        raise DirtyCheckout(
            f"{repo} has modified tracked files ({sample}{more}); "
            "commit, stash or use a clean clone"
        )


def fetch_latest(repo: Path, remote: str, ref: str) -> str:
    """Fetch the remote ref into the checkout and return its commit id."""
    ensure_clean(repo)
    args = ["fetch", "--quiet", "--depth=1", "--no-tags", remote, ref]
    require_git(args, git(repo, args))
    args = ["rev-parse", "FETCH_HEAD"]
    result = git(repo, args)
    require_git(args, result)
    sha = result.stdout.strip()
    if not valid_sha(sha):
        raise GitError(f"unexpected commit id for {ref}: {sha!r}")
    args = ["checkout", "--quiet", "--force", "--detach", sha]
    require_git(args, git(repo, args))
    return sha


def remote_sha(repo: Path, remote: str, ref: str) -> str:
    """Read the remote ref without changing the checkout."""
    args = ["ls-remote", remote, ref]
    result = git(repo, args, timeout=60)
    require_git(args, result)
    for line in result.stdout.splitlines():
        parts = line.split()
        if len(parts) >= 2 and parts[1] == ref and valid_sha(parts[0]):
            return parts[0]
    raise GitError(f"{remote} has no {ref}")


def run_check(emblemweave: Path, trinity: Path) -> subprocess.CompletedProcess:
    checker = emblemweave / "tools" / "check_mod_compat.py"
    if not checker.is_file():
        return subprocess.CompletedProcess(
            [str(checker)], 1, "", f"check-emblemweave-compat: {checker} is missing\n"
        )
    try:
        return subprocess.run(
            [sys.executable, str(checker), "--trinity", str(trinity)],
            cwd=str(emblemweave),
            capture_output=True,
            text=True,
            timeout=120,
        )
    except (OSError, subprocess.TimeoutExpired) as exc:
        return subprocess.CompletedProcess(
            [str(checker)], 1, "", f"check-emblemweave-compat: cannot run {checker}: {exc}\n"
        )


def emit(result: subprocess.CompletedProcess) -> None:
    if result.stdout.strip():
        print(result.stdout.rstrip(), flush=True)
    if result.stderr.strip():
        print(result.stderr.rstrip(), file=sys.stderr, flush=True)


def wait_retry(message: str, attempt: int, attempts: int, delay: float) -> None:
    print(
        f"check-emblemweave-compat: {message}; "
        f"retrying in {delay:g}s (attempt {attempt}/{attempts})",
        flush=True,
    )
    time.sleep(delay)


def check_mirror(
    trinity: Path,
    emblemweave: Path,
    remote: str,
    ref: str,
    attempts: int,
    delay: float,
) -> int:
    last_result = None
    last_sha = ""
    moved_on_last_attempt = False

    for attempt in range(1, attempts + 1):
        try:
            tested = fetch_latest(emblemweave, remote, ref)
        except DirtyCheckout as exc:
            print(
                f"check-emblemweave-compat: refusing to update the EmblemWeave "
                f"checkout: {exc}",
                file=sys.stderr,
            )
            return 1
        except GitError as exc:
            message = f"cannot read the latest EmblemWeave main: {exc}"
            if attempt < attempts:
                wait_retry(message, attempt, attempts, delay)
                continue
            print(
                f"check-emblemweave-compat: {message}; "
                f"gave up after {attempts} attempt(s)",
                file=sys.stderr,
            )
            return 1

        result = run_check(emblemweave, trinity)
        last_result = result
        last_sha = tested

        try:
            current = remote_sha(emblemweave, remote, ref)
        except GitError as exc:
            moved_on_last_attempt = False
            message = f"cannot confirm EmblemWeave main after the check: {exc}"
            if attempt < attempts:
                wait_retry(message, attempt, attempts, delay)
                continue
            emit(result)
            print(
                f"check-emblemweave-compat: {message}; "
                f"gave up after {attempts} attempt(s)",
                file=sys.stderr,
            )
            return 1

        if current != tested:
            moved_on_last_attempt = True
            if attempt < attempts:
                print(
                    f"check-emblemweave-compat: EmblemWeave main moved from "
                    f"{tested[:12]} to {current[:12]} during the check; "
                    f"retrying with the latest commit (attempt {attempt}/{attempts})",
                    flush=True,
                )
                continue
            continue

        moved_on_last_attempt = False
        if result.returncode == 0:
            emit(result)
            print(
                f"check-emblemweave-compat: verified against EmblemWeave main "
                f"{tested[:12]} (attempt {attempt}/{attempts})",
                flush=True,
            )
            return 0

        if attempt < attempts:
            wait_retry(
                f"check failed against EmblemWeave main {tested[:12]} "
                "in case a simultaneous EmblemWeave push is still landing",
                attempt,
                attempts,
                delay,
            )
            continue

    if last_result is not None:
        emit(last_result)
    if moved_on_last_attempt:
        print(
            f"check-emblemweave-compat: EmblemWeave main kept moving during the "
            f"check; tried {attempts} time(s), last checked {last_sha[:12]}",
            file=sys.stderr,
        )
    else:
        print(
            f"check-emblemweave-compat: check failed against the latest "
            f"EmblemWeave main {last_sha[:12]} after {attempts} attempt(s)",
            file=sys.stderr,
        )
    if last_result is not None and last_result.returncode not in (0, None):
        return last_result.returncode
    return 1


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument(
        "--trinity",
        default=str(DEFAULT_TRINITY),
        metavar="PATH",
        help="Trinity checkout (default: this repository)",
    )
    parser.add_argument(
        "--emblemweave",
        default="EmblemWeave",
        metavar="PATH",
        help="EmblemWeave git checkout (default: EmblemWeave)",
    )
    parser.add_argument(
        "--remote",
        default="origin",
        metavar="NAME",
        help="git remote that names EmblemWeave (default: origin)",
    )
    parser.add_argument(
        "--ref",
        default="refs/heads/main",
        metavar="REF",
        help="EmblemWeave branch to check (default: refs/heads/main)",
    )
    parser.add_argument(
        "--attempts",
        type=int,
        default=6,
        metavar="N",
        help="maximum check attempts including retries (default: 6)",
    )
    parser.add_argument(
        "--delay",
        type=float,
        default=3.0,
        metavar="SECONDS",
        help="wait between retries while EmblemWeave main is unchanged (default: 3)",
    )
    args = parser.parse_args(argv)
    if args.attempts < 1:
        parser.error("--attempts must be at least 1")
    if args.delay < 0:
        parser.error("--delay must not be negative")

    trinity = Path(args.trinity).resolve()
    emblemweave = Path(args.emblemweave).resolve()
    if not trinity.is_dir():
        print(f"check-emblemweave-compat: Trinity checkout {trinity} does not exist", file=sys.stderr)
        return 1
    if not emblemweave.is_dir():
        print(
            f"check-emblemweave-compat: EmblemWeave checkout {emblemweave} does not exist",
            file=sys.stderr,
        )
        return 1
    probe = git(emblemweave, ["rev-parse", "--is-inside-work-tree"], timeout=60)
    if probe.returncode != 0 or probe.stdout.strip() != "true":
        print(
            f"check-emblemweave-compat: {emblemweave} is not a git working tree",
            file=sys.stderr,
        )
        return 1

    return check_mirror(
        trinity,
        emblemweave,
        args.remote,
        args.ref,
        args.attempts,
        args.delay,
    )


if __name__ == "__main__":
    sys.exit(main())
