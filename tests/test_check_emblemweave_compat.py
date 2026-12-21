import os
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "tools" / "check_emblemweave_compat.py"
CANONICAL = "apps/emblemweave/src/modclass.rs"
MIRROR = "integrations/launcher-plugins/mod_compat.rs"

CHECKER = """\
import os
import pathlib
import subprocess
import sys

args = sys.argv[1:]
extra = list(args)
trinity = None
if "--trinity" in extra:
    index = extra.index("--trinity")
    if index + 1 >= len(extra):
        print("check_mod_compat.py: error: --trinity needs a path", file=sys.stderr)
        sys.exit(2)
    trinity = pathlib.Path(extra[index + 1])
    del extra[index : index + 2]
if extra or trinity is None:
    print(f"check_mod_compat.py: error: unrecognized arguments: {' '.join(extra)}", file=sys.stderr)
    sys.exit(2)

log = os.environ.get("CHECK_LOG")
if log:
    with open(log, "a", encoding="utf-8") as stream:
        stream.write("check\\n")

trigger = os.environ.get("CHECK_TRIGGER")
if trigger:
    subprocess.run([sys.executable, trigger], check=True)

root = pathlib.Path(__file__).resolve().parents[1]
canonical = (root / "__CANONICAL__").read_text(encoding="utf-8")
mirror = (trinity / "__MIRROR__").read_text(encoding="utf-8")
if canonical != mirror:
    print("check-mod-compat: mirror differs from canonical", file=sys.stderr)
    sys.exit(1)
print("check-mod-compat: ok (fixture)")
""".replace("__CANONICAL__", CANONICAL).replace("__MIRROR__", MIRROR)

OLD_CHECKER = """\
import os
import sys

log = os.environ.get("CHECK_LOG")
if log:
    with open(log, "a", encoding="utf-8") as stream:
        stream.write("check\\n")
print("check_mod_compat.py: error: unrecognized arguments: --trinity .", file=sys.stderr)
sys.exit(2)
"""

TRIGGER = """\
import os
import pathlib
import subprocess
import sys

pusher = pathlib.Path(os.environ["PUSHER"])
target = pusher / os.environ.get("TRIGGER_FILE", "apps/emblemweave/src/modclass.rs")
counter = os.environ.get("TRIGGER_COUNTER")
once = os.environ.get("TRIGGER_ONCE")
if once:
    lock = pathlib.Path(once)
    if lock.exists():
        sys.exit(0)
    lock.write_text("done", encoding="utf-8")
    content = os.environ["TRIGGER_CONTENT"]
elif counter:
    count_path = pathlib.Path(counter)
    count = int(count_path.read_text(encoding="utf-8")) if count_path.exists() else 0
    count += 1
    count_path.write_text(str(count), encoding="utf-8")
    content = os.environ["TRIGGER_PREFIX"] + str(count)
else:
    content = os.environ["TRIGGER_CONTENT"]
target.parent.mkdir(parents=True, exist_ok=True)
target.write_text(content, encoding="utf-8")
subprocess.run(["git", "-C", str(pusher), "add", os.environ.get("TRIGGER_FILE", "apps/emblemweave/src/modclass.rs")], check=True, capture_output=True)
subprocess.run(["git", "-C", str(pusher), "commit", "-m", "fixture update"], check=True, capture_output=True)
subprocess.run(["git", "-C", str(pusher), "push", "origin", "main"], check=True, capture_output=True)
"""


def run_git(repo: Path, *args: str, check: bool = True) -> subprocess.CompletedProcess:
    result = subprocess.run(
        ["git", "-C", str(repo), *args],
        capture_output=True,
        text=True,
        check=False,
    )
    if check and result.returncode != 0:
        raise AssertionError(f"git {' '.join(args)} failed: {result.stderr or result.stdout}")
    return result


class EmblemWeaveCompatWrapperTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.remote = self.root / "EmblemWeave.git"
        subprocess.run(
            ["git", "init", "--bare", "-b", "main", str(self.remote)],
            check=True,
            capture_output=True,
            text=True,
        )
        self.seed = self.root / "seed"
        subprocess.run(
            ["git", "clone", str(self.remote), str(self.seed)],
            check=True,
            capture_output=True,
            text=True,
        )
        run_git(self.seed, "config", "user.name", "Fixture")
        run_git(self.seed, "config", "user.email", "fixture@example.com")
        self.pusher = None
        self.emblem = None
        self.trinity = self.root / "Trinity"
        self.mirror_path = self.trinity / MIRROR
        self.mirror_path.parent.mkdir(parents=True)
        self.trigger = self.root / "trigger.py"
        self.trigger.write_text(TRIGGER, encoding="utf-8")
        self.head = ""

    def commit_seed(self, canonical: str, checker: str = CHECKER) -> str:
        target = self.seed / CANONICAL
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(canonical, encoding="utf-8")
        script = self.seed / "tools" / "check_mod_compat.py"
        script.parent.mkdir(parents=True, exist_ok=True)
        script.write_text(checker, encoding="utf-8")
        run_git(self.seed, "add", "-A")
        run_git(self.seed, "commit", "-m", "fixture update")
        run_git(self.seed, "push", "-u", "origin", "main")
        self.head = run_git(self.seed, "rev-parse", "HEAD").stdout.strip()
        return self.head

    def clone_checkout(self, name: str = "EmblemWeave") -> Path:
        path = self.root / name
        subprocess.run(
            ["git", "clone", str(self.remote), str(path)],
            check=True,
            capture_output=True,
            text=True,
        )
        run_git(path, "config", "user.name", "Fixture")
        run_git(path, "config", "user.email", "fixture@example.com")
        return path

    def make_pusher(self) -> Path:
        self.pusher = self.clone_checkout("pusher")
        return self.pusher

    def run_wrapper(self, mirror: str, args=None, env=None, emblem=None) -> subprocess.CompletedProcess:
        self.mirror_path.parent.mkdir(parents=True, exist_ok=True)
        self.mirror_path.write_text(mirror, encoding="utf-8")
        if emblem is None:
            if self.emblem is None:
                self.emblem = self.clone_checkout()
            emblem = self.emblem
        command = [
            sys.executable,
            str(SCRIPT),
            "--trinity",
            str(self.trinity),
            "--emblemweave",
            str(emblem),
            "--attempts",
            "3",
            "--delay",
            "0",
        ]
        if args:
            command.extend(args)
        full_env = os.environ.copy()
        full_env["GIT_TERMINAL_PROMPT"] = "0"
        full_env["PYTHONDONTWRITEBYTECODE"] = "1"
        if env:
            full_env.update(env)
        return subprocess.run(command, capture_output=True, text=True, env=full_env, timeout=30)

    def test_aligned_checkout_passes_in_one_attempt(self):
        self.commit_seed("rule-v1")
        log = self.root / "checks.log"
        result = self.run_wrapper("rule-v1", env={"CHECK_LOG": str(log)})
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("check-mod-compat: ok (fixture)", result.stdout)
        self.assertIn("verified against EmblemWeave main", result.stdout)
        self.assertIn("(attempt 1/3)", result.stdout)
        self.assertEqual(len(log.read_text(encoding="utf-8").splitlines()), 1)

    def test_stale_checkout_fetches_latest_main_before_checking(self):
        old = self.commit_seed("rule-v1")
        self.emblem = self.clone_checkout()
        new = self.commit_seed("rule-v2")
        self.assertNotEqual(old, new)
        log = self.root / "checks.log"
        result = self.run_wrapper("rule-v2", env={"CHECK_LOG": str(log)})
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("rule-v2", (self.emblem / CANONICAL).read_text(encoding="utf-8"))
        self.assertEqual(run_git(self.emblem, "rev-parse", "HEAD").stdout.strip(), new)
        self.assertEqual(len(log.read_text(encoding="utf-8").splitlines()), 1)

    def test_stable_drift_fails_after_retries(self):
        self.commit_seed("rule-v1")
        log = self.root / "checks.log"
        result = self.run_wrapper(
            "rule-v2",
            args=["--attempts", "2", "--delay", "0"],
            env={"CHECK_LOG": str(log)},
        )
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("mirror differs from canonical", result.stderr)
        self.assertIn("check failed against the latest EmblemWeave main", result.stderr)
        self.assertIn("after 2 attempt(s)", result.stderr)
        self.assertEqual(len(log.read_text(encoding="utf-8").splitlines()), 2)

    def test_grace_retry_waits_for_simultaneous_emblemweave_push(self):
        self.commit_seed("rule-v2", OLD_CHECKER)
        self.emblem = self.clone_checkout()
        new_checker = self.seed / "tools" / "check_mod_compat.py"
        new_checker.write_text(CHECKER, encoding="utf-8")
        run_git(self.seed, "add", "-A")
        run_git(self.seed, "commit", "-m", "support --trinity")
        new_head = run_git(self.seed, "rev-parse", "HEAD").stdout.strip()
        log = self.root / "checks.log"
        self.mirror_path.write_text("rule-v2", encoding="utf-8")
        env = os.environ.copy()
        env["GIT_TERMINAL_PROMPT"] = "0"
        env["PYTHONDONTWRITEBYTECODE"] = "1"
        env["CHECK_LOG"] = str(log)
        process = subprocess.Popen(
            [
                sys.executable,
                str(SCRIPT),
                "--trinity",
                str(self.trinity),
                "--emblemweave",
                str(self.emblem),
                "--attempts",
                "4",
                "--delay",
                "1.0",
            ],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            env=env,
        )
        try:
            deadline = time.monotonic() + 10
            while time.monotonic() < deadline:
                if log.exists() and log.read_text(encoding="utf-8").strip():
                    break
                if process.poll() is not None:
                    break
                time.sleep(0.01)
            self.assertTrue(log.exists() and log.read_text(encoding="utf-8").strip())
            self.assertIsNone(process.poll())
            run_git(self.seed, "push", "origin", "main")
            stdout, stderr = process.communicate(timeout=20)
        finally:
            if process.poll() is None:
                process.kill()
                process.communicate()
        self.assertEqual(process.returncode, 0, stderr)
        self.assertIn("retrying", stdout)
        self.assertIn("check-mod-compat: ok (fixture)", stdout)
        self.assertEqual(run_git(self.emblem, "rev-parse", "HEAD").stdout.strip(), new_head)
        self.assertGreaterEqual(len(log.read_text(encoding="utf-8").splitlines()), 2)

    def test_main_moving_after_passing_check_triggers_recheck(self):
        self.commit_seed("rule-v1")
        self.emblem = self.clone_checkout()
        self.make_pusher()
        marker = self.root / "moved-once"
        log = self.root / "checks.log"
        env = {
            "CHECK_LOG": str(log),
            "CHECK_TRIGGER": str(self.trigger),
            "PUSHER": str(self.pusher),
            "TRIGGER_ONCE": str(marker),
            "TRIGGER_CONTENT": "rule-v2",
        }
        result = self.run_wrapper("rule-v1", env=env)
        self.assertNotEqual(result.returncode, 0)
        combined = result.stdout + result.stderr
        self.assertIn("EmblemWeave main moved from", combined)
        self.assertIn("mirror differs from canonical", result.stderr)
        self.assertIn("check failed against the latest EmblemWeave main", result.stderr)
        self.assertGreaterEqual(len(log.read_text(encoding="utf-8").splitlines()), 2)
        head = run_git(self.emblem, "rev-parse", "HEAD").stdout.strip()
        self.assertEqual(head, run_git(self.pusher, "rev-parse", "HEAD").stdout.strip())

    def test_dirty_checkout_is_not_reset(self):
        original = self.commit_seed("rule-v1")
        self.emblem = self.clone_checkout()
        modified = self.emblem / CANONICAL
        modified.write_text("local edit", encoding="utf-8")
        result = self.run_wrapper("rule-v1")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("refusing to update the EmblemWeave checkout", result.stderr)
        self.assertIn("modified tracked files", result.stderr)
        self.assertEqual(modified.read_text(encoding="utf-8"), "local edit")
        self.assertEqual(run_git(self.emblem, "rev-parse", "HEAD").stdout.strip(), original)

    def test_untracked_files_do_not_block_checkout(self):
        self.commit_seed("rule-v1")
        self.emblem = self.clone_checkout()
        (self.emblem / "local-notes.txt").write_text("keep me", encoding="utf-8")
        result = self.run_wrapper("rule-v1")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual((self.emblem / "local-notes.txt").read_text(encoding="utf-8"), "keep me")

    def test_main_that_keeps_moving_fails_with_clear_error(self):
        self.commit_seed("rule-v0")
        self.emblem = self.clone_checkout()
        self.make_pusher()
        log = self.root / "checks.log"
        counter = self.root / "counter"
        env = {
            "CHECK_LOG": str(log),
            "CHECK_TRIGGER": str(self.trigger),
            "PUSHER": str(self.pusher),
            "TRIGGER_COUNTER": str(counter),
            "TRIGGER_PREFIX": "rule-v",
        }
        result = self.run_wrapper("rule-v0", env=env)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("kept moving during the check", result.stderr)
        self.assertEqual(len(log.read_text(encoding="utf-8").splitlines()), 3)


if __name__ == "__main__":
    unittest.main()
