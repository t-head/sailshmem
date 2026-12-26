# Copyright (c) 2026 T-HEAD (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
import json
import os
from pathlib import Path
import tarfile
import tempfile
import unittest
from unittest.mock import patch

import coverage


class CoverageTests(unittest.TestCase):
    def test_host_source_rules(self):
        self.assertTrue(coverage.host_source('src/host/init/init.cpp'))
        self.assertTrue(coverage.host_source('src/host/comm/putget.cpp'))
        for name in ('src/device/init/init_device.cpp', 'src/host/init/init.cu',
                     'src/host/init/init.cuh', '/src/host/init/init.cpp',
                     '../src/host/init/init.cpp', 'perftest/host/init.cpp'):
            self.assertFalse(coverage.host_source(name), name)

    def test_selection_has_the_reviewed_single_node_cases(self):
        with tempfile.TemporaryDirectory() as temp, patch.dict(os.environ, {'GITHUB_SHA': 'a' * 40}):
            output = Path(temp) / 'selection.json'
            coverage.selection(output)
            selected = json.loads(output.read_text())
            self.assertEqual(selected['case_count'], 17)
            self.assertEqual(selected['nodes'], 1)
            self.assertEqual(len({case['case_id'] for case in selected['cases']}), 17)

    def test_profile_archive_requires_matching_notes(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            build = root / 'build'
            (build / 'src/host').mkdir(parents=True)
            (build / 'src/host/init.gcno').write_bytes(b'notes')
            (build / 'src/host/init.gcda').write_bytes(b'counters')
            output = root / 'profiles.tar.gz'
            coverage.profiles(build, output)
            with tarfile.open(output, 'r:gz') as archive:
                self.assertEqual(archive.getnames(), ['src/host/init.gcda'])
            (build / 'src/host/init.gcno').unlink()
            with self.assertRaisesRegex(ValueError, 'no matching build note'):
                coverage.profiles(build, root / 'invalid.tar.gz')

    def test_coverage_summary_checks_host_scope_and_counts(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            source = root / 'source'
            path = source / 'src/host/init'
            path.mkdir(parents=True)
            (path / 'init.cpp').touch()
            xml = root / 'coverage.xml'
            xml.write_text('<coverage lines-valid="10" lines-covered="5" branches-valid="4" branches-covered="2">'
                           '<packages><package><classes>'
                           '<class filename="src/host/init/init.cpp"/>'
                           '</classes></package></packages></coverage>')
            summary = root / 'summary.json'
            summary.write_text('{"function_covered": 3, "function_total": 6}')
            metrics = coverage.coverage_summary(xml, summary, source)
            self.assertEqual(metrics['lines'], {'covered': 5, 'total': 10, 'percent': 50.0})
            self.assertEqual(metrics['functions'], {'covered': 3, 'total': 6})

    def test_collect_preserves_absolute_host_sources_with_source_prefix(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            source = root / 'source'
            host = source / 'src/host/init'
            host.mkdir(parents=True)
            (host / 'init.cpp').touch()
            build = source / 'build'
            profiles = build / 'src/CMakeFiles/sailshmem_host.dir'
            profiles.mkdir(parents=True)
            (profiles / 'init.gcno').write_bytes(b'notes')
            (profiles / 'init.gcda').write_bytes(b'counters')
            output = root / 'report'
            output.mkdir()
            commands = []

            def fake_command(args, log, cwd, timeout):
                commands.append(args)
                (output / 'coverage.xml').write_text(
                    '<coverage lines-valid="10" lines-covered="5" branches-valid="4" branches-covered="2">'
                    '<packages><package><classes><class filename="src/host/init/init.cpp"/>'
                    '</classes></package></packages></coverage>')
                (output / 'gcovr-summary.json').write_text(
                    '{"function_covered": 3, "function_total": 6}')
                return 0

            with patch.object(coverage, 'command', side_effect=fake_command):
                metrics = coverage.collect(source, build, output)

            args = commands[0]
            executable = args[args.index('--gcov-executable') + 1]
            self.assertEqual(executable, f'gcov --relative-only --source-prefix {source}')
            self.assertEqual(args[-1], str(profiles))
            self.assertEqual(metrics['profiles'], {'notes': 1, 'counters': 1})
            self.assertEqual(metrics['lines']['covered'], 5)

    def test_result_reconciliation_rejects_missing_cases(self):
        with tempfile.TemporaryDirectory() as temp, patch.dict(os.environ, {'GITHUB_SHA': 'b' * 40}):
            root = Path(temp)
            selected = {'repository': 't-head/sailshmem', 'platform': 'm890p', 'nodes': 1,
                        'source_revision': 'b' * 40, 'case_count': 17,
                        'cases': [{'case_id': str(index), 'name': str(index)} for index in range(17)]}
            selection = root / 'selection.json'
            selection.write_text(json.dumps(selected))
            shard = root / 'shard'
            (shard / 'results').mkdir(parents=True)
            (shard / 'results/results.jsonl').write_text('{"case_id":"0","status":"PASSED"}\n')
            with self.assertRaisesRegex(ValueError, 'do not exactly match'):
                coverage.read_results(selection, shard)


class CoverageWorkflowContractTests(unittest.TestCase):
    def test_worker_uses_github_comm_run_root_with_read_write_mount(self):
        workflow = Path(__file__).with_name('..').joinpath('workflows/sailshmem-m890p-coverage.yml').read_text()
        run = '${{ github.run_id }}-${{ github.run_attempt }}'
        self.assertIn(f'COVERAGE_ROOT: /wl_nas/github/comm/{run}', workflow)
        self.assertIn(f'/wl_nas/github/comm/{run}:/mnt/wl_nas/github/comm/{run}:rw', workflow)
        self.assertNotIn('/wl_nas/devops/${{ env.COVERAGE_KEY }}', workflow)
        self.assertNotIn('/wl_nas/devops/${{ env.COVERAGE_ROOT }}', workflow)


if __name__ == '__main__':
    unittest.main()
