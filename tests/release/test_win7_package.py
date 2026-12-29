"""Win7 专包的负向检查与离线解包验证。测试不会运行安装程序或注册 TSF。"""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT / "tools/release"))
import package_win7 as win7


class PackageTest(unittest.TestCase):
    def test_build_isolation(self):
        settings = {"CORAL_WIN7_COMPAT": "ON", "CORAL_ENABLE_UPDATES": "OFF",
                    "CMAKE_GENERATOR_PLATFORM": "Win32", "CORAL_APP_VERSION": "1.2.3.4",
                    "CMAKE_GENERATOR": "Visual Studio 16 2019"}
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for key in [None, *settings]:
                changed = dict(settings)
                if key:
                    changed[key] = "OFF" if key == "CORAL_WIN7_COMPAT" else "ON"
                (root / "CMakeCache.txt").write_text(
                    "".join(f"{k}:STRING={v}\n" for k, v in changed.items()), encoding="utf-8")
                if key:
                    with self.assertRaisesRegex(ValueError, key):
                        win7.check_build(root, "Win32", "1.2.3.4")
                else:
                    win7.check_build(root, "Win32", "1.2.3.4")

    def test_wrong_runtime_rejected(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for arch in win7.REDIST:
                (root / f"vc_redist.{arch}.exe").write_bytes(b"wrong")
            with self.assertRaises(ValueError):
                win7.check_redist(root)

    def test_cleanup_is_limited_to_payload(self):
        for invalid in ["", "a/../b", "C:/Windows", "/a", "a/**", "a\\b", "a?$0", 'b"\nQuit', "a//b"]:
            with self.assertRaises(ValueError, msg=invalid):
                win7.cleanup_script([invalid])
        paths = ["a/b/c.txt", "a/f.txt", "中文.txt"]
        script = win7.cleanup_script(paths)
        self.assertEqual(script.count("Delete /REBOOTOK"), len(paths))
        self.assertNotIn("RMDir /r ", script)
        self.assertTrue(script.endswith('RMDir /REBOOTOK "$INSTDIR\\a\\b"\nRMDir /REBOOTOK "$INSTDIR\\a"\n'))

    def test_win7_registration_skips_async_log_startup(self):
        # 注册和回滚都由短生命周期进程承载。两个入口均须在卸载前避免启动日志线程。
        source = (ROOT / "src/platform/windows/coraltsf/register.cpp").read_text(encoding="utf-8")
        for name in ("DllRegisterServer", "DllUnregisterServer"):
            with self.subTest(entry=name):
                body = source.split(f"STDAPI {name}(void)", 1)[1].split("\n}", 1)[0]
                ordinary = re.findall(r"#ifndef CORAL_WIN7_COMPAT\n(.*?)#endif", body, re.S)
                self.assertEqual(len(ordinary), 1)
                self.assertIn("hlp::initCoralPinyinLog(hlp::LogPathType::AppType);", ordinary[0])
                self.assertNotRegex(body.replace(ordinary[0], ""), r"\b(?:initCoralPinyinLog|logInit)\s*\(")

    def test_tsf_and_service_contract(self):
        source = (ROOT / "packaging/windows/coralpinyin_win7.nsi").read_text(encoding="utf-8")
        helper = (ROOT / "tools/native/win7_setup/main.cpp").read_text(encoding="utf-8")
        register = (ROOT / "src/platform/windows/coraltsf/register.cpp").read_text(encoding="utf-8")
        cls, profile = re.search(r"0804:(\{[-0-9A-F]+\})(\{[-0-9A-F]+\})", register).groups()
        self.assertIn(cls, source)
        self.assertIn(cls, helper)
        self.assertIn(profile, helper)
        self.assertIn("IsEnabledLanguageProfile", helper)
        self.assertIn("QueryServiceObjectSecurity", helper)
        self.assertIn("SERVICE_QUERY_CONFIG | SERVICE_QUERY_STATUS | SERVICE_START", helper)
        self.assertIn("wait_state(service.get(), SERVICE_RUNNING)", helper)
        self.assertIn("wait_state(service.get(), SERVICE_STOPPED)", helper)
        self.assertEqual(source.count("!insertmacro Guard"), 2)
        self.assertNotRegex(source.lower(), r"powershell|icacls|rmdir /r |;;;ac\)|s-1-15-2-1")
        for bits, folder in [(32, "SysWOW64"), (64, "Sysnative")]:
            self.assertIn(f'!define R{bits} "$WINDIR\\{folder}\\regsvr32.exe"', source)
            regsvr = '"${R%d}"' % bits
            dll = '"${DLL%d}"' % bits
            self.assertIn(f"{regsvr} /s {dll}", source)
            self.assertEqual(source.count(f"{regsvr} /s /u {dll}"), 2)

    @unittest.skipUnless(os.environ.get("CORAL_WIN7_PACKAGE_DIR"), "未指定待验证的安装包目录")
    def test_extracted_package(self):
        root = Path(os.environ["CORAL_WIN7_PACKAGE_DIR"]).resolve()
        record = json.loads((root / "win7-manifest.json").read_text(encoding="utf-8"))
        installer, = list(root.glob("coralpinyin-win7-*.exe"))
        self.assertEqual(win7.digest(installer), record["installer_sha256"])
        self.assertFalse(record["updates"])
        self.assertEqual((root / "remove_files.nsh").read_text(encoding="utf-8-sig"),
                         win7.cleanup_script(record["files"]))
        with tempfile.TemporaryDirectory(dir=root) as tmp:
            dest = Path(tmp)
            subprocess.run([os.environ.get("CORAL_7ZIP", "7z.exe"), "x", installer, "-o" + tmp, "-y"],
                           stdout=subprocess.DEVNULL, check=True)
            files = win7.inventory(dest)
            self.assertEqual(set(files) - set(record["files"]), {
                "uninstall.exe", "$PLUGINSDIR/System.dll", "$PLUGINSDIR/platform.exe",
                "$PLUGINSDIR/vc_redist.x86.exe", "$PLUGINSDIR/vc_redist.x64.exe"})
            for path, wanted in record["files"].items():
                self.assertEqual(files[path], wanted, path)
            win7.check_redist(dest / "$PLUGINSDIR")
            self.assertEqual(files["$PLUGINSDIR/platform.exe"], files["coral_win7_setup.exe"])
            for path, check in record["static_checks"].items():
                self.assertEqual(files[path]["sha256"], check["sha256"])
                self.assertFalse(check["known_blockers"], path)
            for name in ("mainlexicon.coral", "languagemodel.coral", "startup.idx"):
                self.assertGreater(files["data/generallexicon/" + name]["size"], 0)


if __name__ == "__main__":
    unittest.main()
