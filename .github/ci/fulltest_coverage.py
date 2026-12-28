#!/usr/bin/env python3
# Copyright (c) 2026 T-HEAD (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
"""Select and reconcile dual-platform fulltest host coverage."""

import argparse
from collections import Counter
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tarfile

import coverage
import fulltest_matrix
import run_cases

EXPECTED_CASES = 1086
SCHEMA_VERSION = 2


def selection(output):
    revision = os.environ.get('GITHUB_SHA', '')
    if not coverage.SHA.fullmatch(revision):
        raise ValueError('A full source revision is required')
    matrix = fulltest_matrix.matrix()
    profiles = []
    ids = set()
    for worker in matrix['include']:
        cases = run_cases.load_cases(worker['profile'])
        if len(cases) != worker['cases']:
            raise ValueError(f'Fulltest matrix count mismatch for {worker["profile"]}')
        ids.update(case['case_id'] for case in cases)
        profiles.append({**worker, 'cases': [
            {'case_id': case['case_id'], 'name': case['name']} for case in cases]})
    count = sum(len(profile['cases']) for profile in profiles)
    if len(profiles) != 10 or count != EXPECTED_CASES or len(ids) != EXPECTED_CASES:
        raise ValueError(f'Expected 10 profiles and {EXPECTED_CASES} unique Cases, '
                         f'got {len(profiles)} and {count}/{len(ids)}')
    value = {'schema_version': SCHEMA_VERSION, 'repository': 't-head/sailshmem',
             'source_revision': revision, 'case_count': count, 'profiles': profiles}
    coverage.write_json(output, value)
    print(f'Selected {count} dual-platform fulltest Cases in {len(profiles)} profiles.')


def load_selection(path):
    selected = json.loads(path.read_text(encoding='utf-8'))
    if (selected.get('schema_version') != SCHEMA_VERSION
            or selected.get('repository') != 't-head/sailshmem'
            or selected.get('source_revision') != os.environ.get('GITHUB_SHA')
            or selected.get('case_count') != EXPECTED_CASES
            or len(selected.get('profiles', [])) != 10):
        raise ValueError('Fulltest coverage selection does not match this run')
    expected = [(row['profile'], row['platform'], row['nodes'], row['cards'], row['selector'], row['cases'])
                for row in fulltest_matrix.matrix()['include']]
    actual = [(row.get('profile'), row.get('platform'), row.get('nodes'), row.get('cards'),
               row.get('selector'), len(row.get('cases', []))) for row in selected['profiles']]
    if actual != expected:
        raise ValueError('Fulltest coverage profiles do not match the reviewed matrix')
    ids = [case['case_id'] for profile in selected['profiles'] for case in profile['cases']]
    if len(ids) != EXPECTED_CASES or len(set(ids)) != EXPECTED_CASES:
        raise ValueError('Duplicate or missing Case identity in fulltest selection')
    return selected


def result_rows(path, expected_cases):
    rows = [json.loads(line) for line in path.read_text(encoding='utf-8').splitlines() if line.strip()]
    ids = [row.get('case_id') for row in rows]
    expected = {case['case_id'] for case in expected_cases}
    if len(rows) != len(expected) or set(ids) != expected or len(set(ids)) != len(ids):
        raise ValueError('Case results do not exactly match the profile selection')
    if any(row.get('status') not in coverage.STATUSES for row in rows):
        raise ValueError('Unknown Case status in fulltest results')
    return rows


def read_shards(selection_path, root):
    selected = load_selection(selection_path)
    rows = []
    profiles = []
    errors = []
    for profile in selected['profiles']:
        name = profile['profile']
        candidates = [path for path in root.iterdir() if path.is_dir()
                      and (path.name == name or path.name.endswith('-shard-' + name))] if root.is_dir() else []
        if len(candidates) != 1:
            errors.append(f'{name}: expected one result shard, found {len(candidates)}')
            continue
        shard = candidates[0]
        try:
            profile_rows = result_rows(shard / 'results/results.jsonl', profile['cases'])
            exit_status = int((shard / 'test-exit-status.txt').read_text().strip())
        except (OSError, ValueError, KeyError, json.JSONDecodeError) as error:
            errors.append(f'{name}: {error}')
            continue
        for row in profile_rows:
            rows.append({**row, 'coverage_profile': name, 'platform': profile['platform']})
        profiles.append({**profile, 'shard': shard, 'test_exit_status': exit_status})
    return selected, profiles, rows, errors


