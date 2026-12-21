import contextlib
import io
import json
import shutil
import stat
import sys
import tarfile
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest import mock

from tools import package_release
from tools import verify_published_release as verifier

REPO_ROOT = Path(__file__).resolve().parent.parent
VERSION = "0.4.0"
TAG = "v0.4.0"
REPO = "XiONDiGiTaL/Trinity"


def sha256(path: Path) -> str:
    import hashlib

    return hashlib.sha256(path.read_bytes()).hexdigest()


def pe_dll(markers: bytes) -> bytes:
    data = bytearray(0x200)
    data[:2] = b"MZ"
    pe = 0x80
    data[0x3C:0x40] = pe.to_bytes(4, "little")
    data[pe:pe + 4] = b"PE\0\0"
    data[pe + 4:pe + 6] = (0x8664).to_bytes(2, "little")
    data[pe + 22:pe + 24] = (0x2000).to_bytes(2, "little")
    data[pe + 24:pe + 26] = (0x20B).to_bytes(2, "little")
    return bytes(data) + markers


def elf_binary(shared: bool, markers: bytes) -> bytes:
    data = bytearray(64)
    data[:4] = b"\x7fELF"
    data[4] = 2
    data[5] = 1
    data[16:18] = (3 if shared else 2).to_bytes(2, "little")
    data[18:20] = (62).to_bytes(2, "little")
    return bytes(data) + markers


def fake_repo_root(tmp: Path, stale_docs: dict[str, str] | None = None) -> Path:
    root = tmp / "fake-root"
    (root / "plugins" / "trinity_core").mkdir(parents=True)
    (root / "examples" / "notice_demo").mkdir(parents=True)
    (root / "src").mkdir(parents=True)
    shutil.copy2(REPO_ROOT / "plugins" / "trinity_core" / "plugin.json",
                 root / "plugins" / "trinity_core" / "plugin.json")
    shutil.copy2(REPO_ROOT / "examples" / "notice_demo" / "plugin.json",
                 root / "examples" / "notice_demo" / "plugin.json")
    shutil.copy2(REPO_ROOT / "README.md", root / "README.md")
    shutil.copy2(REPO_ROOT / "LICENSE", root / "LICENSE")
    shutil.copy2(REPO_ROOT / "src" / "registry_client.cpp", root / "src" / "registry_client.cpp")
    shutil.copytree(REPO_ROOT / "docs", root / "docs")
    shutil.copytree(REPO_ROOT / "include", root / "include")
    for relative, text in (stale_docs or {}).items():
        (root / relative).write_text(text, encoding="utf-8")
    return root


def run_packager(root: Path, tmp: Path, out: Path) -> None:
    core_markers = (
        b"trinity_get_interface trinity.compat trinity_version_string "
        b"trinity_abi_version trinity_version_info nxp.notice nxmod_init "
        b"nxmod_shutdown nxp_get_plugin "
        b"TRINITY_CORE:version=0.4.0;abi=1;"
    )
    demo_markers = b"nxp_get_plugin nxmod_init nxp.notice"
    binaries = {
        "Trinity.dll": pe_dll(core_markers),
        "NxpNoticeDemo.dll": pe_dll(demo_markers),
        "libTrinity.so": elf_binary(True, core_markers),
        "libNxpNoticeDemo.so": elf_binary(True, demo_markers),
        "trinity-compat": elf_binary(False, b"trinity-compat"),
    }
    paths = {}
    for name, data in binaries.items():
        path = tmp / name
        path.write_bytes(data)
        paths[name] = path
    argv = [
        "package_release.py",
        "--version", VERSION,
        "--windows", str(paths["Trinity.dll"]),
        "--notice-demo-windows", str(paths["NxpNoticeDemo.dll"]),
        "--linux", str(paths["libTrinity.so"]),
        "--notice-demo-linux", str(paths["libNxpNoticeDemo.so"]),
        "--compat", str(paths["trinity-compat"]),
        "--out", str(out),
    ]
    with mock.patch.object(package_release, "ROOT", root), mock.patch.object(sys, "argv", argv):
        with contextlib.redirect_stdout(io.StringIO()):
            package_release.main()


