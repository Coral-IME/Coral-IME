"""用人工构造的 dumpbin 输出检查静态依赖审计的边界。"""

from copy import deepcopy
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools/checks"))
from check_win7_imports import compare_interfaces, parse_dump


DUMP = """
            8664 machine (x64)
            6.01 subsystem version
  Section contains the following imports:
    USER32.dll
             140001000 Import Address Table
                     0 time date stamp
                     0 Index of first forwarder reference
                   100 GetDC
                   154 GetDpiForWindow
    USERENV.dll
                     8 DeriveAppContainerSidFromAppContainerName
    WS2_32.dll
                       Ordinal    46
  Section contains the following delay load imports:
    USER32.dll
                   153 GetDpiForSystem
"""
LIBS = ["userenv.dll", "user32.dll", "ws2_32.dll"]


class Win7ImportsTest(unittest.TestCase):
    def test_static_only_and_ordinals(self):
        info = parse_dump(DUMP, LIBS, "x64", False)
        self.assertEqual(info["known_blockers"], [
            "user32.dll!GetDpiForWindow",
            "userenv.dll!DeriveAppContainerSidFromAppContainerName"])
        self.assertEqual(info["imports"]["ws2_32.dll"], ["#46"])

    def test_os_version_and_library_identity(self):
        text = DUMP.replace("GetDpiForWindow", "GetWindowRect").replace(
            "USERENV.dll", "custom.dll")
        libs = ["user32.dll", "custom.dll", "ws2_32.dll"]
        self.assertFalse(parse_dump(text, libs, "x64", False)["known_blockers"])
        newer = parse_dump(text.replace("6.01", "6.02"), libs, "x64", False)
        self.assertEqual(len(newer["known_blockers"]), 1)

    def test_invalid_inputs_fail_closed(self):
        for text, libs, arch, tsf in [
                (DUMP, LIBS, "x86", False), (DUMP, LIBS, "x64", True),
                (DUMP, LIBS[:-1], "x64", False), ("", LIBS, "x64", False),
                (DUMP.replace("154 GetDpiForWindow", "invalid"), LIBS, "x64", False),
                (DUMP.replace("Ordinal    46", ""), LIBS, "x64", False)]:
            with self.subTest(text=text, arch=arch, tsf=tsf, libs=libs):
                with self.assertRaises(ValueError):
                    parse_dump(text, libs, arch, tsf)

    def test_interface_comparison(self):
        before = {"a.exe": parse_dump(DUMP, LIBS, "x64", False)}
        after = deepcopy(before)
        after["a.exe"]["sha256"] = "different"
        self.assertFalse(compare_interfaces(before, after))
        after["a.exe"]["imports"]["user32.dll"].remove("GetDC")
        after["a.exe"]["exports"]["1"] = "Changed"
        self.assertEqual(len(compare_interfaces(before, after)), 2)
        self.assertTrue(compare_interfaces(before, {}))
        self.assertTrue(compare_interfaces({}, after))


if __name__ == "__main__":
    unittest.main()
