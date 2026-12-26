#!/usr/bin/env python3
# Copyright (c) 2026 T-HEAD (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
"""Validate sailSHMEM coverage selections, raw GCOV profiles and reports."""

import argparse
from collections import Counter
import json
import os
from pathlib import Path, PurePosixPath
import re
import shlex
import shutil
import signal
import subprocess
import sys
import tarfile
import xml.etree.ElementTree as ET

SOURCE = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(SOURCE / '.github/xtest'))
import run_cases

PLATFORM = 'm890p'
EXPECTED_CASES = 17
SHA = re.compile(r'[0-9a-f]{40}\Z')
STATUSES = {'PASSED', 'FAILED', 'SKIPPED'}
SUSPICIOUS_HITS_THRESHOLD = 1 << 40


def write_json(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, indent=2, sort_keys=True) + '\n', encoding='utf-8')


def selection(output):
    revision = os.environ.get('GITHUB_SHA', '')
    if not SHA.fullmatch(revision):
        raise ValueError('A full source revision is required')
    cases = run_cases.load_cases(PLATFORM)
    if len(cases) != EXPECTED_CASES:
        raise ValueError(f'Expected {EXPECTED_CASES} M890P coverage Cases, got {len(cases)}')
    value = {'schema_version': 1, 'repository': 't-head/sailshmem', 'source_revision': revision,
             'platform': PLATFORM, 'nodes': 1, 'case_count': len(cases),
             'cases': [{'case_id': case['case_id'], 'name': case['name']} for case in cases]}
    write_json(output, value)
    print(f'Selected {len(cases)} single-node M890P Cases for host coverage.')


def profiles(build, output):
    build = build.resolve()
    counters = sorted(path for path in build.rglob('*.gcda')
                      if path.is_file() and not path.is_symlink())
    if not counters:
        raise ValueError('No GCOV counters were produced by the instrumented tests')
    notes = set()
    output.parent.mkdir(parents=True, exist_ok=True)
    with tarfile.open(output, 'w:gz') as archive:
        for path in counters:
            relative = path.relative_to(build)
            note = path.with_suffix('.gcno')
            if not note.is_file() or note.is_symlink():
                raise ValueError(f'GCOV counter has no matching build note: {relative}')
            notes.add(note)
            archive.add(path, arcname=relative, recursive=False)
    print(f'Collected {len(counters)} GCOV counters with {len(notes)} matching notes.')


def read_results(selection_path, shard):
    selected = json.loads(selection_path.read_text(encoding='utf-8'))
    if (selected['repository'] != 't-head/sailshmem' or selected['platform'] != PLATFORM
            or selected['nodes'] != 1 or selected['case_count'] != EXPECTED_CASES
            or selected['source_revision'] != os.environ.get('GITHUB_SHA')):
        raise ValueError('Coverage selection does not match this run')
    expected = [case['case_id'] for case in selected['cases']]
    if len(set(expected)) != EXPECTED_CASES:
        raise ValueError('Duplicate Case identity in coverage selection')
    result_path = shard / 'results/results.jsonl'
    rows = [json.loads(line) for line in result_path.read_text(encoding='utf-8').splitlines() if line.strip()]
    ids = [row.get('case_id') for row in rows]
    if len(rows) != EXPECTED_CASES or set(ids) != set(expected) or len(set(ids)) != len(ids):
        raise ValueError('Case results do not exactly match the coverage selection')
    if any(row.get('status') not in STATUSES for row in rows):
        raise ValueError('Unknown Case status in coverage results')
    return selected, rows, Counter(row['status'] for row in rows)


