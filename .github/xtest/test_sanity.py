# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
import contextlib
import io
import json
import os
import shutil
import tempfile
import time
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path
from unittest.mock import patch

from export_cases import TWO_NODE_IDS, portable
from fulltest_matrix import matrix
from run_cases import DATA, PLATFORMS, NASPublisher, allocated_devices, has_measurement, load_cases, run


class SanityTests(unittest.TestCase):
    def test_nas_paths_use_run_owned_root(self):
        root = DATA.parents[2]
        for name in ('source-sanity.yml', 'sailshmem-fulltest.yml'):
            text = (root / '.github/workflows' / name).read_text()
            run = '${{ github.run_id }}-${{ github.run_attempt }}'
            self.assertIn(f'/wl_nas/github/comm/{run}', text)
            self.assertNotIn('/wl_nas/github/comm/sailshmem', text)
            self.assertNotIn('- /wl_nas/github/comm:/wl_nas/github/comm:rw', text)
            worker = f'/wl_nas/github/comm/{run}:/mnt/wl_nas/github/comm/{run}:rw'
            self.assertEqual(text.count(worker), text.count('uses: t-head/ci-infra/cluster-run@main'))

    def test_fulltest_is_dispatched_by_for_test_artifact(self):
        root = DATA.parents[2]
        build = (root / '.github/workflows/build-packages.yml').read_text()
        fulltest = (root / '.github/workflows/sailshmem-fulltest.yml').read_text()
        self.assertIn('id: for-test-artifact', build)
        self.assertIn("workflow_id: 'sailshmem-fulltest.yml'", build)
        self.assertIn('build_artifact_id: artifactId', build)
        self.assertIn('source_branch: context.ref.replace', build)
        self.assertIn('artifact_source_sha: context.sha', build)
        self.assertNotIn('cron:', fulltest)
        self.assertNotIn('uses: ./.github/workflows/build-packages.yml', fulltest)
        self.assertIn('artifact-ids: ${{ inputs.build_artifact_id }}', fulltest)
        self.assertIn('uses: actions/download-artifact@v8', fulltest)
        self.assertIn('digest-mismatch: error', fulltest)
        self.assertIn('needs: [origin, prepare]', fulltest)
        self.assertIn('run_id: ${{ steps.origin.outputs.run_id }}', fulltest)
        self.assertEqual(fulltest.count('needs.origin.outputs.run_id'), 2)
        self.assertIn('run.head_branch !== sourceBranch', fulltest)
        self.assertIn('run.head_sha !== artifactSourceSha', fulltest)
        self.assertIn('const artifactSourceSha = process.env.ARTIFACT_SOURCE_SHA || context.sha;', fulltest)
        self.assertEqual(fulltest.count('ref: ${{ github.sha }}'), 3)
        self.assertNotIn('ref: ${{ needs.origin.outputs.source_sha }}', fulltest)
        self.assertIn('caseDataDigest(artifactSourceSha), caseDataDigest(context.sha)', fulltest)
        self.assertIn('github.rest.git.getTree({...context.repo', fulltest)
        self.assertIn('artifactCases !== dispatchedCases', fulltest)
        self.assertNotIn('/^[A-Za-z0-9._/-]+$/.test(sourceBranch', fulltest)
        self.assertIn('SOURCE_SHA: ${{ needs.origin.outputs.source_sha }}', fulltest)
        self.assertIn("path: contractPath, ref: run.head_sha", fulltest)
        self.assertIn("const contractPath = '.github/xtest/fulltest-contract.txt'", fulltest)
        self.assertIn('contract.version !== 1', fulltest)
        contract = json.loads((DATA.parent / 'fulltest-contract.txt').read_text())
        self.assertEqual(contract, {'version': 1})
        self.assertNotIn("--source-revision '${{ github.sha }}'", fulltest)
        self.assertNotIn("--build-artifact-id '${{ inputs.build_artifact_id }}'", fulltest)

    def test_fulltest_github_artifacts_only_results_jsonl(self):
        root = DATA.parents[2]
        fulltest = (root / '.github/workflows/sailshmem-fulltest.yml').read_text()
        self.assertIn('path: ${{ steps.results.outputs.directory }}/results.jsonl', fulltest)
        self.assertNotIn('es_report.py', fulltest)
        self.assertNotIn('  publish:', fulltest)
        self.assertIn('needs: [origin, prepare, bundle, stage-cache, hardware]', fulltest)
        runner = (root / '.github/ci/test.sh').read_text()
        self.assertIn('--publish-dir "$results" --publish-uid "$3" --publish-gid "$4"', runner)

    def test_checked_in_coverage(self):
        m890p = load_cases('m890p')
        oam = load_cases('oam810e_eic')
        native = [row for row in oam if row['profile'] == 'native']
        self.assertEqual((len(m890p), len(oam) - len(native), len(native)), (17, 17, 66))
        self.assertEqual([r['case_id'] for r in native], [f'aone-L{i}' for i in range(9, 75)])
        self.assertEqual(len({r['binary'] for r in native}), 20)
        for row in m890p + oam:
            src = DATA.parents[2] / 'perftest' / row['binary']
            self.assertTrue(src.with_suffix('.cu').exists() or src.with_suffix('.cpp').exists(), src)

    def test_two_node_perf_uses_native_device_selection_without_reducing_allocation(self):
        selected = matrix('all', '2')['include']
        perf_cards = {row['profile']: row['cards'] for row in selected if '-perf-2n' in row['profile']}
        self.assertEqual(perf_cards, {
            'm890p-icn-perf-2n': 8,
            'm890p-rdma-perf-2n': 8,
            'oam810e_eic-perf-2n': 16,
        })
        with tempfile.TemporaryDirectory() as temp, patch('run_cases.launch', return_value=0) as launch:
            out = Path(temp)
            hostfile = out / 'hosts'
            hostfile.write_text('a\nb\n')
            with contextlib.redirect_stdout(io.StringIO()):
                run(load_cases('m890p-func-2n')[:1], out, 'eth0', out,
                    {'HGGC_VISIBLE_DEVICES': '7'}, hostfile)
            self.assertTrue(any(arg.endswith('/rank-device.sh') for arg in launch.call_args.args[0]))
            for profile in ('m890p-icn-perf-2n', 'm890p-rdma-perf-2n', 'oam810e_eic-perf-2n'):
                with self.subTest(profile=profile):
                    launch.reset_mock()
                    with contextlib.redirect_stdout(io.StringIO()):
                        run(load_cases(profile)[:1], out, 'eth0', out,
                            {'HGGC_VISIBLE_DEVICES': '7'}, hostfile)
                    argv, env = launch.call_args.args[0], launch.call_args.args[1]
                    self.assertFalse(any(arg.endswith('/rank-device.sh') for arg in argv))
                    self.assertNotIn('HGGC_VISIBLE_DEVICES', env)

    def test_missing_and_duplicate_cases_fail(self):
        with tempfile.TemporaryDirectory() as temp:
            data = Path(temp)
            shutil.copy(DATA / 'suites.csv', data)
            path = data / 'm890p.csv'
            header, first, *_ = (DATA / path.name).read_text().splitlines()
            for contents in ([header], [header, first, first]):
                path.write_text('\n'.join(contents))
                with self.assertRaises(ValueError):
                    load_cases('m890p', data)

    def test_allocation_uses_physical_ids(self):
        self.assertEqual(allocated_devices(' 06, 7, 5, 4', 2), '6,7')
        self.assertEqual(allocated_devices('7, 5', 1), '7')
        for allocation in ('', 'all', '0', '0,00', '0,-1', '0,1,'):
            with self.subTest(allocation=allocation), self.assertRaises(ValueError):
                allocated_devices(allocation, 2)

    def test_two_node_transfer_matrix(self):
        transfers = {f'shmem_{op}_{metric}' for op in ('p', 'g', 'get', 'put') for metric in ('bw', 'latency')}
        self.assertEqual(set(TWO_NODE_IDS), {p + s for p in ('m890p', 'oam810e_eic')
                                             for s in ('-2n', '-ibrc-2n')})
        for platform, ids in TWO_NODE_IDS.items():
            cases = load_cases(platform)
            ibrc = platform.endswith('-ibrc-2n')
            transport = 'ibrc' if ibrc else 'ibgda'
            self.assertEqual({c['case_id'] for c in cases}, ids)
            self.assertCountEqual([Path(c['binary']).name for c in cases], transfers)
            self.assertTrue(all(c['plan'].endswith('_op_perf_plan_node2') for c in cases))
            for c in cases:
                self.assertIn(f'_{transport}_nprocs_2_npernodes_1_', c['name'])
                self.assertEqual('NVSHMEM_IB_ENABLE_IBGDA=1' in c['launcher'], not ibrc)

    def test_two_node_execution(self):
        def failed(argv, env, stream, timeout):
            self.assertIn(str(hostfile), argv)
            self.assertEqual(argv[argv.index('-npernode') + 1], '1')
            self.assertNotIn('HGGC_VISIBLE_DEVICES', argv)
            self.assertTrue(any(a.endswith('/rank-device.sh') for a in argv))
            self.assertIn('SAILSHMEM_DISABLE_P2P=1', argv)
            self.assertIn(f'SAILSHMEM_IB_ENABLE_IBGDA={enable}', argv)
            self.assertIn(f'SAILSHMEM_REMOTE_TRANSPORT={remote}', argv)
            return 124
        for profile, enable, remote in [('m890p-2n', 1, 'none'), ('oam810e_eic-ibrc-2n', 0, 'ibrc')]:
            cases = load_cases(profile)
            with tempfile.TemporaryDirectory() as temp, patch('run_cases.launch', side_effect=failed) as launch:
                out = Path(temp)
                hostfile = out / 'hosts'
                hostfile.write_text('a\na\n')
                with self.assertRaises(ValueError):
                    run(cases, out, 'eth0', out, {}, hostfile)
                hostfile.write_text('a\nb\n')
                with contextlib.redirect_stdout(io.StringIO()):
                    self.assertEqual(run(cases, out, 'eth0', out, {}, hostfile), 1)
                launch.assert_called_once()
                self.assertEqual(ET.parse(out / 'junit.xml').getroot().get('skipped'), str(len(cases) - 1))

    def test_fulltest_two_node_never_skips_after_failure(self):
        cases = load_cases('m890p-rdma-perf-2n')
        self.assertEqual({c['transport'] for c in cases}, {'ibgda', 'ibrc'})
        for case in cases:
            self.assertEqual('NVSHMEM_IB_ENABLE_IBGDA=1' in case['launcher'], case['transport'] == 'ibgda')
        with tempfile.TemporaryDirectory() as temp, patch('run_cases.launch', return_value=124) as launch:
            out = Path(temp)
            hostfile = out / 'hosts'
            hostfile.write_text('a\nb\n')
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(run(cases[:2], out, 'eth0', out, {}, hostfile,
                                     continue_after_failure=True), 1)
            self.assertEqual(launch.call_count, 2)
            root = ET.parse(out / 'junit.xml').getroot()
            self.assertEqual((root.get('failures'), root.get('skipped')), ('2', '0'))

    def test_export_only_rebinds_deployment_values(self):
        mpi = ('mpirun --mca btl_tcp_if_include bond1 -x PATH=$PATH --host localhost '
               '-n 2 -npernode 2 shmem_get_bw -e 256M --dir read')
        launcher, binary, args, ranks, per_node = portable(mpi)
        self.assertIn('btl_tcp_if_include {mpi_interface} -x PATH', launcher)
        self.assertEqual((binary, args), ('device/pt-to-pt/shmem_get_bw', '-e 256M --dir read'))
        self.assertEqual((ranks, per_node), (2, 2))

    def test_use_bulk_cases_are_excluded_from_every_ci_profile(self):
        for platform in PLATFORMS:
            for case in load_cases(platform):
                self.assertNotIn('--use_bulk', case['args'])
                self.assertNotIn('use_bulk', case['name'])

    def test_fulltest_manifest_preserves_functional_rank_layouts(self):
        expected = {
            'm890p-func-1n': (154, 'sailSHMEM_shm_func'),
            'm890p-func-2n': (301, 'sailSHMEM_shm_func'),
            'm890p-icn-perf-1n': (17, 'sailSHMEM_perf_icn'),
            'm890p-icn-perf-2n': (16, 'sailSHMEM_perf_icn'),
            'm890p-rdma-perf-1n': (17, 'sailSHMEM_shm_perf_rdma'),
            'm890p-rdma-perf-2n': (29, 'sailSHMEM_shm_perf_rdma'),
            'oam810e_eic-func-1n': (171, 'sailSHMEM_eic_func'),
            'oam810e_eic-func-2n': (335, 'sailSHMEM_eic_func'),
            'oam810e_eic-perf-1n': (17, 'sailSHMEM_eic_perf_rdma'),
            'oam810e_eic-perf-2n': (29, 'sailSHMEM_eic_perf_rdma'),
        }
        for profile, (count, report_suite) in expected.items():
            cases = load_cases(profile)
            self.assertEqual(len(cases), count)
            self.assertEqual({c['report_suite'] for c in cases}, {report_suite})
            if profile.endswith('-1n'):
                self.assertTrue(all(c['ranks'] == c['ranks_per_node'] for c in cases))
            else:
                self.assertTrue(all(int(c['ranks']) == 2 * int(c['ranks_per_node']) for c in cases))
        self.assertEqual({int(c['ranks']) for c in load_cases('m890p-func-2n')}, {2, 4, 8, 16})
        self.assertEqual({int(c['ranks']) for c in load_cases('oam810e_eic-func-2n')}, {2, 4, 8, 16, 32})
        self.assertEqual({c['transport'] for c in load_cases('m890p-icn-perf-2n')}, {'icn'})
        selected = matrix()['include']
        self.assertEqual(sum(row['cases'] for row in selected), 1086)
        self.assertEqual(sum(row['cases'] for row in selected if row['platform'] == 'm890p'), 534)
        self.assertEqual(sum(row['cases'] for row in selected if row['platform'] == 'oam810e_eic'), 552)
        self.assertEqual(len(matrix('m890p', '1')['include']), 3)
        self.assertEqual(len(matrix('oam810e_eic', '2')['include']), 2)
        with self.assertRaises(ValueError):
            matrix(nodes='3')

    def test_nonfinite_and_empty_output_fail(self):
        for value in ('nan', 'inf', '0', '-1', 'unknown'):
            self.assertFalse(has_measurement([f'&&&& PERF bw___None___size__4___BW {value} +GB/sec']))
        self.assertFalse(has_measurement(['PASSED']))
        self.assertTrue(has_measurement([
            '&&&& PERF Stream_Latency___with _on_stream___size__4___latency 3.584000 -us']))

    def test_execution_status_logs_and_junit(self):
        cases = load_cases('m890p')[:4]
        outcomes = iter([(0, '&&&& PERF bw___None___size__4___BW 1.5 +GB/sec'),
                         (0, 'no measurement'), (124, 'timed out'), (3, 'MPI failure')])

        def launch(argv, env, stdout, timeout):
            self.assertEqual((argv[0], timeout), ('mpirun', 60))
            self.assertIn('eth1', argv)
            self.assertIn('HGGC_VISIBLE_DEVICES', argv)
            rc, text = next(outcomes)
            stdout.write(text + '\n')
            return rc

        with tempfile.TemporaryDirectory() as temp, patch('run_cases.launch', side_effect=launch):
            out = Path(temp)
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(run(cases, Path('/build/perftest'), 'eth1', out, {}), 1)
            self.assertEqual(len(list(out.glob('*.log'))), 4)
            root = ET.parse(out / 'junit.xml').getroot()
            self.assertEqual((root.get('tests'), root.get('failures')), ('4', '3'))

    def test_fulltest_stdout_stderr_files_and_performance_source(self):
        cases = load_cases('m890p')[:1]
        def launch(argv, env, stdout, timeout, stderr):
            stdout.write('&&&& PERF shmem_atomic_bw___None___size__4___bw 1.5 +GB/sec\n')
            stderr.write('worker stderr\n')
            return 0
        with tempfile.TemporaryDirectory() as temp, patch('run_cases.launch', side_effect=launch):
            out = Path(temp)
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(run(cases, Path('/build/perftest'), 'eth0', out, {}, split_output=True), 0)
            key = cases[0]['case_id']
            self.assertIn('&&&& PERF', (out / f'{key}.out').read_text())
            self.assertEqual((out / f'{key}.err').read_text(), 'worker stderr\n')
            record = json.loads((out / 'results.jsonl').read_text().splitlines()[0])
            self.assertEqual((record['stdout'], record['stderr']), (f'{key}.out', f'{key}.err'))
            self.assertEqual(record['measurements'][0]['value'], 1.5)

    def test_fulltest_publishes_each_case_before_starting_the_next(self):
        cases = load_cases('m890p')[:2]

        def launch(argv, env, stdout, timeout, stderr):
            stdout.write('&&&& PERF shmem_atomic_bw___None___size__4___bw 1.5 +GB/sec\n')
            stderr.write('worker stderr\n')
            return 0

        with tempfile.TemporaryDirectory() as temp, patch('run_cases.launch', side_effect=launch):
            root = Path(temp)
            local, nas = root / 'local', root / 'nas'
            local.mkdir(), nas.mkdir()
            publisher = NASPublisher(local, nas, os.getuid(), os.getgid())
            original = publisher.publish_case
            published_counts = []

            def publish_case(case_id, split_output):
                time.sleep(0.05)
                original(case_id, split_output)
                rows = [json.loads(line) for line in (nas / 'results.jsonl').read_text().splitlines()]
                published_counts.append(len(rows))
                for row in rows:
                    self.assertTrue((nas / row['log']).is_file())
                    self.assertTrue((nas / row['stdout']).is_file())
                    self.assertTrue((nas / row['stderr']).is_file())

            publisher.publish_case = publish_case
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(run(cases, Path('/build/perftest'), 'eth0', local, {},
                                     split_output=True, publisher=publisher), 0)
            self.assertEqual(published_counts, [1, 2])
            self.assertEqual((nas / 'results.jsonl').read_bytes(), (local / 'results.jsonl').read_bytes())
            self.assertEqual((nas / 'junit.xml').read_bytes(), (local / 'junit.xml').read_bytes())
            records = [json.loads(line) for line in (local / 'results.jsonl').read_text().splitlines()]
            testcases = ET.parse(local / 'junit.xml').findall('.//testcase')
            for record, testcase in zip(records, testcases):
                self.assertAlmostEqual(record['duration_seconds'], float(testcase.get('time')), delta=0.02)
            self.assertFalse([p for p in nas.iterdir() if p.name.startswith('.')])

    def test_nas_publication_rejects_a_symlink_destination(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            local, nas, alias = root / 'local', root / 'nas', root / 'alias'
            local.mkdir(), nas.mkdir()
            alias.symlink_to(nas, target_is_directory=True)
            with self.assertRaisesRegex(ValueError, 'invalid NAS publication directory'):
                NASPublisher(local, alias)

    def test_nas_publication_failure_preserves_the_previous_snapshot(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            local, nas = root / 'local', root / 'nas'
            local.mkdir(), nas.mkdir()
            (local / 'results.jsonl').write_text('new snapshot\n')
            (nas / 'results.jsonl').write_text('previous snapshot\n')
            publisher = NASPublisher(local, nas)

            def fail_copy(reader, writer):
                writer.write(b'partial')
                raise OSError('injected NAS failure')

            with patch('run_cases.shutil.copyfileobj', side_effect=fail_copy), self.assertRaises(OSError):
                publisher.publish_results()
            self.assertEqual((nas / 'results.jsonl').read_text(), 'previous snapshot\n')
            self.assertFalse([p for p in nas.iterdir() if p.name.startswith('.')])

    def test_real_subprocess_success_and_timeout(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            mpi = root / 'mpirun'
            mpi.write_text('#!/bin/sh\nif [ "$STALL" = 1 ]; then exec sleep 30; fi\n'
                           'echo "&&&& PERF test___none___size__4___BW 1.0 +GB/s"\n')
            mpi.chmod(0o755)
            env = dict(os.environ, PATH=f'{root}:{os.environ["PATH"]}')
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(run(load_cases('oam810e_eic')[:1], root, 'eth0', root, env), 0)
                case = dict(load_cases('m890p')[0], timeout='1')
                self.assertEqual(run([case], root, 'eth0', root, dict(env, STALL='1')), 1)
            failure = ET.parse(root / 'junit.xml').find('.//failure')
            self.assertEqual(failure.get('message'), 'command returned 124')


if __name__ == '__main__':
    unittest.main()
