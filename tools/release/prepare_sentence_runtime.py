"""为已验证的正式资源生成带中句统计表的独立运行目录。"""
import argparse
import json
import shutil
import struct
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'data'))
from paths import digest, output_path
from runtime_manifest import inventory, verify, verify_runtime, write_runtime

MODEL_NAME = 'sentence_model.coral'
GENERAL = 'data/generallexicon'
# 权重按配套词库和模型校准。模型更新时应同步验证这组绑定关系。
BINDINGS = {
    'mainlexicon.coral': '7e5608dea459a0cdac9a1948760b1e1ca2752198a79ca0de9008ec81927dbe97',
    'languagemodel.coral': 'fd263cc9fea95339382b166eff6040bfc2a6fb9b8c9ad18cf6cd3f8137c711f5',
    'character_model.coral': 'b202ab7a3fe603bad2ad4d46e85dc978e8234844b6809c288f276a4ff9ae7bab',
    'candidate_ranker.coral': '01adfa6c86f45a38e486295144f3f917bcbf30d03c933d8ec07076493e684af5',
    MODEL_NAME: '06ed77b0b61f31a5819645e7e3db1f1b9c62d2d5687224d2cf405b81730f0c47',
}


def sentence_profile(directory):
    for name, expected in BINDINGS.items():
        if digest(directory / name) != expected:
            raise ValueError('Sentence model binding mismatch: ' + name)
    total = sum((directory / name).stat().st_size for name in BINDINGS if name != 'mainlexicon.coral')
    if total > 30_000_000:
        raise ValueError('Combined model budget exceeded')
    with (directory / MODEL_NAME).open('rb') as stream:
        magic, size = struct.unpack('<II', stream.read(8))
    if magic != 0x374c4d43 or size != (directory / MODEL_NAME).stat().st_size:
        raise ValueError('Invalid sentence model header')
    return {'format': 'CML7', 'size': size, 'sha256': BINDINGS[MODEL_NAME],
            'bindings': BINDINGS, 'total_bytes': total, 'beam': 16, 'neural_paths': 4}


def prepare(runtime, model, output, version):
    manifest = json.loads((runtime / 'runtime-manifest.json').read_bytes())
    verify(runtime, manifest)
    verify_runtime(runtime)
    record = json.loads((runtime / 'build-record.json').read_bytes())
    if not (record.get('complete') and record.get('candidate_ranker') and record.get('ranking_profile')
            and record.get('tables', {}).get('format') == 'CBGN0001'):
        raise ValueError('Expected a complete paired runtime with ranking profile')
    if digest(model) != BINDINGS[MODEL_NAME]:
        raise ValueError('Unverified sentence model')
    target = output_path(output, [runtime, model], directory=True)
    for name in ('config', 'data'):
        shutil.copytree(runtime / name, target / name)
    shutil.copyfile(model, target / GENERAL / MODEL_NAME)
    record['sentence_model'] = sentence_profile(target / GENERAL)
    record['base_manifest_sha256'] = digest(runtime / 'runtime-manifest.json')
    record['engine_version'] = version
    record['data_version'] += '-sentence4'
    write_runtime(target, version)
    verify_runtime(target)
    def save(name, data):
        (target / name).write_text(json.dumps(data, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    save('build-record.json', record)
    result = {'format_version': 2, 'data_version': record['data_version'], 'engine_version': version,
              'excluded_files': ['runtime-manifest.json'], 'files': inventory(target)}
    save('runtime-manifest.json', result)
    verify(target, result)
    print('Sentence runtime prepared:', target, record['sentence_model']['total_bytes'])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--runtime-dir', type=Path, required=True)
    parser.add_argument('--model', type=Path, required=True)
    parser.add_argument('--output-dir', type=Path, required=True)
    parser.add_argument('--version', required=True)
    args = parser.parse_args()
    prepare(args.runtime_dir, args.model, args.output_dir, args.version)
