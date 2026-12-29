"""校验测试发行版本，并记录可下载安装包的源码、构建来源与摘要。"""

import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil


def app_version(value):
    if not re.fullmatch(r'(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)', value):
        raise argparse.ArgumentTypeError('Version must contain four canonical numeric components')
    if any(int(part) > 65535 for part in value.split('.')):
        raise argparse.ArgumentTypeError('Version components must be <= 65535')
    return value


def digest(path):
    checksum = hashlib.sha256()
    with path.open('rb') as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b''):
            checksum.update(chunk)
    return checksum.hexdigest()


def verify_win7_package(directory, modern, runtime_dir):
    win7 = json.loads((directory / 'win7-manifest.json').read_text(encoding='utf-8'))
    staged = json.loads((directory / 'stage/package-manifest.json').read_text(encoding='utf-8'))
    version = modern['version']
    edition = 'demo' if modern['edition'] == 'demo' else 'test'
    if (win7.get('version') != version or win7.get('edition') != edition
            or win7.get('updates') is not False or staged.get('edition') != modern['edition']
            or staged.get('version') != version or staged.get('complete') is not True):
        raise ValueError('Win7 安装包的版本、发行类型或更新设置不匹配')
    runtime_manifest = runtime_dir / 'runtime-manifest.json'
    if (digest(runtime_manifest) != modern['runtime_manifest_sha256']
            or not win7.get('runtime_manifest_sha256')
            or staged['runtime_manifest_sha256'] != win7['runtime_manifest_sha256']):
        raise ValueError('运行资源与安装包清单不匹配')
    for key in ('runtime', 'character_model', 'sentence_model', 'short_sentence_model', 'candidate_ranker',
                'ranking_profile', 'pair_bonus_source'):
        if modern.get(key) != staged.get(key):
            raise ValueError(f'两套安装内容的 {key} 不一致')

    data_root = 'data/generallexicon/'
    tables = (modern.get('precompiled_tables') or {}).get('files')
    runtime_files = json.loads(runtime_manifest.read_text(encoding='utf-8'))['files']
    for name in ('mainlexicon.coral', 'languagemodel.coral'):
        path = data_root + name
        if win7['files'].get(path) != (tables[name] if tables else runtime_files[path]):
            raise ValueError(f'两套安装内容的词库表不一致 {path}')
    layout_specific = {data_root + name for name in (
        'mainlexicon.coral', 'languagemodel.coral', 'surface_tables.cstpack.xz', 'startup.idx',
        'dictionary_bundle.dictpack.lzma2', 'coral_lexicon_builder.exe', 'coral_bundle_decoder.exe',
        'coral_table_restore.exe')}
    for record, other in ((modern, win7), (win7, modern)):
        for path, info in record['files'].items():
            if path.startswith(('data/', 'config/')) and path not in layout_specific:
                if info != other['files'].get(path):
                    raise ValueError(f'两套安装内容的资源不一致 {path}')

    installer = directory / f'coralpinyin-win7-sp1-x64-{edition}-{version}.exe'
    if digest(installer) != win7['installer_sha256']:
        raise ValueError('Win7 安装包的 SHA-256 与清单不一致')
    return installer, win7['installer_sha256']


