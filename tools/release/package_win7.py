"""在独立目录生成仅供 Windows 7 SP1 x64 使用的离线安装包。"""
import argparse
import json
from pathlib import Path, PurePosixPath, PureWindowsPath
import re
import shutil
import subprocess
import sys

sys.dont_write_bytecode = True
from package_windows import CODE_ROOT, IDENTITY, GENERATORS, OWNED, digest, inventory, output_path
from check_win7_imports import inspect_file

# VS 2019 v142 随附的微软签名离线安装程序 14.29.30157.0。禁止混入新版在线引导程序。
REDIST = {
    "x86": "38c9437e6e9ef1db2671b3f0c879febec08521bd2c23231199f626b69ae1c65e",
    "x64": "6afae68a783f11292149175844aed0e2ce3f247bc0250f6cb18c931295b3f399",
}


def check_build(tree, arch, version):
    cache = (tree / "CMakeCache.txt").read_text(encoding="utf-8")
    for key, value in {"CORAL_WIN7_COMPAT": "ON", "CORAL_ENABLE_UPDATES": "OFF",
                       "CMAKE_GENERATOR_PLATFORM": arch, "CORAL_APP_VERSION": version}.items():
        if not re.search(rf"^{key}:\w+={re.escape(value)}$", cache, re.M):
            raise ValueError(f"{tree} 需要 {key}={value}")
    generator = re.search(r"^CMAKE_GENERATOR:\w+=(.*)$", cache, re.M)
    toolset = re.search(r"^CMAKE_GENERATOR_TOOLSET:\w+=(.*)$", cache, re.M)
    generator = generator[1] if generator else ""
    toolset = toolset[1] if toolset else ""
    if (generator == "Visual Studio 16 2019" and not toolset
            or generator in ("Visual Studio 16 2019", "Visual Studio 17 2022")
            and toolset in ("v142", "v142,version=14.29")):
        return generator, toolset
    raise ValueError(f"{tree} 的 CMAKE_GENERATOR 和工具集须提供 Visual Studio v142")


def check_redist(directory):
    for arch, sha in REDIST.items():
        exe = directory / f"vc_redist.{arch}.exe"
        if digest(exe) != sha:
            raise ValueError(f"运行库版本或摘要不匹配: {exe}")


def cleanup_script(paths):
    # 只删除确切的安装文件，未知文件、用户词库与系统共享运行库全部保留。
    lines, dirs = [], set()
    for name in sorted(paths):
        path = PurePosixPath(name)
        if (not path.parts or path.is_absolute() or ".." in path.parts or
                any(c in name for c in '\\:$"*?\r\n') or path.as_posix() != name):
            raise ValueError("不安全的安装文件名: " + name)
        dirs.update(p for p in path.parents if p.parts)
        lines.append(f'Delete /REBOOTOK "$INSTDIR\\{PureWindowsPath(path)}"')
    for path in sorted(dirs, key=lambda p: (-len(p.parts), p)):
        lines.append(f'RMDir /REBOOTOK "$INSTDIR\\{PureWindowsPath(path)}"')
    return "\n".join(lines) + "\n"


