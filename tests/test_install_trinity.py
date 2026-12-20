import contextlib
import io
import os
import stat
import tarfile
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest import mock

from tools import install_trinity as inst


def write_file(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


class SafeMemberTests(unittest.TestCase):
    def test_accepts_normal_relative_paths(self):
        self.assertEqual(inst.safe_member("TrinityCore/lib/libTrinity.so").as_posix(), "TrinityCore/lib/libTrinity.so")
        self.assertEqual(inst.safe_member("TrinityCore\\plugin.json").as_posix(), "TrinityCore/plugin.json")

    def test_rejects_traversal_absolute_and_drive_paths(self):
        for bad in ("../evil", "TrinityCore/../../evil", "/etc/passwd", "C:/Windows/x", "a\\..\\b", "a:b/c", ""):
            with self.subTest(path=bad):
                with self.assertRaises(SystemExit):
                    inst.safe_member(bad)


class ChecksumTests(unittest.TestCase):
    def test_reads_a_valid_entry_and_rejects_bad_ones(self):
        good = "a" * 64
        text = f"# comment\n{good}  Trinity-v1-linux-x64.tar.gz\n"
        self.assertEqual(inst.checksum_for(text, "Trinity-v1-linux-x64.tar.gz"), good)
        with self.assertRaises(SystemExit):
            inst.checksum_for(text, "other.tar.gz")
        with self.assertRaises(SystemExit):
            inst.checksum_for("abc  Trinity-v1-linux-x64.tar.gz\n", "Trinity-v1-linux-x64.tar.gz")
        self.assertEqual(inst.checksum_for(f"{'B' * 64} *file.zip\n", "file.zip"), "b" * 64)


class ExtractTests(unittest.TestCase):
    def test_zip_extracts_regular_payload(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            archive = root / "Trinity-v1-windows-x64.zip"
            with zipfile.ZipFile(archive, "w") as z:
                z.writestr("TrinityCore/plugin.json", "{}")
                z.writestr("TrinityCore/exefs/Trinity.dll", "MZ")
            stage = root / "stage"
            stage.mkdir()
            payload = inst.extract(archive, stage)
            self.assertEqual((payload / "plugin.json").read_text(encoding="utf-8"), "{}")
            self.assertTrue((payload / "exefs" / "Trinity.dll").is_file())

    def test_zip_rejects_traversal_duplicates_and_links(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            cases = {}

            traversal = root / "traversal.zip"
            with zipfile.ZipFile(traversal, "w") as z:
                z.writestr("../evil.txt", "x")
            cases["traversal"] = (traversal, "unsafe archive path")

            duplicate = root / "duplicate.zip"
            with zipfile.ZipFile(duplicate, "w") as z:
                z.writestr("TrinityCore/plugin.json", "{}")
                z.writestr("TrinityCore/plugin.json", "{}")
            cases["duplicate"] = (duplicate, "duplicate archive path")

            case_duplicate = root / "case-duplicate.zip"
            with zipfile.ZipFile(case_duplicate, "w") as z:
                z.writestr("TrinityCore/plugin.json", "{}")
                z.writestr("TrinityCore/Plugin.json", "{}")
            cases["case-duplicate"] = (case_duplicate, "duplicate archive path")

            link = root / "link.zip"
            with zipfile.ZipFile(link, "w") as z:
                info = zipfile.ZipInfo("TrinityCore/link")
                info.external_attr = (stat.S_IFLNK | 0o777) << 16
                z.writestr(info, "plugin.json")
            cases["link"] = (link, "unsafe archive link")

            for name, (archive, message) in cases.items():
                with self.subTest(case=name):
                    stage = root / f"stage-{name}"
                    stage.mkdir()
                    with self.assertRaises(SystemExit) as caught:
                        inst.extract(archive, stage)
                    self.assertIn(message, str(caught.exception))
                    self.assertFalse((root / "evil.txt").exists())

    def test_tar_extracts_regular_and_rejects_links(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            archive = root / "Trinity-v1-linux-x64.tar.gz"
            with tarfile.open(archive, "w:gz") as tar:
                info = tarfile.TarInfo("TrinityCore/plugin.json")
                data = b"{}"
                info.size = len(data)
                tar.addfile(info, io.BytesIO(data))
                lib = tarfile.TarInfo("TrinityCore/lib/libTrinity.so")
                lib.size = 2
                tar.addfile(lib, io.BytesIO(b"MZ"))
            stage = root / "stage"
            stage.mkdir()
            payload = inst.extract(archive, stage)
            self.assertTrue((payload / "lib" / "libTrinity.so").is_file())
            self.assertTrue(os.stat(payload / "lib" / "libTrinity.so").st_mode & 0o111)

            for name, link_type in (("symlink", tarfile.SYMTYPE), ("hardlink", tarfile.LNKTYPE)):
                with self.subTest(case=name):
                    bad = root / f"{name}.tar.gz"
                    with tarfile.open(bad, "w:gz") as tar:
                        member = tarfile.TarInfo("TrinityCore/bad")
                        member.type = link_type
                        member.linkname = "plugin.json"
                        tar.addfile(member)
                    bad_stage = root / f"stage-{name}"
                    bad_stage.mkdir()
                    with self.assertRaises(SystemExit) as caught:
                        inst.extract(bad, bad_stage)
                    self.assertIn("unsafe archive link", str(caught.exception))

    def test_limits_and_special_entries(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)

            fifo_zip = root / "fifo.zip"
            with zipfile.ZipFile(fifo_zip, "w") as z:
                info = zipfile.ZipInfo("TrinityCore/fifo")
                info.external_attr = (stat.S_IFIFO | 0o600) << 16
                z.writestr(info, "")
            stage = root / "stage-fifo-zip"
            stage.mkdir()
            with self.assertRaises(SystemExit) as caught:
                inst.extract(fifo_zip, stage)
            self.assertIn("unsafe archive entry type", str(caught.exception))

            fifo_tar = root / "fifo.tar.gz"
            with tarfile.open(fifo_tar, "w:gz") as tar:
                member = tarfile.TarInfo("TrinityCore/fifo")
                member.type = tarfile.FIFOTYPE
                tar.addfile(member)
            tar_stage = root / "stage-fifo-tar"
            tar_stage.mkdir()
            with self.assertRaises(SystemExit) as caught:
                inst.extract(fifo_tar, tar_stage)
            self.assertIn("unsafe archive entry type", str(caught.exception))

            big_zip = root / "big.zip"
            with zipfile.ZipFile(big_zip, "w") as z:
                z.writestr("TrinityCore/plugin.json", "0123456789abcdef")
            big_stage = root / "stage-big"
            big_stage.mkdir()
            with mock.patch.object(inst, "MAX_MEMBER_BYTES", 8):
                with self.assertRaises(SystemExit) as caught:
                    inst.extract(big_zip, big_stage)
            self.assertIn("too large", str(caught.exception))


class InstallTests(unittest.TestCase):
    def test_install_preserves_settings_and_refuses_downgrade(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            payload = root / "payload"
            write_file(payload / "plugin.json", '{"version":"0.3.0"}')
            write_file(payload / "exefs" / "Trinity.dll", "new")
            mods = root / "mods"
            write_file(mods / "TrinityCore" / "plugin.json", '{"version":"0.2.0"}')
            write_file(mods / "TrinityCore" / ".nxp-settings.ini", "trinity.enabled=1\n")
            write_file(mods / "TrinityCore" / "user-note.txt", "keep")

            with contextlib.redirect_stdout(io.StringIO()):
                target = inst.install(payload, mods, force=False)
            self.assertEqual((target / "plugin.json").read_text(encoding="utf-8"), '{"version":"0.3.0"}')
            self.assertEqual((target / "exefs" / "Trinity.dll").read_text(encoding="utf-8"), "new")
            self.assertEqual((target / ".nxp-settings.ini").read_text(encoding="utf-8"), "trinity.enabled=1\n")
            self.assertEqual((target / "user-note.txt").read_text(encoding="utf-8"), "keep")

            older = root / "older"
            write_file(older / "plugin.json", '{"version":"0.2.5"}')
            write_file(older / "exefs" / "Trinity.dll", "old")
            with contextlib.redirect_stdout(io.StringIO()):
                inst.install(older, mods, force=False)
            self.assertEqual((target / "plugin.json").read_text(encoding="utf-8"), '{"version":"0.3.0"}')
            self.assertEqual((target / "exefs" / "Trinity.dll").read_text(encoding="utf-8"), "new")

            with contextlib.redirect_stdout(io.StringIO()):
                inst.install(older, mods, force=True)
            self.assertEqual((target / "exefs" / "Trinity.dll").read_text(encoding="utf-8"), "old")
            self.assertEqual((target / ".nxp-settings.ini").read_text(encoding="utf-8"), "trinity.enabled=1\n")

    def test_install_rejects_payload_symlinks(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            payload = root / "payload"
            write_file(payload / "plugin.json", '{"version":"0.3.0"}')
            outside = root / "outside.txt"
            outside.write_text("secret", encoding="utf-8")
            os.symlink(outside, payload / "leak.txt")
            mods = root / "mods"
            write_file(mods / "TrinityCore" / "plugin.json", '{"version":"0.2.0"}')
            with self.assertRaises(SystemExit):
                inst.install(payload, mods, force=True)
            # The target is checked before any file is replaced.
            self.assertEqual((mods / "TrinityCore" / "plugin.json").read_text(encoding="utf-8"), '{"version":"0.2.0"}')
            self.assertFalse((mods / "TrinityCore" / "leak.txt").exists())


class VersionTests(unittest.TestCase):
    def test_version_tuple_parses_three_parts(self):
        self.assertEqual(inst.version_tuple("0.3.0"), (0, 3, 0))
        self.assertEqual(inst.version_tuple("1.2"), (1, 2, 0))
        self.assertEqual(inst.version_tuple("bad"), (0, 0, 0))


if __name__ == "__main__":
    unittest.main()
