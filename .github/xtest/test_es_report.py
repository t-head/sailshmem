# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
import json
import subprocess
import sys
import tempfile
import unittest
from datetime import datetime, timezone, timedelta
from pathlib import Path
from unittest.mock import patch

import es_report


def record(suite, profile, status, samples):
    return {
        'case_id': 'case-' + suite, 'name': 'example_' + suite, 'plan': 'sailSHMEM_shm_op_perf_plan_node1',
        'suite': 'op_perf_shm_single_node_suite', 'report_suite': suite, 'case_path': 'test/cases/example.py',
        'profile': profile, 'ranks': '2', 'ranks_per_node': '2', 'nodes': 1, 'transport': 'ibgda',
        'status': status, 'return_code': 0 if status == 'PASSED' else 1, 'error': '',
        'duration_seconds': 1.25, 'measurements': samples,
    }


class ESReportTests(unittest.TestCase):
    def setUp(self):
        self.now = datetime(2026, 12, 8, 12, tzinfo=timezone(timedelta(hours=8)))
        sample = {'model': 'shmem_g_latency', 'scope': 'None', 'size': '4',
                  'metric': 'latency', 'value': 0.4, 'unit': '-us'}
        self.records = [record('sailSHMEM_perf_icn', 'm890p-icn-perf-1n', 'PASSED', [sample]),
                        record('sailSHMEM_shm_perf_rdma', 'm890p-rdma-perf-1n', 'FAILED', [])]

    def test_documents_keep_report_suites_and_measurements(self):
        docs = es_report.build_documents(self.records, '123', '1', 'a' * 40, 'push',
                                         'https://example/run', self.now)
        self.assertEqual({d['suite'] for d in docs},
                         {'sailSHMEM_perf_icn', 'sailSHMEM_shm_perf_rdma'})
        self.assertEqual(docs[0]['payload']['metadata']['suite'], 'sailSHMEM_perf_icn')
        self.assertEqual(docs[0]['payload']['data']['Latency'], '0.4')
        self.assertEqual(docs[1]['payload']['status'], 'FAILED')
        self.assertEqual(len({d['id'] for d in docs}), 2)

    def test_publish_writes_nas_summary_and_uploads_each_suite(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            for profile, item in zip(('one', 'two'), self.records):
                directory = root / 'results' / profile
                directory.mkdir(parents=True)
                (directory / 'results.jsonl').write_text(json.dumps(item) + '\n')
            with patch('es_report.post_bulk') as post:
                summary = es_report.publish(root, '123', '1', 'a' * 40, 'schedule',
                                            'https://example/run', now=self.now)
            self.assertEqual(summary['index'], 'xtest_sailshmem_test_20261208')
            self.assertEqual(summary['documents'],
                             {'sailSHMEM_perf_icn': 1, 'sailSHMEM_shm_perf_rdma': 1})
            self.assertEqual(post.call_count, 2)
            self.assertTrue((root / 'es-upload-summary.json').is_file())
            self.assertEqual(summary['status']['sailSHMEM_shm_perf_rdma/FAILED'], 1)

    def test_cli_dry_run_uses_publish_argument_names(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            directory = root / 'results' / 'one'
            directory.mkdir(parents=True)
            (directory / 'results.jsonl').write_text(json.dumps(self.records[0]) + '\n')
            subprocess.run([
                sys.executable, es_report.__file__, '--root', str(root), '--run-id', '123',
                '--run-attempt', '1', '--source-sha', 'a' * 40, '--event', 'push',
                '--run-url', 'https://example/run', '--dry-run'], check=True, capture_output=True)
            summary = json.loads((root / 'es-upload-summary.json').read_text())
            self.assertEqual(summary['run_attempt'], '1')
            self.assertTrue(summary['dry_run'])


if __name__ == '__main__':
    unittest.main()
