# Copyright (c) 2026 T-HEAD (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
import json
import os
from pathlib import Path
import tarfile
import tempfile
import unittest
from unittest.mock import patch

import fulltest_coverage


SHA = 'c' * 40


class FulltestSelectionTests(unittest.TestCase):
    def test_selection_contains_the_complete_dual_platform_matrix(self):
        with tempfile.TemporaryDirectory() as temp, patch.dict(os.environ, {'GITHUB_SHA': SHA}):
            output = Path(temp) / 'selection.json'
            fulltest_coverage.selection(output)
            selected = fulltest_coverage.load_selection(output)
            self.assertEqual(selected['case_count'], 1086)
            self.assertEqual(len(selected['profiles']), 10)
            self.assertEqual(sum(len(p['cases']) for p in selected['profiles']), 1086)
            self.assertEqual(sum(len(p['cases']) for p in selected['profiles']
                                 if p['platform'] == 'm890p'), 534)
            self.assertEqual(sum(len(p['cases']) for p in selected['profiles']
                                 if p['platform'] == 'oam810e_eic'), 552)
            self.assertEqual(sum(p['nodes'] for p in selected['profiles']), 15)

    def test_reconciliation_retains_available_profiles_and_reports_missing_shards(self):
        with tempfile.TemporaryDirectory() as temp, patch.dict(os.environ, {'GITHUB_SHA': SHA}):
            root = Path(temp)
            selection = root / 'selection.json'
            fulltest_coverage.selection(selection)
            selected = json.loads(selection.read_text())
            profile = selected['profiles'][0]
            shard = root / 'shards' / ('ci-shard-' + profile['profile'])
            (shard / 'results').mkdir(parents=True)
            with (shard / 'results/results.jsonl').open('w') as stream:
                for case in profile['cases']:
                    stream.write(json.dumps({'case_id': case['case_id'], 'status': 'PASSED'}) + '\n')
            (shard / 'test-exit-status.txt').write_text('0\n')
            _, profiles, rows, errors = fulltest_coverage.read_shards(selection, root / 'shards')
            self.assertEqual(len(profiles), 1)
            self.assertEqual(len(rows), 154)
            self.assertEqual(len(errors), 9)
            self.assertTrue(all(row['coverage_profile'] == profile['profile'] for row in rows))
            self.assertTrue(all(row['platform'] == 'm890p' for row in rows))

    def test_report_is_complete_or_partial_without_losing_case_results(self):
        with tempfile.TemporaryDirectory() as temp, patch.dict(os.environ, {'GITHUB_SHA': SHA}):
            root = Path(temp)
            selection = root / 'selection.json'
            fulltest_coverage.selection(selection)
            selected = json.loads(selection.read_text())
            source = root / 'source'
            objects = source / 'build/src/CMakeFiles/sailshmem_host.dir'
            objects.mkdir(parents=True)
            (objects / 'host.gcno').write_bytes(b'notes')
            (source / 'revision.txt').write_text(SHA + '\n')
            shards = root / 'shards'
            for profile in selected['profiles']:
                shard = shards / ('ci-shard-' + profile['profile'])
                (shard / 'results').mkdir(parents=True)
                with (shard / 'results/results.jsonl').open('w') as stream:
                    for case in profile['cases']:
                        stream.write(json.dumps({'case_id': case['case_id'], 'status': 'PASSED'}) + '\n')
                (shard / 'test-exit-status.txt').write_text('0\n')
                for rank in range(profile['nodes']):
                    with tarfile.open(shard / f'profiles-rank{rank}.tar.gz', 'w:gz') as archive:
                        counter = shard / 'host.gcda'
                        counter.write_bytes(b'counters')
                        archive.add(counter, arcname='src/CMakeFiles/sailshmem_host.dir/host.gcda')
            metrics = {'files': 1,
                       'lines': {'covered': 1, 'total': 2, 'percent': 50.0},
                       'functions': {'covered': 1, 'total': 2},
                       'branches': {'covered': 0, 'total': 0, 'percent': None}}
            with patch.object(fulltest_coverage, 'render', return_value=metrics), \
                    patch.object(fulltest_coverage.subprocess, 'check_output', return_value=SHA + '\n'):
                complete = fulltest_coverage.report(source, selection, shards, root / 'complete', 'success')
                partial = fulltest_coverage.report(source, selection, shards, root / 'partial', 'failure')
            self.assertEqual(complete, 0)
            self.assertEqual(partial, 1)
            complete_summary = json.loads((root / 'complete/summary.json').read_text())
            partial_summary = json.loads((root / 'partial/summary.json').read_text())
            self.assertEqual(complete_summary['status'], 'passed')
            self.assertEqual(partial_summary['status'], 'partial')
            self.assertEqual(complete_summary['coverage']['functions']['percent'], 50.0)
            self.assertEqual(len((root / 'complete/results.jsonl').read_text().splitlines()), 1086)
            self.assertEqual(len((root / 'partial/results.jsonl').read_text().splitlines()), 1086)
            self.assertIn('Branches: 0 / 0', (root / 'partial/summary.md').read_text())


class FulltestWorkflowContractTests(unittest.TestCase):
    def test_workflow_collects_all_profiles_ranks_and_results(self):
        workflow = Path(__file__).with_name('..').joinpath(
            'workflows/sailshmem-fulltest-coverage.yml').read_text()
        self.assertIn('Validate the 1086-case dual-platform selection', workflow)
        self.assertIn('max-parallel: 10', workflow)
        self.assertIn("launch_mode: ${{ matrix.nodes == 2 && 'master' || 'each-node' }}", workflow)
        self.assertIn('bash .github/ci/coverage-collect.sh "$shared"', workflow)
        self.assertIn('coverage-report/results.jsonl', workflow)
        self.assertIn("pattern: ${{ env.COVERAGE_KEY }}-shard-*", workflow)
        self.assertIn("sanity '/mnt${{ env.COVERAGE_ROOT }}/ci-build'", workflow)
        self.assertIn('- name: Verify the staged runtime\n        shell: bash', workflow)


if __name__ == '__main__':
    unittest.main()