def bundle(package_dir, output_dir, version, source_sha, repository, run_url,
           edition='demo', data_lock=None, test_summary=None, automatic_updates=False,
           description='', win7_package_dir=None, runtime_dir=None):
    app_version(version)
    if not re.fullmatch(r'[0-9a-f]{40}', source_sha):
        raise ValueError('A full source commit SHA is required')
    if not re.fullmatch(r'[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+', repository):
        raise ValueError('Invalid GitHub repository')
    if not re.fullmatch(r'https://github\.com/' + re.escape(repository) + r'/actions/runs/[0-9]+', run_url):
        raise ValueError('The build URL must belong to this GitHub repository')
    manifest_path = package_dir / 'package-manifest.json'
    manifest = json.loads(manifest_path.read_text(encoding='utf-8'))
    if edition not in ('demo', 'official'):
        raise ValueError('Unknown release edition')
    if automatic_updates and edition != 'official':
        raise ValueError('Demo releases cannot enable automatic updates')
    expected_edition = 'demo' if edition == 'demo' else 'standard'
    if (manifest.get('complete') is not True or manifest.get('installer_compiled') is not True
            or manifest.get('version') != version or manifest.get('sign_mode') != 'None'
            or manifest.get('edition') != expected_edition or 'windows_targets' in manifest):
        raise ValueError('Expected a complete, unsigned package with the requested version')
    lock = None
    summary = None
    if edition == 'official':
        if data_lock is None or test_summary is None:
            raise ValueError('Official release requires locked data and formal-data test results')
        from official_data import load_lock
        lock = load_lock(data_lock)
        if lock['model_mode'] == 'independent-word-pair-bonus':
            tables = manifest.get('precompiled_tables') or {}
            if (tables.get('files') != lock['precompiled_tables']['files']
                    or tables.get('format') != lock['precompiled_tables']['format']
                    or tables.get('storage') != 'compact'
                    or tables.get('installer_restoration_verified') is not True
                    or tables.get('native_load_verified') is not True):
                raise ValueError('Optimized package must preserve the locked tables and verify native restoration')
        if lock.get('character_model'):
            expected = {key: lock['character_model'][key] for key in ('size', 'sha256')}
            if manifest.get('character_model') != expected:
                raise ValueError('Package character model differs from the locked release model')
        if lock.get('candidate_ranker'):
            expected = {k: v for k, v in lock['candidate_ranker'].items() if k != 'path'}
            if manifest.get('candidate_ranker') != expected or manifest.get('ranking_profile') != lock['ranking_profile']:
                raise ValueError('Package ranking models differ from the locked release models')
        if lock.get('short_sentence_model') != manifest.get('short_sentence_model'):
            raise ValueError('Installer short sentence statistics differ from official data lock')
        if lock.get('sentence_model') and manifest.get('sentence_model') != lock['sentence_model']:
            raise ValueError('Package sentence model differs from the locked release model')
        runtime = manifest.get('runtime', {})
        if (runtime.get('engine_version') != source_sha
                or runtime.get('data_version') != lock['data_version']
                or runtime.get('model_mode') != lock['model_mode']
                or runtime.get('installer_bins_match') is not True
                or not ((manifest.get('manual_launch') is True and manifest.get('service_launch', False) is False)
                        or (manifest.get('manual_launch') is False and manifest.get('service_launch') is True))):
            raise ValueError('Package runtime differs from the requested official data and source')
        summary = json.loads(Path(test_summary).read_text(encoding='utf-8'))
        expected_tests = {'sequence_test', 'lexicon_import_engine_test', 'uvmode_engine_test', 'config_gate_test'}
        if lock.get('character_model'):
            expected_tests.add('character_model_test')
            if summary.get('character_model') != lock['character_model']:
                raise ValueError('Formal-data character model differs from its lock')
        if lock.get('short_sentence_model'):
            expected_tests.update(('short_sentence_default_test', 'short_sentence_statistical_test'))
        tests = summary.get('tests', [])
        if lock.get('candidate_ranker'):
            expected_tests.add('candidate_ranker_test')
            if summary.get('candidate_ranker') != lock['candidate_ranker']:
                raise ValueError('Formal-data candidate ranker differs from its lock')
        if (summary.get('format_version') != 1 or summary.get('passed') is not True
                or not re.fullmatch(r'[0-9a-f]{64}', summary.get('runtime_manifest_sha256', ''))
                or summary['runtime_manifest_sha256'] != manifest.get('runtime_manifest_sha256')
                or len(tests) != len(expected_tests) or {item.get('name') for item in tests} != expected_tests
                or any(item.get('passed') is not True or item.get('exit_code') != 0 for item in tests)):
            raise ValueError('Formal-data checks must all pass before release')
    installer = package_dir / ('coralpinyin-window-x64-' + version + '.exe')
    installer_hash = digest(installer)
    if manifest.get('installer_sha256') != installer_hash:
        raise ValueError('Installer SHA-256 differs from the package manifest')
    if (win7_package_dir is None) != (runtime_dir is None):
        raise ValueError('发布 Win7 安装包时需要同时指定普通包的运行资源目录')
    if win7_package_dir is not None:
        win7_installer, win7_hash = verify_win7_package(win7_package_dir, manifest, runtime_dir)

    # 新建输出目录，防止重跑时把旧安装包或无关文件混入下载产物。
    output_dir.mkdir(parents=True, exist_ok=False)
    prefix = 'coralpinyin-demo' if edition == 'demo' else 'coralpinyin-official-test'
    installer_name = prefix + '-windows-x64-' + version + '.exe'
    shutil.copyfile(installer, output_dir / installer_name)
    shutil.copyfile(manifest_path, output_dir / 'package-manifest.json')
    record = {
        'format_version': 1,
        'edition': 'demo' if edition == 'demo' else 'official-data-test',
        'version': version,
        'repository': repository,
        'source_sha': source_sha,
        'build_url': run_url,
        'data': ('self-authored public demo fixtures; not the official dictionary or model'
                 if edition == 'demo' else lock),
        'signed': False,
        'automatic_updates': automatic_updates,
        'installation_verified': False,
        'release_description': description.strip(),
        'installer': {'name': installer_name, 'sha256': installer_hash},
    }
    if win7_package_dir is not None:
        shutil.copyfile(win7_installer, output_dir / win7_installer.name)
        shutil.copyfile(win7_package_dir / 'win7-manifest.json', output_dir / 'win7-manifest.json')
        record['win7_installer'] = {'name': win7_installer.name, 'sha256': win7_hash,
                                   'size': win7_installer.stat().st_size, 'automatic_updates': False}
    if summary is not None:
        record['formal_data_tests'] = summary
        if lock.get('character_model'):
            record['character_model'] = lock['character_model']
        if lock.get('candidate_ranker'):
            record['candidate_ranker'] = lock['candidate_ranker']
            record['ranking_profile'] = lock['ranking_profile']
    (output_dir / 'BUILD_INFO.json').write_text(
        json.dumps(record, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    if edition == 'demo':
        notes = '''本版本仅用于验证自动构建和安装包分发，不代表正式输入质量。

- 使用仓库自制的小型演示词库及模型，未包含正式数据。
- 包内包含 x64 程序及 x86 文本服务组件，自动更新在编译时关闭。
- 安装完成后，请从开始菜单打开输入法；安装器明确标为演示版。
- 安装包未签名；Windows 可能显示未知发布者提示。
- 自动编译与测试通过不代表已完成实际安装、升级、卸载或真实应用输入验收。
- 演示包沿用产品安装位置和标识，请在独立虚拟机验收，避免覆盖日常使用版本。

'''
    else:
        notes = f'''本版本接入正式词库，供虚拟机安装和输入验收，仍是测试发行。

- 使用固定数据版本 `{lock['data_version']}`；词库、英文、U 模式和转换资源来自独立私有数据仓库。
- 两个既有正式模型明确复用，未重新训练；数据继续按各自原有许可管理。
- 使用本次源码生成资源，已核对安装时还原的词库和语言模型与构建结果一致。
- 正式数据的按键序列、词库导入、U/V 模式和配置同步四项自动检查均已通过。
- 包内包含 x64 程序及 x86 文本服务组件，自动更新在编译时关闭。
- 安装完成后，请从开始菜单打开珊瑚输入法。
- 安装包未签名；实际安装、升级、卸载及真实应用输入仍需验收。
- 沿用产品安装位置和标识，请在独立虚拟机验收。

'''
        if automatic_updates:
            notes = notes.replace('自动更新在编译时关闭', '官网 HTTPS 更新检查已启用，可在关于页关闭')
        if lock['model_mode'] == 'independent-word-pair-bonus':
            notes = notes.replace('两个既有正式模型明确复用，未重新训练；数据继续按各自原有许可管理。',
                                  '使用锁定的主词库和独立词对增益模型，保留拼音纠错资源；数据继续按各自原有许可管理。')
            notes = notes.replace('使用本次源码生成资源，已核对安装时还原的词库和语言模型与构建结果一致。',
                                  '原样收集锁定的预编译词库与 CBGN0001 词对模型，安装端无损还原并逐文件核对摘要。')
        if lock.get('character_model'):
            model = lock['character_model']
            notes += f"本包随附本地 GPT-2 字符模型：{model['precision']}，{model['size']:,} 字节，SHA-256 `{model['sha256']}`。长候选在输入停顿后参与重排，模型推理在本机完成。\n\n"
        if lock.get('candidate_ranker'):
            notes += '包含本地 LambdaRank 候选排序模型，结合词库、词对及字符模型评分优化整句排序，并允许展示多个组句候选。默认三字起，在前 8 条路径上重排；全部推理在本机完成。\n\n'
            notes += '字符模型、候选排序模型及正式资源的六项自动检查均已通过。\n\n'
        if lock.get('sentence_model'):
            model = lock['sentence_model']
            notes += f"包含本地中句统计模型，{model['size']:,} 字节，SHA-256 `{model['sha256']}`。符合条件的无前文长句在异步阶段补搜，最多四条候选使用字符模型重排；统计资源缺失或校验失败时沿用原有流程。模型在阶段化和打包时核对与词库、词对、字符模型及候选排序模型的绑定。\n\n"
    if description.strip():
        notes = '本次更新：' + description.strip() + '\n\n' + notes
    notes += f'''程序版本：{version}
对应源码：https://github.com/{repository}/commit/{source_sha}
构建与测试记录：{run_url}
Code signing policy：https://github.com/{repository}/blob/{source_sha}/docs/code-signing-policy.md

下载 `{installer_name}`；GitHub 自动附带的 Source code 文件是源码，不是安装包。
校验值见 SHA256SUMS.txt，构建来源见 BUILD_INFO.json。
'''
    if win7_package_dir is not None:
        notes += (f'\n64 位 Windows 10 及以上使用上面的普通安装包。\n'
                  f'Windows 7 SP1 x64 请下载 `{win7_installer.name}`，仅支持全新安装，后续版本需手动下载。\n')
    (output_dir / 'RELEASE_NOTES.md').write_text(notes, encoding='utf-8')
    sums = ''.join(digest(path) + '  ' + path.name + '\n'
                   for path in sorted(output_dir.iterdir()))
    (output_dir / 'SHA256SUMS.txt').write_text(sums, encoding='utf-8')
    print('Release files: ' + str(output_dir))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command', required=True)
    validate = commands.add_parser('validate-version')
    validate.add_argument('version', type=app_version)
    prepare = commands.add_parser('bundle')
    prepare.add_argument('--package-dir', type=Path, required=True)
    prepare.add_argument('--output-dir', type=Path, required=True)
    prepare.add_argument('--version', type=app_version, required=True)
    prepare.add_argument('--source-sha', required=True)
    prepare.add_argument('--repository', required=True)
    prepare.add_argument('--run-url', required=True)
    prepare.add_argument('--edition', choices=('demo', 'official'), default='demo')
    prepare.add_argument('--data-lock', type=Path)
    prepare.add_argument('--test-summary', type=Path)
    prepare.add_argument('--automatic-updates', action='store_true')
    prepare.add_argument('--description', default='')
    prepare.add_argument('--win7-package-dir', type=Path)
    prepare.add_argument('--runtime-dir', type=Path, help='普通安装包对应的运行资源目录')
    args = parser.parse_args()
    try:
        if args.command == 'bundle':
            bundle(args.package_dir, args.output_dir, args.version, args.source_sha,
                   args.repository, args.run_url, args.edition, args.data_lock, args.test_summary,
                   args.automatic_updates, args.description, args.win7_package_dir, args.runtime_dir)
        else:
            print('Valid demo version: ' + args.version)
    except (ValueError, OSError, KeyError) as error:
        parser.exit(1, str(error) + '\n')


if __name__ == '__main__':
    main()