def release_view_for(out: Path) -> dict:
    names = [
        f"Trinity-v{VERSION}-windows-x64.zip",
        f"Trinity-v{VERSION}-linux-x64.tar.gz",
        "SHA256SUMS",
        "release.json",
    ]
    assets = []
    for name in names:
        path = out / name
        assets.append({
            "name": name,
            "size": path.stat().st_size,
            "digest": "sha256:" + sha256(path),
            "state": "uploaded",
        })
    return {
        "tagName": TAG,
        "name": f"Trinity {VERSION}",
        "isDraft": False,
        "isPrerelease": False,
        "publishedAt": "2026-12-21T13:31:05Z",
        "url": f"https://github.com/{REPO}/releases/tag/{TAG}",
        "assets": assets,
    }


def make_release(tmp: Path, stale_docs: dict[str, str] | None = None) -> tuple[Path, dict]:
    out = tmp / "dist"
    root = REPO_ROOT if stale_docs is None else fake_repo_root(tmp, stale_docs)
    run_packager(root, tmp, out)
    return out, release_view_for(out)


class StaleTextTests(unittest.TestCase):
    def test_current_repository_docs_do_not_have_stale_release_status_text(self):
        self.assertEqual(verifier.stale_release_text((REPO_ROOT / "README.md").read_text(encoding="utf-8"), VERSION), [])
        self.assertEqual(
            verifier.stale_release_text((REPO_ROOT / "docs" / "INSTALL.md").read_text(encoding="utf-8"), VERSION),
            [],
        )
        self.assertEqual(
            verifier.stale_release_text(
                (REPO_ROOT / "docs" / "COMPATIBILITY.md").read_text(encoding="utf-8"), VERSION
            ),
            [],
        )

    def test_catches_latest_published_version_mismatch(self):
        findings = verifier.stale_release_text(
            "The latest published Trinity release is 0.3.0. The 0.4.0 build is current.",
            VERSION,
        )
        self.assertTrue(any("names 0.3.0, expected 0.4.0" in message for _, message in findings))
        markdown_findings = verifier.stale_release_text("Latest published release: **0.4.0**\n", VERSION)
        self.assertEqual(markdown_findings, [])
        for text in (
            "Latest release is 0.3.0.",
            "Latest stable release: 0.3.0",
        ):
            with self.subTest(text=text):
                findings = verifier.stale_release_text(text, VERSION)
                self.assertTrue(any("names 0.3.0, expected 0.4.0" in message for _, message in findings))

    def test_catches_unpublished_release_wording_without_matching_log_statements(self):
        for text in (
            "0.4.0 is not yet tagged or published.",
            "0.4.0 is not published yet.",
            "The 0.4.0 release has not been released yet.",
            "0.4.0 has not yet been released.",
            "The 0.4.0 changes are being prepared for a later release.",
            "Do not use an unpublished 0.4.0 development artifact.",
        ):
            with self.subTest(text=text):
                self.assertTrue(verifier.stale_release_text(text, VERSION))
        self.assertEqual(verifier.stale_release_text("Raw logs are not published.", VERSION), [])