def restore_profiles(build, archive):
    build = build.resolve()
    count = 0
    with tarfile.open(archive, 'r:gz') as source:
        for member in source:
            name = PurePosixPath(member.name)
            if (name.is_absolute() or '..' in name.parts or not member.isfile()
                    or name.suffix != '.gcda'):
                raise ValueError(f'Invalid raw coverage member: {member.name}')
            destination = build.joinpath(*name.parts)
            destination.parent.mkdir(parents=True, exist_ok=True)
            with source.extractfile(member) as src, destination.open('wb') as dst:
                shutil.copyfileobj(src, dst)
            count += 1
    if not count:
        raise ValueError('The raw coverage archive is empty')


def host_source(filename):
    path = PurePosixPath(filename)
    return (not path.is_absolute() and '..' not in path.parts and len(path.parts) > 2
            and path.parts[:2] == ('src', 'host')
            and path.suffix not in ('.cu', '.cuh'))


def coverage_summary(xml_path, json_path, source):
    root = ET.parse(xml_path).getroot()
    names = [item.get('filename', '') for item in root.findall('.//class')]
    if not names or any(not host_source(name) for name in names):
        raise ValueError('Coverage contains no host source or includes out-of-scope source')
    for name in names:
        path = (source / name).resolve()
        if not path.is_file() or not path.is_relative_to((source / 'src/host').resolve()):
            raise ValueError(f'Coverage source does not match the checkout: {name}')
    lines = int(root.get('lines-valid', '0'))
    covered = int(root.get('lines-covered', '0'))
    if not 0 < covered <= lines:
        raise ValueError('No executed sailSHMEM host lines; instrumentation must be verified')
    branches = int(root.get('branches-valid', '0'))
    branch_covered = int(root.get('branches-covered', '0'))
    if not 0 <= branch_covered <= branches:
        raise ValueError('Invalid branch counts')
    raw = json.loads(json_path.read_text(encoding='utf-8'))
    return {'files': len(set(names)),
            'lines': {'covered': covered, 'total': lines, 'percent': round(100 * covered / lines, 2)},
            'branches': {'covered': branch_covered, 'total': branches,
                         'percent': round(100 * branch_covered / branches, 2) if branches else None},
            'functions': {'covered': raw.get('function_covered'), 'total': raw.get('function_total')}}


def command(args, log, cwd, timeout):
    with log.open('w', encoding='utf-8') as stream:
        stream.write('$ ' + shlex.join(list(map(str, args))) + '\n')
        stream.flush()
        process = subprocess.Popen(list(map(str, args)), cwd=cwd, stdout=stream,
                                   stderr=subprocess.STDOUT, start_new_session=True)
        try:
            return process.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            os.killpg(process.pid, signal.SIGTERM)
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                os.killpg(process.pid, signal.SIGKILL)
                process.wait()
            stream.write('\nCoverage command timed out.\n')
            return 124


def collect(source, build, output):
    files = sorted(path for path in build.rglob('*')
                   if path.suffix in ('.gcno', '.gcda') and path.is_file() and not path.is_symlink())
    notes = sum(path.suffix == '.gcno' for path in files)
    counters = sum(path.suffix == '.gcda' for path in files)
    with tarfile.open(output / 'profiles.tar.gz', 'w:gz') as archive:
        for path in files:
            archive.add(path, arcname=path.relative_to(build), recursive=False)
    if not notes or not counters:
        raise ValueError(f'Missing GCOV data: {notes} .gcno files, {counters} .gcda files')
    (output / 'html').mkdir()
    host_build = build / 'src/CMakeFiles/sailshmem_host.dir'
    # Source filters are applied after GCOV parsing. Do not scan unexecuted
    # examples/tests whose notes may require counters or generated sources.
    args = ['gcovr', '--config', os.devnull, '--root', str(source),
            '--filter', re.escape(str(source / 'src/host')) + '/',
            '--gcov-executable', f'gcov --relative-only --source-prefix {source}',
            '--gcov-suspicious-hits-threshold', str(SUSPICIOUS_HITS_THRESHOLD),
            '--exclude', r'.*\.(cu|cuh)$', '--html-details', str(output / 'html/index.html'),
            '--cobertura', str(output / 'coverage.xml'),
            '--json-summary', str(output / 'gcovr-summary.json'),
            '--print-summary', str(host_build)]
    rc = command(args, output / 'gcovr.log', source, 300)
    if rc:
        raise ValueError(f'gcovr failed with exit code {rc}; see gcovr.log')
    metrics = coverage_summary(output / 'coverage.xml', output / 'gcovr-summary.json', source)
    metrics['profiles'] = {'notes': notes, 'counters': counters}
    return metrics