def restore_rank(base_build, destination, archive):
    host_objects = Path('src/CMakeFiles/sailshmem_host.dir')
    for note in (base_build / host_objects).rglob('*.gcno'):
        if not note.is_file() or note.is_symlink():
            continue
        target = destination / note.relative_to(base_build)
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(note, target)
    coverage.restore_profiles(destination, archive)


def archive_profiles(base_build, builds_root, rank_builds, output):
    with tarfile.open(output, 'w:gz') as archive:
        for note in base_build.rglob('*.gcno'):
            if note.is_file() and not note.is_symlink():
                archive.add(note, arcname=Path('notes') / note.relative_to(base_build), recursive=False)
        for build in rank_builds:
            for counter in build.rglob('*.gcda'):
                if counter.is_file() and not counter.is_symlink():
                    name = Path('ranks') / build.relative_to(builds_root) / counter.relative_to(build)
                    archive.add(counter, arcname=name, recursive=False)


def render(source, object_builds, output):
    """Render one report from independent per-rank object directories."""
    (output / 'html').mkdir()
    host_builds = [build / 'src/CMakeFiles/sailshmem_host.dir' for build in object_builds]
    args = ['gcovr', '--config', os.devnull, '--root', str(source),
            '--filter', re.escape(str(source / 'src/host')) + '/',
            '--gcov-executable', f'gcov --relative-only --source-prefix {source}',
            '--gcov-suspicious-hits-threshold', str(coverage.SUSPICIOUS_HITS_THRESHOLD),
            '--exclude', r'.*\.(cu|cuh)$', '--html-details', str(output / 'html/index.html'),
            '--cobertura', str(output / 'coverage.xml'),
            '--json-summary', str(output / 'gcovr-summary.json'),
            '--print-summary', *map(str, host_builds)]
    rc = coverage.command(args, output / 'gcovr.log', source, 1800)
    if rc:
        raise ValueError(f'gcovr failed with exit code {rc}; see gcovr.log')
    return coverage.coverage_summary(output / 'coverage.xml', output / 'gcovr-summary.json', source)


