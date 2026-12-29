"""以独立用户目录验证正式资源，只输出可公开的测试状态。"""

import argparse
import csv
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import uuid

from official_data import digest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--binaries', type=Path, required=True)
    parser.add_argument('--runtime-dir', type=Path, required=True)
    parser.add_argument('--output-dir', type=Path, required=True)
    parser.add_argument('--require-character-model', action='store_true')
    parser.add_argument('--require-candidate-ranker', action='store_true')
    args = parser.parse_args()
    runtime = args.runtime_dir.resolve()
    binaries = args.binaries.resolve()
    output = args.output_dir.resolve()
    if output == runtime or output.is_relative_to(runtime) or runtime.is_relative_to(output):
        parser.error('Test output and runtime must not overlap')
    checks = {
        'sequence_test': ['@USER_DIR@'],
        'lexicon_import_engine_test': [str(runtime)],
        'uvmode_engine_test': [str(runtime), '@USER_DIR@'],
        'config_gate_test': [str(runtime)],
    }
    for name in checks:
        if not (binaries / (name + '.exe')).is_file():
            parser.error('Missing formal-data test executable: ' + name)
    output.mkdir(parents=True, exist_ok=False)
    results = []
    for name, parameters in checks.items():
        token = uuid.uuid4().hex
        user = output / 'users' / token
        user.mkdir(parents=True, exist_ok=False)
        env = os.environ.copy()
        env['CORAL_TEST_NAMESPACE'] = token
        env['CORAL_USER_DATA_DIR'] = str(user)
        env['CORAL_LANGENGINE_DATA_DIR'] = str(runtime)
        command = [str(binaries / (name + '.exe')),
                   *(str(user) if value == '@USER_DIR@' else value for value in parameters)]
        with (output / (name + '.log')).open('wb') as stream:
            try:
                result = subprocess.run(
                    command, env=env, stdout=stream, stderr=subprocess.STDOUT, timeout=120, check=False)
                status = {'name': name, 'exit_code': result.returncode, 'passed': result.returncode == 0}
            except subprocess.TimeoutExpired:
                status = {'name': name, 'exit_code': None, 'passed': False, 'timed_out': True}
        results.append(status)
        print(name + ': ' + ('PASS' if status['passed'] else 'FAIL'), flush=True)
    if args.require_character_model:
        model = runtime / 'data/generallexicon/character_model.coral'
        probe = binaries / 'coral_character_probe.exe'
        from official_data import character_record
        model_record = character_record(model)
        if model_record['precision'] != 'int8':
            raise ValueError('The release requires INT8 character weights')
        result = subprocess.run([str(probe), str(model), '--batch'],
                                input='今天\t可以写了\n我\t喜欢打字\n'.encode('utf-8'),
                                capture_output=True, timeout=120, check=False)
        (output / 'character_model_test.log').write_bytes(result.stdout + result.stderr)
        try:
            scores = [float(line) for line in result.stdout.decode('utf-8').splitlines()]
            passed = result.returncode == 0 and len(scores) == 2 and all(math.isfinite(score) for score in scores)
        except (ValueError, UnicodeError):
            passed = False
        results.append({'name': 'character_model_test', 'exit_code': result.returncode, 'passed': passed})
        print('character_model_test: ' + ('PASS' if passed else 'FAIL'), flush=True)
    if args.require_candidate_ranker:
        from official_data import CANDIDATE_RANKER, ranker_info
        model = runtime / 'data/generallexicon/candidate_ranker.coral'
        ranker_record = {'path': CANDIDATE_RANKER, **ranker_info(model)}
        result = subprocess.run([str(binaries / 'coral_ranker_probe.exe'), str(model)],
                                input=(' '.join(['0'] * 32) + '\n').encode(),
                                capture_output=True, timeout=120, check=False)
        (output / 'candidate_ranker_test.log').write_bytes(result.stdout + result.stderr)
        try:
            scores = [float(line) for line in result.stdout.decode('utf-8').splitlines()]
            passed = result.returncode == 0 and len(scores) == 1 and math.isfinite(scores[0])
        except (ValueError, UnicodeError):
            passed = False
        results.append({'name': 'candidate_ranker_test', 'exit_code': result.returncode, 'passed': passed})
        print('candidate_ranker_test: ' + ('PASS' if passed else 'FAIL'), flush=True)
    from official_data import SHORT_SENTENCE_NAME
    if (runtime / 'data/generallexicon' / SHORT_SENTENCE_NAME).is_file():
        # 复用正式运行资源，并为两个配置分别创建独立用户。
        cases = {
            'buyaolanyongshoulidequanli': '不要滥用手里的权力',
            'qianhaimeihuan': '钱还没还',
            'qianhaimeihuawan': '钱还没花完',
            'yifuhaimeihuan': '衣服还没换',
            'weihuzijidequanli': '维护自己的权利',
        }
        inputs = output / 'short-sentences.csv'
        with inputs.open('w', encoding='utf-8', newline='') as stream:
            csv.writer(stream).writerows(cases.items())
        preset = runtime / 'config/coralpinyinConfig.ini'
        settings = preset.read_text(encoding='utf-8-sig')
        if 'smartCandidates = true' not in settings:
            raise ValueError('Expected smart candidates enabled in the official configuration')
        quiet = output / 'short-sentences-statistical'
        (quiet / 'config').mkdir(parents=True)
        (quiet / 'config/coralpinyinConfig.ini').write_text(
            settings.replace('smartCandidates = true', 'smartCandidates = false'), encoding='utf-8')
        shutil.copytree(runtime / 'data', quiet / 'data')
        for mode, directory in (('default', runtime), ('statistical', quiet)):
            detail = output / ('short-sentences-' + mode + '.csv')
            command = [str(binaries / 'coral_parse_bench.exe'), str(directory), str(inputs), '--out', str(detail)]
            with (output / ('short-sentences-' + mode + '.log')).open('wb') as stream:
                run = subprocess.run(command, stdout=stream, stderr=subprocess.STDOUT, timeout=120)
            actual = {}
            if detail.is_file():
                with detail.open(encoding='utf-8-sig', newline='') as stream:
                    actual = {row['pinyin']: row['candidate1'] for row in csv.DictReader(stream) if row['ok'] == '1'}
            passed = run.returncode == 0 and actual == cases
            results.append({'name': 'short_sentence_' + mode + '_test',
                            'exit_code': run.returncode, 'passed': passed})
            print('short_sentence_' + mode + '_test: ' + ('PASS' if passed else 'FAIL'), flush=True)
    summary = {'format_version': 1, 'passed': all(item['passed'] for item in results),
               'runtime_manifest_sha256': digest(runtime / 'runtime-manifest.json'), 'tests': results}
    if args.require_character_model:
        summary['character_model'] = model_record
    if args.require_candidate_ranker:
        summary['candidate_ranker'] = ranker_record
    (output / 'summary.json').write_text(json.dumps(summary, indent=2) + '\n', encoding='utf-8')
    return 0 if summary['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