def report(source, selection_path, shard, output, execution_result):
    source = source.resolve()
    output = output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    summary = {'scope': 'sailSHMEM C++ host code', 'platform': PLATFORM, 'status': 'failed',
               'coverage': None, 'source_revision': os.environ.get('GITHUB_SHA')}
    try:
        selected, rows, counts = read_results(selection_path, shard)
        if (source / 'revision.txt').read_text().strip() != selected['source_revision']:
            raise ValueError('Coverage runtime and source revisions differ')
        if subprocess.check_output(['git', '-C', str(source), 'rev-parse', 'HEAD'], text=True).strip() != selected['source_revision']:
            raise ValueError('Coverage checkout and selection revisions differ')
        restore_profiles(source / 'build', shard / 'profiles.tar.gz')
        summary.update(expected_cases=EXPECTED_CASES, counts=dict(counts), case_results=rows)
        summary['coverage'] = collect(source, source / 'build', output)
        complete = counts['PASSED'] == EXPECTED_CASES and execution_result == 'success'
        summary['status'] = 'passed' if complete else 'partial'
    except (ValueError, OSError, KeyError, subprocess.SubprocessError, tarfile.TarError) as error:
        summary['error'] = str(error)
    finally:
        write_json(output / 'summary.json', summary)
        lines = ['### sailSHMEM M890P CX8 host coverage', '', f"- Result: **{summary['status']}**."]
        if 'expected_cases' in summary:
            lines += [f"- Planned: {EXPECTED_CASES} single-node Cases.",
                      '- Results: ' + ', '.join(f'{key} {value}' for key, value in sorted(summary['counts'].items()))]
        if summary['status'] == 'partial':
            lines.append('- **Partial report**: valid counters were collected, but the run did not fully pass.')
        if summary['coverage'] is not None:
            for name in ('lines', 'functions', 'branches'):
                metric = summary['coverage'][name]
                if metric['covered'] is not None and metric['total'] is not None:
                    lines.append(f"- {name.capitalize()}: {metric['covered']} / {metric['total']}")
            lines.append(f"- Raw profiles: {summary['coverage']['profiles']['counters']} counters, "
                         f"{summary['coverage']['profiles']['notes']} notes.")
        if 'error' in summary:
            lines.append(f"- {summary['error']}")
        (output / 'summary.md').write_text('\n'.join(lines) + '\n', encoding='utf-8')
    return int(summary['status'] != 'passed')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='command', required=True)
    select_parser = sub.add_parser('select')
    select_parser.add_argument('--output', type=Path, required=True)
    profile_parser = sub.add_parser('profiles')
    profile_parser.add_argument('--build', type=Path, required=True)
    profile_parser.add_argument('--output', type=Path, required=True)
    report_parser = sub.add_parser('report')
    report_parser.add_argument('--source', type=Path, required=True)
    report_parser.add_argument('--selection', type=Path, required=True)
    report_parser.add_argument('--shard', type=Path, required=True)
    report_parser.add_argument('--output', type=Path, required=True)
    report_parser.add_argument('--execution-result', required=True)
    args = parser.parse_args()
    if args.command == 'select':
        return selection(args.output)
    if args.command == 'profiles':
        return profiles(args.build, args.output)
    return report(args.source, args.selection, args.shard, args.output, args.execution_result)


if __name__ == '__main__':
    raise SystemExit(main())
