# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
import hashlib
import os
import subprocess
import sys
import tarfile
import tempfile
import unittest
from datetime import datetime, timezone, timedelta
from pathlib import Path

from matrix import matrix, upload_metadata


def fixture(src):
    for path in ('envsetup.sh', 'LICENSE', 'License.txt', 'NOTICE', 'build/src/include/nvshmem.h',
                 'build/src/lib/libsailshmem_host.so.1', 'build/src/lib/libsailshmem_device.a',
                 'build/src/lib/sailshmem_bootstrap_mpi.so', 'build/src/bin/sailshmem-info',
                 'build/perftest/device/pt-to-pt/shmem_put_bw', 'build/examples/nested/example',
                 'build/examples/CMakeFiles/garbage', 'build/test/host/smoke', 'perftest/perftestRunner.py'):
        f = src / path
        f.parent.mkdir(parents=True, exist_ok=True)
        f.write_text('fixture')
        f.chmod(0o755)
    (src / 'build/src/lib/libsailshmem_host.so').symlink_to('libsailshmem_host.so.1')


class NativePackageTests(unittest.TestCase):
    def test_cmake_python_uses_existing_cmake_option_environment(self):
        build = Path(__file__).resolve().parents[2] / 'build.sh'
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / 'cmake').write_text('#!/bin/sh\nmkdir -p build\nprintf "%s\\n" "$@" > cmake-argv\n')
            (root / 'make').write_text('#!/bin/sh\nexit 0\n')
            for name in ('make', 'cmake'):
                (root / name).chmod(0o755)
            python = root / 'chosen-python3'
            python.symlink_to(sys.executable)
            env = dict(os.environ, PATH=f'{root}:{os.environ["PATH"]}')
            env.pop('cmake_option', None)
            for explicit in (False, True):
                if explicit:
                    env['cmake_option'] = f'-DPython3_EXECUTABLE:FILEPATH={python}'
                subprocess.run(['bash', str(build)], cwd=root, env=env, check=True, stdout=subprocess.PIPE)
                args = (root / 'cmake-argv').read_text().splitlines()
                self.assertEqual([a for a in args if a.startswith('-DPython3_EXECUTABLE')],
                                 [f'-DPython3_EXECUTABLE:FILEPATH={python}'] if explicit else [])

    def test_make_limit_wrapper_only_replaces_bare_j(self):
        script = Path(__file__).with_name('make-limit.sh')
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            real = root / 'real-make'
            real.write_text('#!/bin/sh\n: > "$MAKE_ARGS"\nif [ "$#" -gt 0 ]; then printf "%s\\n" "$@" > "$MAKE_ARGS"; fi\n')
            real.chmod(0o755)
            for args, expected in ((['-j'], ['-j4']), (['-j2'], ['-j2']), ([], [])):
                env = dict(os.environ, REAL_MAKE=str(real), MAKE_ARGS=str(root / 'args'),
                           CMAKE_BUILD_PARALLEL_LEVEL='4')
                subprocess.run(['bash', str(script), *args], env=env, check=True)
                self.assertEqual((root / 'args').read_text().splitlines(), expected)

    def test_el7_hgcc_wrapper_preserves_arguments_and_adds_library_path(self):
        script = Path(__file__).with_name('hgcc-el7.sh')
        with tempfile.TemporaryDirectory() as tmp:
            sdk = Path(tmp)
            (sdk / 'bin').mkdir()
            real = sdk / 'bin/hgcc'
            real.write_text('#!/bin/sh\nprintf "%s\\n" "$@" > "$HGCC_ARGS"\n')
            real.chmod(0o755)
            env = dict(os.environ, PPU_SDK=str(sdk), HGCC_ARGS=str(sdk / 'args'))
            subprocess.run(['bash', str(script), 'object.o', '-o', 'program'], env=env, check=True)
            self.assertEqual((sdk / 'args').read_text().splitlines(),
                             ['-L/opt/ci-lib', 'object.o', '-o', 'program'])

    def test_el7_cxx_wrapper_preserves_arguments_and_adds_library_path(self):
        script = Path(__file__).with_name('cxx-el7.sh')
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            real = root / 'real-cxx'
            real.write_text('#!/bin/sh\nprintf "%s\\n" "$@" > "$CXX_ARGS"\n')
            real.chmod(0o755)
            env = dict(os.environ, REAL_CXX=str(real), CXX_ARGS=str(root / 'args'))
            subprocess.run(['bash', str(script), 'object.o', '-o', 'program'], env=env, check=True)
            self.assertEqual((root / 'args').read_text().splitlines(),
                             ['-L/opt/ci-lib', 'object.o', '-o', 'program'])

    def test_all_native_combinations(self):
        targets = {'ubuntu2004', 'ubuntu2204', 'ubuntu2404', 'alios7u2', 'alios8u2', 'afa3', 'afa4'}
        rows = matrix()['include']
        self.assertEqual({r['name'] for r in rows},
                         {f'sailSHMEM_hggcrt{v}_{os_name}' for os_name in targets for v in ('12', '13')})
        for r in rows:
            self.assertEqual(matrix(r['os'], r['hggcrt'])['include'], [r])
            self.assertIn(f'hggcrt{int(r["hggcrt"])-10}_{r["os"]}-', r['sdk'])
        self.assertEqual([(r['name'], r['for_test']) for r in rows if r['for_test']],
                         [('sailSHMEM_hggcrt13_ubuntu2404', 'sailSHMEM_hggcrt13_ubuntu2404_for_test')])
        with self.assertRaises(ValueError):
            matrix('unsupported')

    def test_native_archive_contract(self):
        with tempfile.TemporaryDirectory() as tmp:
            src, out = Path(tmp) / 'source', Path(tmp) / 'out'
            fixture(src)
            name = 'sailSHMEM_hggcrt12_afa3'
            command = ['bash', str(Path(__file__).with_name('pack.sh')), str(src), str(out), name, 'abc']
            env = dict(os.environ, SDK_NAME='sdk-fixture', HPN_NAME='hpn-fixture')
            subprocess.run(command, env=env, check=True)
            archive = out / (name + '.tar.gz')
            self.assertEqual({p.name for p in out.iterdir()}, {archive.name, archive.name + '.sha256'})
            self.assertIn(hashlib.sha256(archive.read_bytes()).hexdigest(), (out / (archive.name + '.sha256')).read_text())
            with tarfile.open(archive) as tar:
                self.assertTrue(all(p == 'sailSHMEM' or p.startswith('sailSHMEM/') for p in tar.getnames()))
                self.assertNotIn('sailSHMEM/bin/examples/garbage', tar.getnames())
                self.assertIn('sailSHMEM/bin/examples/example', tar.getnames())
                self.assertTrue(tar.getmember('sailSHMEM/lib/libsailshmem_host.so').issym())
                self.assertIn(b'source=abc', tar.extractfile('sailSHMEM/BUILD-INFO').read())
            (src / 'build/src/include/nvshmem.h').unlink()
            self.assertNotEqual(subprocess.run(command, env=env).returncode, 0)

    def test_transfer_back_metadata(self):
        now = datetime(2026, 12, 10, 14, 30, tzinfo=timezone(timedelta(hours=8)))
        metadata = upload_metadata(ref_name='ci/test', source_sha='abcdef1234567890', now=now)
        rows = metadata['upload_matrix']['include']
        self.assertEqual(len(rows), 15)
        self.assertEqual({r['package'] for r in rows}, {'sailSHMEM'})
        self.assertEqual(metadata['ref_slug'], 'ci_test')
        self.assertEqual(metadata['upload_stamp'], '202612101430')
        self.assertEqual(sum(r['edition'] == 'test' for r in rows), 1)
        test = next(r for r in rows if r['edition'] == 'test')
        self.assertEqual(test['artifact'], 'sailSHMEM_hggcrt13_ubuntu2404_for_test')
        self.assertIn('sailSHMEM-ci_test-abcdef1@sail-2.2.1-184ee6', test['extra_info'])
        scheduled = upload_metadata('ubuntu2404', '13', event_name='schedule', now=now)
        self.assertEqual(scheduled['upload_stamp'], '202612101900')

    def test_sdk_free_for_test_archive(self):
        with tempfile.TemporaryDirectory() as tmp:
            src, out, unpacked = (Path(tmp) / s for s in ('src', 'out', 'unpacked'))
            fixture(src)
            subprocess.run(['git', 'init', '-q', str(src)], check=True)
            subprocess.run(['git', '-C', str(src), 'add', 'perftest', 'envsetup.sh'], check=True)
            subprocess.run(['git', '-C', str(src), '-c', 'user.name=test', '-c', 'user.email=test@example.org',
                            '-c', 'commit.gpgsign=false', 'commit', '-qm', 'fixture'], check=True)
            sha = subprocess.check_output(['git', '-C', str(src), 'rev-parse', 'HEAD'], text=True).strip()
            (src / 'perftest/perftestRunner.py').write_text('dirty working tree')
            (src / 'PPU_SDK').mkdir()
            (src / 'PPU_SDK/sdk.run').write_text('installer')
            name = 'sailSHMEM_hggcrt13_ubuntu2404'
            bundle = name + '_for_test'
            env = dict(os.environ, SDK_NAME='sdk-fixture', HPN_NAME='hpn-fixture', FOR_TEST_NAME=bundle)
            subprocess.run(['bash', str(Path(__file__).with_name('pack.sh')), str(src), str(out), name, sha],
                           env=env, check=True)
            self.assertEqual({p.name for p in out.iterdir()},
                             {n + s for n in (name, bundle) for s in ('.tar.gz', '.tar.gz.sha256')})
            archive = out / (bundle + '.tar.gz')
            self.assertIn(hashlib.sha256(archive.read_bytes()).hexdigest(), (out / (archive.name + '.sha256')).read_text())
            with tarfile.open(archive) as tar:
                names = [Path(s) for s in tar.getnames()]
                self.assertEqual({p.parts[0] for p in names}, {'sailSHMEM', 'sailSHMEM_build'})
                self.assertFalse(any({'PPU_SDK', '.git', 'CMakeFiles', 'nvshmem-wrapper'} & set(p.parts)
                                     or p.suffix == '.run' for p in names))
            unpacked.mkdir()
            subprocess.run(['tar', '-xzf', str(archive), '-C', str(unpacked)], check=True)
            self.assertEqual((unpacked / 'sailSHMEM/perftest/perftestRunner.py').read_text(), 'fixture')
            for f in ('src/lib/libsailshmem_host.so', 'perftest/device/pt-to-pt/shmem_put_bw',
                      'examples/nested/example', 'test/host/smoke'):
                self.assertEqual((unpacked / 'sailSHMEM/build' / f).read_text(), 'fixture')
            self.assertIn(sha, (unpacked / 'sailSHMEM_build/BUILD-INFO').read_text())
