# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
import json
import os
from pathlib import Path
import stat
import tempfile
import unittest
from unittest.mock import patch

from incremental_selection import (build_selection, encoded_selection, main, selection_sha256,
                                   stage_selection, write_selection)

HEAD = 'f48a56ebdcd32c24f77ac6d59d6d585f0e6f54fc'


class IncrementalSelectionTests(unittest.TestCase):
    def test_full_selection_is_deterministic_and_complete(self):
        first = build_selection(source_revision=HEAD, build_artifact_id='16762124515')
        second = build_selection(source_revision=HEAD, build_artifact_id='16762124515')
        self.assertEqual(encoded_selection(first), encoded_selection(second))
        self.assertEqual(first['case_count'], 1086)
        self.assertEqual(len(first['profiles']), 10)
        self.assertEqual(sum(len(p['cases']) for p in first['profiles']), 1086)
        self.assertEqual({p['profile'] for p in first['profiles']},
                         {p['profile'] for p in first['profiles'] if p['cases']})
        self.assertEqual(selection_sha256(encoded_selection(first)), selection_sha256(encoded_selection(second)))

    def test_filters_define_the_real_expected_subset(self):
        selected = build_selection('m890p', '1', source_revision=HEAD, build_artifact_id='1')
        self.assertEqual([p['profile'] for p in selected['profiles']],
                         ['m890p-func-1n', 'm890p-icn-perf-1n', 'm890p-rdma-perf-1n'])
        self.assertEqual(selected['case_count'], 188)
        self.assertTrue(all(p['nodes'] == 1 and p['platform'] == 'm890p' for p in selected['profiles']))
        self.assertTrue(all(c['ranks'] == c['ranks_per_node'] for p in selected['profiles'] for c in p['cases']))

    def test_stage_is_atomic_content_addressed_and_idempotent(self):
        selected = build_selection('m890p', '1', source_revision=HEAD, build_artifact_id='1')
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp) / 'cache' / 'case-groups'
            previous = os.umask(0o077)
            try:
                digest = stage_selection(root, selected)
            finally:
                os.umask(previous)
            self.assertEqual(stage_selection(root, selected), digest)
            self.assertEqual(json.loads((root / digest / 'selection.json').read_text()), selected)
            self.assertEqual([p.name for p in root.iterdir()], [digest])
            for directory in (root.parent, root, root / digest):
                self.assertEqual(stat.S_IMODE(directory.stat().st_mode), 0o755)
            member = root / digest / 'selection.json'
            self.assertEqual(stat.S_IMODE(member.stat().st_mode), 0o644)
            self.assertEqual(write_selection(root.parent / 'other', selected), digest)
            (root / digest).chmod(0o700)
            member.chmod(0o600)
            self.assertEqual(stage_selection(root, selected), digest)
            self.assertEqual(stat.S_IMODE((root / digest).stat().st_mode), 0o755)
            self.assertEqual(stat.S_IMODE(member.stat().st_mode), 0o644)
            member.write_text('{}\n')
            with self.assertRaises(ValueError):
                stage_selection(root, selected)

    def test_identity_and_digest_mismatch_are_rejected(self):
        with self.assertRaises(ValueError):
            build_selection(source_revision='x' * 40, build_artifact_id='1')
        with tempfile.TemporaryDirectory() as temp:
            selected = build_selection('m890p', '1', source_revision=HEAD, build_artifact_id='1')
            with self.assertRaises(ValueError):
                write_selection(Path(temp), selected)
                (Path(temp) / 'selection.json').write_text('{}\n')
                write_selection(Path(temp), selected)

    def test_expected_digest_is_checked_before_publication(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp) / 'cache' / 'case-groups'
            argv = ['incremental_selection.py', '--platform', 'm890p', '--nodes', '1',
                    '--source-revision', HEAD, '--build-artifact-id', '1',
                    '--expected-sha256', '0' * 64, '--stage-root', str(root)]
            with patch('sys.argv', argv), self.assertRaises(ValueError):
                main()
            self.assertFalse(root.exists())

    def test_write_failure_cleans_the_staging_directory(self):
        selected = build_selection('m890p', '1', source_revision=HEAD, build_artifact_id='1')
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp) / 'cache' / 'case-groups'
            root.mkdir(parents=True)
            with patch.object(Path, 'write_bytes', side_effect=OSError('injected write failure')):
                with self.assertRaises(OSError):
                    stage_selection(root, selected)
            self.assertEqual(list(root.iterdir()), [])


if __name__ == '__main__':
    unittest.main()