def report(source, selection_path, shards, output, execution_result):
    source = source.resolve()
    output = output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    summary = {'scope': 'sailSHMEM C++ host code', 'selection': 'dual-platform fulltest',
               'status': 'failed', 'coverage': None, 'source_revision': os.environ.get('GITHUB_SHA')}
    rows = []
    errors = []
    try:
        selected, profiles, rows, errors = read_shards(selection_path, shards)
        if (source / 'revision.txt').read_text().strip() != selected['source_revision']:
            raise ValueError('Coverage runtime and source revisions differ')
        if subprocess.check_output(['git', '-C', str(source), 'rev-parse', 'HEAD'],
                                   text=True).strip() != selected['source_revision']:
            raise ValueError('Coverage checkout and selection revisions differ')
        base_build = source / 'build'
        builds_root = output / 'object-builds'
        rank_builds = []
        profile_results = []
        for profile in profiles:
            name = profile['profile']
            collected = 0
            for rank in range(profile['nodes']):
                archive = profile['shard'] / f'profiles-rank{rank}.tar.gz'
                if not archive.is_file():
                    errors.append(f'{name}: missing rank {rank} coverage archive')
                    continue
                destination = builds_root / name / f'rank{rank}'
                destination.mkdir(parents=True)
                restore_rank(base_build, destination, archive)
                rank_builds.append(destination)
                collected += 1
            counts = Counter(row['status'] for row in rows if row['coverage_profile'] == name)
            profile_results.append({'profile': name, 'platform': profile['platform'],
                                    'nodes': profile['nodes'], 'expected_cases': len(profile['cases']),
                                    'counts': dict(counts), 'test_exit_status': profile['test_exit_status'],
                                    'coverage_ranks': collected})
        if not rank_builds:
            raise ValueError('No fulltest coverage shards are available')
        metrics = render(source, rank_builds, output)
        for name in ('lines', 'functions', 'branches'):
            metric = metrics[name]
            if metric.get('percent') is None and metric['total']:
                metric['percent'] = round(100 * metric['covered'] / metric['total'], 2)
        counters = sum(len(list(build.rglob('*.gcda'))) for build in rank_builds)
        notes = len([note for note in base_build.rglob('*.gcno') if note.is_file()])
        metrics['profiles'] = {'notes': notes, 'counters': counters, 'ranks': len(rank_builds)}
        archive_profiles(base_build, builds_root, rank_builds, output / 'profiles.tar.gz')
        summary['coverage'] = metrics
        counts = Counter(row['status'] for row in rows)
        platforms = {}
        for platform in ('m890p', 'oam810e_eic'):
            platform_rows = [row for row in rows if row['platform'] == platform]
            platforms[platform] = {
                'expected_cases': sum(len(p['cases']) for p in selected['profiles']
                                      if p['platform'] == platform),
                'counts': dict(Counter(row['status'] for row in platform_rows))}
        complete = (not errors and len(rows) == EXPECTED_CASES and counts['PASSED'] == EXPECTED_CASES
                    and execution_result == 'success'
                    and all(p['test_exit_status'] == 0 and p['coverage_ranks'] == p['nodes']
                            for p in profile_results))
        summary.update(expected_cases=EXPECTED_CASES, counts=dict(counts), platforms=platforms,
                       profile_results=profile_results, case_results=rows, errors=errors)
        summary['status'] = 'passed' if complete else 'partial'
    except (ValueError, OSError, KeyError, subprocess.SubprocessError, tarfile.TarError,
            json.JSONDecodeError) as error:
        errors.append(str(error))
        summary['errors'] = errors
    finally:
        with (output / 'results.jsonl').open('w', encoding='utf-8') as stream:
            for row in rows:
                stream.write(json.dumps(row, sort_keys=True) + '\n')
        coverage.write_json(output / 'summary.json', summary)
        lines = ['### sailSHMEM dual-platform fulltest host coverage', '',
                 f"- Result: **{summary['status']}**."]
        if 'expected_cases' in summary:
            lines.append(f"- Planned: {EXPECTED_CASES} Cases across 10 profiles.")
            lines.append('- Results: ' + ', '.join(f'{key} {value}' for key, value
                                                   in sorted(summary['counts'].items())))
            for platform, result in summary['platforms'].items():
                counts = ', '.join(f'{key} {value}' for key, value in sorted(result['counts'].items()))
                lines.append(f"- {platform}: {result['expected_cases']} planned; {counts or 'no results'}")
            for profile in summary['profile_results']:
                counts = ', '.join(f'{key} {value}' for key, value in sorted(profile['counts'].items()))
                lines.append(f"  - {profile['profile']}: {counts}; "
                             f"ranks {profile['coverage_ranks']}/{profile['nodes']}")
        if summary['coverage'] is not None:
            for name in ('lines', 'functions', 'branches'):
                metric = summary['coverage'][name]
                percent = f" ({metric['percent']}%)" if metric.get('percent') is not None else ''
                lines.append(f"- {name.capitalize()}: {metric['covered']} / {metric['total']}{percent}")
            lines.append(f"- Raw profiles: {summary['coverage']['profiles']['counters']} counters, "
                         f"{summary['coverage']['profiles']['notes']} notes, "
                         f"{summary['coverage']['profiles']['ranks']} rank shards.")
        for error in summary.get('errors', []):
            lines.append(f'- Error: {error}')
        (output / 'summary.md').write_text('\n'.join(lines) + '\n', encoding='utf-8')
    return int(summary['status'] != 'passed')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='command', required=True)
    select_parser = sub.add_parser('select')
    select_parser.add_argument('--output', type=Path, required=True)
    report_parser = sub.add_parser('report')
    report_parser.add_argument('--source', type=Path, required=True)
    report_parser.add_argument('--selection', type=Path, required=True)
    report_parser.add_argument('--shards', type=Path, required=True)
    report_parser.add_argument('--output', type=Path, required=True)
    report_parser.add_argument('--execution-result', required=True)
    args = parser.parse_args()
    if args.command == 'select':
        return selection(args.output)
    return report(args.source, args.selection, args.shards, args.output, args.execution_result)


if __name__ == '__main__':
    raise SystemExit(main())