class VerifyPublishedReleaseTests(unittest.TestCase):
    def test_valid_release_package_passes(self):
        with tempfile.TemporaryDirectory() as tmp:
            out, view = make_release(Path(tmp))
            self.assertEqual(verifier.verify_release(VERSION, TAG, REPO, view, out), [])
            release_json = Path(tmp) / "release-view.json"
            release_json.write_text(json.dumps(view), encoding="utf-8")
            stdout = io.StringIO()
            with contextlib.redirect_stdout(stdout):
                code = verifier.main([
                    "--version", VERSION,
                    "--tag", TAG,
                    "--repo", REPO,
                    "--release-json", str(release_json),
                    "--assets-dir", str(out),
                ])
            self.assertEqual(code, 0)
            self.assertIn("PASS:", stdout.getvalue())

    def test_catches_stale_release_status_text_in_packaged_docs(self):
        stale_install = (
            "# Installing Trinity\n\n"
            "The latest published Trinity release is 0.3.0. The 0.4.0 source is being "
            "prepared for a later release and is not published yet.\n"
        )
        with tempfile.TemporaryDirectory() as tmp:
            out, view = make_release(Path(tmp), {"docs/INSTALL.md": stale_install})
            errors = verifier.verify_release(VERSION, TAG, REPO, view, out)
            joined = "\n".join(errors)
            self.assertIn("docs/INSTALL.md", joined)
            self.assertIn("latest published release names 0.3.0, expected 0.4.0", joined)
            self.assertIn("not published yet", joined)
            self.assertIn("still being prepared", joined)
            self.assertIn("Windows and Linux archives", joined)
            self.assertEqual(joined.count("latest published release names 0.3.0, expected 0.4.0"), 1)

    def test_catches_not_yet_published_readme_text(self):
        stale_readme = (
            "# Trinity\n\nLatest published release: **0.3.0**\n\n"
            "The 0.4.0 source is release-ready but not yet tagged or published.\n"
        )
        with tempfile.TemporaryDirectory() as tmp:
            out, view = make_release(Path(tmp), {"README.md": stale_readme})
            errors = verifier.verify_release(VERSION, TAG, REPO, view, out)
            joined = "\n".join(errors)
            self.assertIn("TrinityCore/README.md", joined)
            self.assertIn("not yet tagged", joined)

    def test_catches_checksum_and_github_digest_mismatches(self):
        with tempfile.TemporaryDirectory() as tmp:
            out, view = make_release(Path(tmp))
            windows_name = f"Trinity-v{VERSION}-windows-x64.zip"
            linux_name = f"Trinity-v{VERSION}-linux-x64.tar.gz"
            sums_path = out / "SHA256SUMS"
            lines = sums_path.read_text(encoding="utf-8").splitlines()
            lines[0] = "0" * 64 + "  " + windows_name
            sums_path.write_text("\n".join(lines) + "\n", encoding="utf-8")
            view["assets"][1]["digest"] = "sha256:" + "0" * 64
            errors = verifier.verify_release(VERSION, TAG, REPO, view, out)
            joined = "\n".join(errors)
            self.assertIn(f"SHA256SUMS checksum for {windows_name} does not match", joined)
            self.assertIn(f"published asset {linux_name} GitHub sha256 digest does not match", joined)

    def test_catches_bad_release_metadata(self):
        with tempfile.TemporaryDirectory() as tmp:
            out, view = make_release(Path(tmp))
            metadata_path = out / "release.json"
            metadata = json.loads(metadata_path.read_text(encoding="utf-8"))
            metadata["version"] = "0.3.0"
            metadata["abi"] = {"min": 1, "max": 2}
            metadata["nxmod_api"] = 6
            metadata["notice"]["version"] = 2
            metadata["components"][1]["version"] = "0.1.0"
            metadata["artifacts"][0]["bytes"] = 1
            metadata["artifacts"][0]["sha256"] = "0" * 64
            metadata_path.write_text(json.dumps(metadata, indent=2) + "\n", encoding="utf-8")
            view = release_view_for(out)
            errors = verifier.verify_release(VERSION, TAG, REPO, view, out)
            joined = "\n".join(errors)
            self.assertIn("release.json version is '0.3.0', expected 0.4.0", joined)
            self.assertIn("release.json abi", joined)
            self.assertIn("release.json nxmod_api is 6, expected 7", joined)
            self.assertIn("release.json notice metadata", joined)
            self.assertIn("Notice Demo version is '0.1.0'", joined)
            self.assertIn("release.json artifact", joined)

    def test_catches_bad_release_state_and_asset_list(self):
        with tempfile.TemporaryDirectory() as tmp:
            out, view = make_release(Path(tmp))
            view["isDraft"] = True
            view["isPrerelease"] = True
            view["name"] = "Trinity 0.3.0"
            view["assets"] = [asset for asset in view["assets"] if asset["name"] != "SHA256SUMS"]
            view["assets"].append({"name": "extra.txt", "size": 1, "digest": "sha256:" + "0" * 64, "state": "uploaded"})
            errors = verifier.verify_release(VERSION, TAG, REPO, view, out)
            joined = "\n".join(errors)
            self.assertIn("still a draft", joined)
            self.assertIn("marked prerelease", joined)
            self.assertIn("published release name", joined)
            self.assertIn("missing assets: SHA256SUMS", joined)
            self.assertIn("unexpected assets: extra.txt", joined)

    def test_catches_wrong_published_file_integrity(self):
        with tempfile.TemporaryDirectory() as tmp:
            out, view = make_release(Path(tmp))
            windows = out / f"Trinity-v{VERSION}-windows-x64.zip"
            windows.write_bytes(windows.read_bytes() + b"tamper")
            errors = verifier.verify_release(VERSION, TAG, REPO, view, out)
            joined = "\n".join(errors)
            self.assertIn("size is", joined)
            self.assertIn("GitHub sha256 digest does not match", joined)
            self.assertIn("SHA256SUMS checksum", joined)

    def test_archive_validation_rejects_unsafe_and_invalid_members(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            unsafe = root / "unsafe.zip"
            with zipfile.ZipFile(unsafe, "w") as archive:
                archive.writestr("TrinityCore/../evil.txt", "x")
            errors = []
            verifier.verify_windows_archive(unsafe, VERSION, errors.append)
            self.assertTrue(any("unsafe path" in error for error in errors))

            duplicate = root / "duplicate.zip"
            with zipfile.ZipFile(duplicate, "w") as archive:
                archive.writestr("TrinityCore/plugin.json", "{}")
                archive.writestr("TrinityCore/plugin.json", "{}")
            errors = []
            verifier.verify_windows_archive(duplicate, VERSION, errors.append)
            self.assertTrue(any("duplicate path" in error for error in errors))

            linked = root / "linked.zip"
            with zipfile.ZipFile(linked, "w") as archive:
                info = zipfile.ZipInfo("TrinityCore/link")
                info.external_attr = (stat.S_IFLNK | 0o777) << 16
                archive.writestr(info, "plugin.json")
            errors = []
            verifier.verify_windows_archive(linked, VERSION, errors.append)
            self.assertTrue(any("not a regular file" in error for error in errors))

            badbin = root / "badbin.zip"
            with zipfile.ZipFile(badbin, "w") as archive:
                archive.writestr("TrinityCore/exefs/Trinity.dll", b"not a dll")
                archive.writestr("TrinityCore/examples/notice_demo/NxpNoticeDemo.dll", b"also not a dll")
            errors = []
            verifier.verify_windows_archive(badbin, VERSION, errors.append)
            joined = "\n".join(errors)
            self.assertIn("TrinityCore/plugin.json", joined)
            self.assertIn("exefs/Trinity.dll is not a 64-bit x86-64 Windows DLL", joined)
            self.assertIn("does not carry TRINITY_CORE:version=0.4.0;abi=1;", joined)

            linked_tar = root / "linked.tar.gz"
            with tarfile.open(linked_tar, "w:gz") as archive:
                member = tarfile.TarInfo("TrinityCore/link")
                member.type = tarfile.SYMTYPE
                member.linkname = "plugin.json"
                archive.addfile(member)
            errors = []
            verifier.verify_linux_archive(linked_tar, VERSION, errors.append)
            self.assertTrue(any("not a regular file" in error for error in errors))

            compat_tar = root / "compat.tar.gz"
            with tarfile.open(compat_tar, "w:gz") as archive:
                data = elf_binary(False, b"compat")
                member = tarfile.TarInfo("TrinityCore/tools/trinity-compat")
                member.size = len(data)
                member.mode = 0o644
                archive.addfile(member, io.BytesIO(data))
            errors = []
            verifier.verify_linux_archive(compat_tar, VERSION, errors.append)
            self.assertTrue(any("trinity-compat is not executable" in error for error in errors))


if __name__ == "__main__":
    unittest.main()