def package(args):
    if not re.fullmatch(r"[0-9]+(?:\.[0-9]+){3}", args.version):
        raise ValueError("需要四段数字版本号")
    generator, toolset = check_build(args.x64, "x64", args.version)
    if check_build(args.x86, "Win32", args.version) != (generator, toolset):
        raise ValueError("Win7 的两个位数须使用同一套编译工具")
    check_redist(args.redist)
    trees = [args.x64, args.x86, args.runtime, args.redist, args.makensis, args.dumpbin]
    if args.tables:
        trees.append(args.tables)
    root = output_path(args.output, trees, directory=True)
    stage, payload = root / "stage", root / "payload"
    tsf = IDENTITY["tsf_x86_dll"]
    # 复用已有收集程序的资源清单、编译器配对、模型绑定、许可和版本核验，不调用普通安装器。
    command = [sys.executable, CODE_ROOT / "tools/release/package_windows.py",
               "--build-dir", args.x64, "--x86-tsf", args.x86 / "coralpinyin/Release" / tsf,
               "--runtime-dir", args.runtime, "--output-dir", stage, "--version", args.version]
    if args.tables:
        command += ["--precompiled-tables-dir", args.tables, "--precompiled-tables-storage", "direct"]
    if args.demo:
        command += ["--demo"]
    subprocess.run(command, check=True)
    record = json.loads((stage / "package-manifest.json").read_text(encoding="utf-8"))
    source = stage / "package/x64"
    general = Path("data/generallexicon")
    omit = {(general / name).as_posix() for name in (*GENERATORS, "dictionary_bundle.dictpack.lzma2")}
    for name, info in record["files"].items():
        if name in omit:
            continue
        dst = payload / name
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source / name, dst)
        if digest(dst) != info["sha256"]:
            raise ValueError("收集后的文件发生变化: " + name)
    if not args.tables:
        # 生成运行包时已逐字节验证安装重建结果。直接携带两张表，无需在旧系统再运行生成器。
        manifest = json.loads((args.runtime / "runtime-manifest.json").read_text(encoding="utf-8"))
        for name in ("mainlexicon.coral", "languagemodel.coral"):
            path = general / name
            shutil.copyfile(args.runtime / path, payload / path)
            if digest(payload / path) != manifest["files"][path.as_posix()]["sha256"]:
                raise ValueError("词库表与清单不符: " + name)
    build = root / "setup"
    configure = ["cmake", "-S", CODE_ROOT / "tools/native/win7_setup", "-B", build,
                 "-G", generator, "-A", "x64"]
    if toolset:
        configure += ["-T", toolset]
    subprocess.run(configure, check=True)
    subprocess.run(["cmake", "--build", build, "--config", "Release", "--", "/nr:false"], check=True)
    helper = "coral_win7_setup.exe"
    shutil.copyfile(build / "Release" / helper, payload / helper)
    checks = {}
    for name in (*OWNED, tsf, helper):
        info = inspect_file(payload / name, "x86" if name == tsf else "x64", args.dumpbin.resolve())
        if info["known_blockers"]:
            raise ValueError(f"{name}: {info['known_blockers']}")
        if name == helper and any(k.startswith(("vcruntime", "msvcp", "api-ms-win-crt"))
                                  for k in info["imports"]):
            raise ValueError("安装辅助程序不能依赖尚未安装的运行库")
        checks[name] = info
    subprocess.run([payload / helper, "--check-acl"], check=True)
    # 此命令只读取程序旁边的两张词库表，不启动用户会话。
    subprocess.run([payload / IDENTITY["session_host_exe"], "--build-startup-index"], check=True)
    if not (payload / general / "startup.idx").is_file():
        raise ValueError("缺少启动索引")
    files = inventory(payload)
    cleanup = root / "remove_files.nsh"
    cleanup.write_text(cleanup_script(files), encoding="utf-8-sig")
    edition = "demo" if args.demo else "test"
    installer = root / f"coralpinyin-win7-sp1-x64-{edition}-{args.version}.exe"
    compiler = [args.makensis.resolve(), "/NOCD", "/INPUTCHARSET", "UTF8",
                "-DPRODUCT_VERSION=" + args.version, "-DEDITION=" + edition,
                "-DPAYLOAD=" + str(payload), "-DREDIST=" + str(args.redist.resolve()),
                "-DCLEANUP=" + str(cleanup), "-DOUTPUT_FILE=" + str(installer),
                CODE_ROOT / "packaging/windows/coralpinyin_win7.nsi"]
    with (root / "nsis.log").open("wb") as log:
        subprocess.run(compiler, cwd=root, stdout=log, stderr=subprocess.STDOUT, check=True)
    check_redist(args.redist)
    if inventory(payload) != files:
        raise ValueError("编译安装器时输入文件发生变化")
    result = {"version": args.version, "edition": edition, "updates": False, "files": files,
              "redist_sha256": REDIST, "static_checks": checks, "installer_sha256": digest(installer),
              "runtime_manifest_sha256": record["runtime_manifest_sha256"]}
    (root / "win7-manifest.json").write_text(json.dumps(result, ensure_ascii=False, indent=2) + "\n",
                                             encoding="utf-8")
    print(installer)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ("x64", "x86", "runtime", "redist", "dumpbin", "makensis", "output"):
        parser.add_argument("--" + option, type=Path, required=True)
    parser.add_argument("--version", required=True)
    parser.add_argument("--tables", type=Path, help="可选的预编译词库和模型目录")
    parser.add_argument("--demo", action="store_true", help="标记为演示词库")
    try:
        package(parser.parse_args())
    except (ValueError, OSError, subprocess.SubprocessError) as exc:
        parser.exit(1, f"{exc}\n")
