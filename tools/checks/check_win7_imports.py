"""只读核对产品的 PE 位数、静态依赖与 TSF 导出。不能代替系统实测。"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess

from product_identity import load_identity
from verify_engine_linkage import imported_libraries


# 仅列已核实的启动障碍。动态获取和延迟加载的接口须另外验证回退行为。
UNAVAILABLE = {
    "userenv.dll": {"DeriveAppContainerSidFromAppContainerName"},
    "user32.dll": {"SetThreadDpiAwarenessContext", "GetDpiForWindow",
                   "GetDpiForSystem", "AdjustWindowRectExForDpi"},
}
INSTALL_HELPERS = ("coral_table_restore.exe", "coral_lexicon_builder.exe",
                   "coral_bundle_decoder.exe")


def parse_dump(text, libraries, arch, is_tsf):
    machine = re.search(r"(?mi)^\s*([0-9a-f]+) machine \(", text)
    version = re.search(r"(?m)^\s*(\d+)\.(\d+) subsystem version", text)
    if not machine or int(machine[1], 16) != {"x64": 0x8664, "x86": 0x14c}[arch]:
        raise ValueError(f"无法确认目标架构 {arch}")
    if not version:
        raise ValueError("未找到子系统版本")
    subsystem = [int(part) for part in version.groups()]
    exports = {}
    if is_tsf:
        exports = dict(re.findall(r"(?m)^[ \t]+(\d+)\s+[0-9A-F]+\s+[0-9A-F]+\s+(\S+)", text))
        if not {"DllGetClassObject", "DllRegisterServer", "DllUnregisterServer",
                "DllCanUnloadNow"}.issubset(exports.values()):
            raise ValueError("TSF 导出信息缺失")

    _, marker, body = text.partition("Section contains the following imports:")
    if not marker:
        raise ValueError("无法解析普通导入表，请检查 dumpbin 输出语言和格式")
    imports = {}
    dll = None
    for line in body.splitlines():
        row = line.strip()
        if row.startswith(("Section contains", "SECTION HEADER #")) or row == "Summary":
            break
        if re.fullmatch(r"[\w.-]+\.dll", row, re.I):
            dll = row.lower()
            imports.setdefault(dll, set())
        elif dll:
            name = re.fullmatch(r"[0-9A-F]+\s+(\S+)", row)
            ordinal = re.fullmatch(r"Ordinal\s+(\d+)", row)
            if name:
                imports[dll].add(name[1])
            elif ordinal:
                imports[dll].add("#" + ordinal[1])
            elif row and not re.fullmatch(
                    r"[0-9A-F]+\s+(?:Import (?:Address|Name) Table|time date stamp|"
                    r"Index of first forwarder reference)", row):
                raise ValueError(f"无法识别导入行 {row}")
    if not imports or sorted(imports) != sorted(libraries) or not all(imports.values()):
        raise ValueError("与 PE 普通导入目录不一致或缺少导入符号")
    issues = [f"{dll}!{symbol}" for dll in sorted(imports)
              for symbol in sorted(imports[dll] & UNAVAILABLE.get(dll, set()))]
    if subsystem > [6, 1]:
        issues.append("子系统版本高于 6.1")
    return {"arch": arch, "subsystem": subsystem, "exports": exports,
            "imports": {dll: sorted(symbols) for dll, symbols in sorted(imports.items())},
            "known_blockers": issues}


def inspect_file(path, arch, dumpbin):
    libraries = imported_libraries(path)
    output = subprocess.run(
        [str(dumpbin), "/nologo", "/headers", "/imports", "/exports", str(path.resolve())],
        capture_output=True, env=dict(os.environ, VSLANG="1033"), check=True, timeout=30)
    info = parse_dump(output.stdout.decode("ascii", errors="replace"), libraries, arch,
                      path.suffix.lower() == ".dll")
    info["sha256"] = hashlib.sha256(path.read_bytes()).hexdigest()
    return info


def compare_interfaces(before, after):
    # 编译时间、调试路径会影响散列，另行记录，不据此判定行为变化。
    changes = []
    for name in sorted(set(before) | set(after)):
        if name not in before or name not in after:
            changes.append(f"{name} 文件清单变化")
            continue
        for field in ("arch", "subsystem", "exports", "imports"):
            if before[name][field] != after[name][field]:
                changes.append(f"{name} {field} 变化")
    return changes


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--x64-dir", type=Path, required=True, help="64 位程序和 TSF 所在目录")
    parser.add_argument("--x86-tsf", type=Path, required=True)
    parser.add_argument("--dumpbin", type=Path, required=True, help="Visual Studio dumpbin.exe 完整路径")
    parser.add_argument("--include-helpers", action="store_true", help="同时核对三种词库安装辅助程序")
    parser.add_argument("--report", type=Path, help="新建 JSON 报告，拒绝覆盖已有文件")
    parser.add_argument("--baseline", type=Path, help="检查已有版本的导入、导出、位数和子系统版本是否保持一致")
    parser.add_argument("--require-win7", action="store_true", help="存在已知 Win7 启动障碍时返回 1")
    args = parser.parse_args()
    if not args.dumpbin.is_absolute() or not args.dumpbin.is_file():
        parser.error("请指定 dumpbin.exe 的完整路径")
    try:
        identity = load_identity()
        files = {}
        for key, name in identity.items():
            if key.endswith(("_exe", "_dll")):
                if key == "tsf_x86_dll":
                    files[name] = (args.x86_tsf, "x86")
                else:
                    files[name] = (args.x64_dir / name, "x64")
        if args.include_helpers:
            files.update({name: (args.x64_dir / name, "x64") for name in INSTALL_HELPERS})
        results = {}
        for name, (path, arch) in files.items():
            try:
                results[name] = inspect_file(path, arch, args.dumpbin)
            except ValueError as exc:
                raise ValueError(f"{path}: {exc}") from exc
        changes = []
        if args.baseline:
            previous = json.loads(args.baseline.read_text(encoding="utf-8"))
            if previous["version"] != 1:
                raise ValueError("不支持的基线版本")
            changes = compare_interfaces(previous["files"], results)
        if args.report:
            with args.report.open("x", encoding="utf-8") as stream:
                json.dump({"version": 1, "files": results}, stream, ensure_ascii=False, indent=2)
                stream.write("\n")
    except (OSError, ValueError, TypeError, KeyError, subprocess.SubprocessError) as exc:
        parser.error(str(exc))
    for name, info in results.items():
        print(name, info["arch"], ", ".join(info["known_blockers"]) or "未命中已知阻断项")
    count = sum(bool(info["known_blockers"]) for info in results.values())
    print(f"检查 {len(results)} 个文件，{count} 个存在已知 Win7 阻断项。")
    if args.baseline:
        print("\n".join(changes) or "与基线的静态接口一致。")
    return int(bool(changes) or (args.require_win7 and count > 0))


if __name__ == "__main__":
    raise SystemExit(main())
