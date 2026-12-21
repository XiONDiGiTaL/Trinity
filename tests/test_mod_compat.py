import tempfile
import unittest
from pathlib import Path

from tools import mod_compat as mc


def yes(_):
    return True


def no(_):
    return False


class ClassifyTests(unittest.TestCase):
    def test_romfs_tree_is_a_data_mod(self):
        report = mc.classify(["romfs/msg/usen/chapter.msbt.zst"], no)
        self.assertEqual(report.kind_label(), "RomFS")
        self.assertTrue(report.installable())
        self.assertFalse(report.needs_build())

    def test_dll_with_entry_point_is_a_code_mod(self):
        report = mc.classify(["exefs/trinity.dll"], yes)
        self.assertEqual(report.kind_label(), "Code mod")
        self.assertEqual(report.components[0].detail, "trinity.dll")

    def test_dll_without_entry_point_is_refused(self):
        report = mc.classify(["exefs/random.dll"], no)
        self.assertFalse(report.installable())
        self.assertEqual(report.kind_label(), "Unknown")
        self.assertIn("no mod entry point", report.unsupported[0])

    def test_so_with_entry_point_is_a_code_mod(self):
        report = mc.classify(["exefs/trinity.so"], yes)
        self.assertEqual(report.kind_label(), "Code mod")
        self.assertTrue(report.installable())
        self.assertFalse(report.needs_build())
        self.assertEqual(report.components[0].detail, "trinity.so")

    def test_so_without_entry_point_is_refused(self):
        report = mc.classify(["exefs/random.so"], no)
        self.assertFalse(report.installable())
        self.assertEqual(report.kind_label(), "Unknown")
        self.assertIn("the library exports no mod entry point", report.unsupported[0])

    def test_lib_so_with_entry_point_is_a_code_mod(self):
        report = mc.classify(["lib/libTrinity.so"], yes)
        self.assertEqual(report.kind_label(), "Code mod")
        self.assertTrue(report.installable())
        self.assertFalse(report.needs_build())
        self.assertEqual(report.components[0].detail, "libtrinity.so")

    def test_hook_sites_are_code_that_needs_a_build(self):
        report = mc.classify(["exefs/mpr_testtools.sites"], no)
        self.assertEqual(report.kind_label(), "Code mod")
        self.assertTrue(report.needs_build())

    def test_patch_names_its_build_and_needs_a_build(self):
        build = "DB93B0125F4850601D61C3EDDE012F8EB2ECFE77"
        report = mc.classify([f"exefs/{build}.ips"], no)
        self.assertEqual(report.kind_label(), "Patch")
        self.assertEqual(report.build, build)
        self.assertTrue(report.needs_build())

    def test_combined_package_holds_both_parts(self):
        report = mc.classify(
            ["romfs/msg/usen/a.msbt.zst", "exefs/DB93B0125F4850601D61C3EDDE012F8EB2ECFE77.ips"], no
        )
        self.assertEqual(report.kind_label(), "RomFS + code")
        self.assertTrue(report.has(mc.ROMFS) and report.has(mc.PATCH))

    def test_executable_is_never_a_mod_part(self):
        report = mc.classify(["exefs/setup.exe", "exefs/install.ps1", "exefs/plugin.nro"], yes)
        self.assertFalse(report.installable())
        self.assertEqual(len(report.unsupported), 3)

    def test_settings_beside_a_dll_are_kept(self):
        report = mc.classify(["exefs/trinity.dll", "exefs/config.json"], yes)
        self.assertTrue(report.installable())
        self.assertEqual(report.unsupported, [])
        self.assertEqual(len(report.notes), 1)

    def test_pchtxt_build_is_read_from_its_header(self):
        build = "DB93B0125F4850601D61C3EDDE012F8EB2ECFE77"
        self.assertEqual(mc.build_from_pchtxt(f"@nsobid-{build}\n@flag offset_shift 0x100\n".encode()), build)
        self.assertIsNone(mc.build_from_pchtxt(b"@nsobid-xyz\n"))

    def test_entry_point_is_found_in_bytes(self):
        self.assertTrue(mc.dll_has_entry(b"\x00nxp_get_plugin\x00"))
        self.assertFalse(mc.dll_has_entry(b"some other export"))


class InventoryTests(unittest.TestCase):
    def test_folder_on_disk_is_classified(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "romfs" / "Msg").mkdir(parents=True)
            (root / "romfs" / "Msg" / "a.msbt.zst").write_bytes(b"x")
            (root / "exefs").mkdir()
            (root / "exefs" / "trinity.dll").write_bytes(b"MZ\x00nxp_get_plugin\x00")
            report = mc.inventory(root)
            self.assertEqual(report.kind_label(), "RomFS + code")
            self.assertTrue(report.installable())

    def test_a_mixed_case_dll_is_found_on_a_case_sensitive_file_system(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "exefs").mkdir()
            (root / "exefs" / "Turn_Control.dll").write_bytes(b"MZ\x00nxp_get_plugin\x00")
            report = mc.inventory(root)
            self.assertEqual(report.kind_label(), "Code mod")
            self.assertTrue(report.installable())

    def test_a_linux_lib_so_is_found_on_a_case_sensitive_file_system(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "lib").mkdir()
            (root / "lib" / "LibTrinity.so").write_bytes(b"\x7fELF\x00nxmod_init\x00")
            report = mc.inventory(root)
            self.assertEqual(report.kind_label(), "Code mod")
            self.assertTrue(report.installable())

    def test_a_folder_with_only_notes_is_not_installable(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "docs").mkdir()
            (root / "docs" / "readme.md").write_text("hi", encoding="utf-8")
            self.assertFalse(mc.inventory(root).installable())


if __name__ == "__main__":
    unittest.main()
