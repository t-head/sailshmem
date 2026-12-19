# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
"""Run reviewed MPI commands without xtest or a private checkout."""

import argparse
import contextlib
import csv
import hashlib
import json
import math
import os
import re
import shlex
import shutil
import signal
import subprocess
import tempfile
import time
import xml.etree.ElementTree as ET
from pathlib import Path, PurePosixPath

DATA = Path(__file__).resolve().with_name('minimal-csv')
PLATFORMS = {'m890p': ('m890p',), 'oam810e_eic': ('native', 'oam810e_eic')}
PLATFORMS.update({key + suffix: (key + suffix,) for key in tuple(PLATFORMS) for suffix in ('-2n', '-ibrc-2n')})
PLATFORMS.update({name: (name,) for name in (
    'm890p-func-1n', 'm890p-func-2n', 'm890p-icn-perf-1n', 'm890p-icn-perf-2n',
    'm890p-rdma-perf-1n', 'm890p-rdma-perf-2n', 'oam810e_eic-func-1n',
    'oam810e_eic-func-2n', 'oam810e_eic-perf-1n', 'oam810e_eic-perf-2n')})


def derived_case_id(case_path):
    """Reproduce xtest's path-based identity without storing derived hash literals."""
    path = PurePosixPath(case_path)
    relative = None
    for root in (PurePosixPath('v2/test/cases'), PurePosixPath('test/cases')):
        if path.is_relative_to(root):
            relative = path.relative_to(root)
            break
    if relative is None:
        return ''
    if relative.suffix != '.py' or not relative.stem or not relative.parent.parts:
        raise ValueError(f'invalid xtest case path: {case_path}')
    # MD5 is xtest's established identity algorithm, not a security primitive.
    digest = hashlib.md5(relative.stem.encode('utf-8')).hexdigest()[:16]
    return '-'.join(relative.parent.parts) + '-' + digest


def load_cases(platform, data=DATA):
    with (data / 'suites.csv').open(newline='') as stream:
        suites = list(csv.DictReader(stream))
    cases = []
    ids = set()
    for profile in PLATFORMS[platform]:
        with (data / f'{profile}.csv').open(newline='') as stream:
            rows = list(csv.DictReader(stream))
        if not rows:
            raise ValueError(f'empty suite: {profile}')
        for row in rows:
            matches = [s for s in suites if s['profile'] == row['suite_profile']]
            if len(matches) != 1:
                raise ValueError(f'invalid suite profile: {row["suite_profile"]}')
            suite = matches[0]
            launcher = shlex.split(suite['launcher'])
            if (launcher[0] != 'mpirun' or any(a in launcher for a in ('--host', '--hostfile'))
                    or launcher.count('{mpi_interface}') != 1 or not 0 < int(suite['timeout']) <= 7200):
                raise ValueError(f'invalid launcher/timeout for {suite["profile"]}')
            derived = derived_case_id(row['case_path'])
            if row['case_id'] and derived and row['case_id'] != derived:
                raise ValueError(f'inconsistent case ID: {row}')
            row['case_id'] = row['case_id'] or derived
            key = row['case_id']
            ranks, per_node = int(row['ranks']), int(row['ranks_per_node'])
            nodes = 2 if profile.endswith('-2n') else 1
            if (key in ids or not re.fullmatch(r'[\w-]+', key) or not row['name']
                    or not re.fullmatch(r'(device|host)/(pt-to-pt|coll|init)/\w+', row['binary'])
                    or per_node < 1 or ranks != per_node * nodes
                    or row['transport'] not in ('native', 'icn', 'rdma', 'eic', 'ibgda', 'ibrc')):
                raise ValueError(f'invalid case: {row}')
            ids.add(key)
            cases.append({**suite, **row})
    return cases


def allocated_devices(devices, count):
    # Privileged workers can see the entire host. Never assume physical cards 0,1.
    parts = [s.strip() for s in devices.split(',')]
    if count < 1 or len(parts) < count or any(not re.fullmatch('[0-9]+', s) for s in parts):
        raise ValueError(f'expected at least {count} numeric PPUs in NVIDIA_VISIBLE_DEVICES')
    ids = list(map(int, parts))
    if len(ids) != len(set(ids)):
        raise ValueError('duplicate PPU in allocation')
    return ','.join(map(str, ids[:count]))


def has_measurement(log):
    return any(m['value'] > 0 for m in measurements(log))


class NASPublisher:
    """Atomically publish completed Case evidence before its JSONL row."""

    def __init__(self, source, destination, uid=None, gid=None):
        self.source = Path(source).resolve()
        destination = Path(destination)
        if destination.is_symlink():
            raise ValueError('invalid NAS publication directory')
        self.destination = destination.resolve()
        if self.source == self.destination or not self.destination.is_dir():
            raise ValueError('invalid NAS publication directory')
        if (uid is None) != (gid is None) or uid is not None and (uid < 0 or gid < 0):
            raise ValueError('NAS publication requires a valid uid/gid pair')
        self.uid, self.gid = uid, gid

    def _publish(self, name):
        source, destination = self.source / name, self.destination / name
        descriptor, temporary_name = tempfile.mkstemp(prefix='.' + name + '.', dir=self.destination)
        temporary = Path(temporary_name)
        try:
            with os.fdopen(descriptor, 'wb') as writer, source.open('rb') as reader:
                shutil.copyfileobj(reader, writer)
                writer.flush()
                os.fsync(writer.fileno())
            temporary.chmod(0o644)
            if self.uid is not None:
                os.chown(temporary, self.uid, self.gid)
            temporary.replace(destination)
        finally:
            temporary.unlink(missing_ok=True)

    def publish_case(self, case_id, split_output):
        names = [case_id + '.log']
        if split_output:
            names.extend((case_id + '.out', case_id + '.err'))
        for name in names:
            self._publish(name)
        # The result row becomes visible only after every referenced log exists.
        self.publish_results()

    def publish_results(self):
        self._publish('results.jsonl')

    def publish_junit(self):
        self._publish('junit.xml')


def measurements(log):
    result = []
    for line in log:
        match = re.match(r'&&&& PERF (\S+)___(.+?)___size__(\S+)___(\S+)\s+(\S+)(?:\s+(\S+))?', line)
        if not match:
            continue
        try:
            value = float(match.group(5))
        except ValueError:
            continue
        if math.isfinite(value):
            result.append(dict(model=match.group(1), scope=match.group(2), size=match.group(3),
                               metric=match.group(4), value=value, unit=match.group(6) or ''))
    return result


def launch(command, env, stream, timeout, error_stream=None):
    # Signal the whole local MPI process group, not only its launcher. Always
    # report a timeout even if the launcher exits cleanly on SIGTERM.
    with subprocess.Popen(command, env=env, stdout=stream,
                          stderr=subprocess.STDOUT if error_stream is None else error_stream,
                          start_new_session=True) as process:
        try:
            return process.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            with contextlib.suppress(ProcessLookupError):
                os.killpg(process.pid, signal.SIGTERM)
            with contextlib.suppress(subprocess.TimeoutExpired):
                process.wait(timeout=5)
            with contextlib.suppress(ProcessLookupError):
                os.killpg(process.pid, signal.SIGKILL)
            return 124


def run(cases, binary_dir, interface, output, env, hostfile=None, continue_after_failure=False,
        split_output=False, publisher=None):
    if hostfile is not None:
        hosts = [line.split()[0] for line in hostfile.read_text().splitlines() if line.strip()]
        if len(hosts) != 2 or len(set(hosts)) != 2:
            raise ValueError('two-node sanity requires two distinct workers')
    output.mkdir(parents=True, exist_ok=True)
    report = ET.Element('testsuite', name='sailSHMEM sanity', tests=str(len(cases)))
    failures = 0
    with (output / 'results.jsonl').open('w') as results:
          for case in cases:
            key = case['case_id']
            base = {k: case[k] for k in ('case_id', 'name', 'plan', 'suite', 'report_suite', 'case_path',
                                         'profile', 'ranks', 'ranks_per_node', 'transport')}
            base['nodes'] = 2 if hostfile else 1
            if hostfile and failures and not continue_after_failure:
                item = ET.SubElement(report, 'testcase', classname=case['suite'], name=f"{key}: {case['name']}")
                ET.SubElement(item, 'skipped', message='previous distributed case failed')
                results.write(json.dumps({**base, 'status': 'SKIPPED', 'return_code': None,
                                          'error': 'previous distributed case failed', 'measurements': []}) + '\n')
                results.flush()
                if publisher is not None:
                    publisher.publish_results()
                continue
            launcher = [interface if a == '{mpi_interface}' else str(hostfile) if a == '{hostfile}' else a
                        for a in shlex.split(case['launcher'])]
            placement = (['--hostfile', str(hostfile)] if hostfile else ['--host', 'localhost'])
            placement += ['-n', case['ranks'], '-npernode', case['ranks_per_node']]
            rank_prefix = (['bash', str(Path(__file__).resolve().with_name('rank-device.sh'))]
                           if hostfile else [])
            if hostfile and case['transport'] in ('ibgda', 'ibrc'):
                # Pin the benchmark data path on both ranks. In IBGDA mode 'none'
                # disables the host-driven transport, not the separate IBGDA plugin.
                ibrc = case['transport'] == 'ibrc'
                exports = ['-x', 'SAILSHMEM_DISABLE_P2P=1',
                           '-x', f'SAILSHMEM_REMOTE_TRANSPORT={"ibrc" if ibrc else "none"}',
                           '-x', f'SAILSHMEM_IB_ENABLE_IBGDA={0 if ibrc else 1}']
            elif hostfile:
                exports = []
            else:
                exports = ['-x', 'HGGC_VISIBLE_DEVICES']
            command = [*launcher, *placement, *exports, '-x', 'NVSHMEM_MACHINE_READABLE_OUTPUT',
                       '-x', 'SAILSHMEM_BOOTSTRAP=MPI',
                       *rank_prefix, str(binary_dir / case['binary']), *shlex.split(case['args'])]
            print(f'{key}: {shlex.join(command)}', flush=True)
            log = output / f'{key}.log'
            stdout_path = output / f'{key}.out'
            stderr_path = output / f'{key}.err'
            start = time.monotonic()
            with log.open('w') as stream:
                print(shlex.join(command), file=stream, flush=True)
                if split_output:
                    with stdout_path.open('w') as stdout, stderr_path.open('w') as stderr:
                        print(shlex.join(command), file=stdout, flush=True)
                        rc = launch(command, env, stdout, int(case['timeout']), stderr)
                    with stdout_path.open(errors='replace') as source:
                        stream.write(source.read())
                    with stderr_path.open(errors='replace') as source:
                        stream.write(source.read())
                else:
                    rc = launch(command, env, stream, int(case['timeout']))
            error = f'command returned {rc}' if rc else ''
            with (stdout_path if split_output else log).open(errors='replace') as stream:
                samples = measurements(stream)
            if not error and not any(m['value'] > 0 for m in samples):
                error = 'no valid benchmark measurement'
            duration = time.monotonic() - start
            results.write(json.dumps({**base, 'status': 'FAILED' if error else 'PASSED', 'return_code': rc,
                                      'error': error, 'log': log.name,
                                      'stdout': stdout_path.name if split_output else '',
                                      'stderr': stderr_path.name if split_output else '',
                                      'duration_seconds': duration,
                                      'measurements': samples}) + '\n')
            results.flush()
            item = ET.SubElement(report, 'testcase', classname=f"{case['plan']}.{case['suite']}",
                                 name=f"{key}: {case['name']}", time=f'{duration:.3f}')
            if publisher is not None:
                publisher.publish_case(key, split_output)
            if error:
                failures += 1
                ET.SubElement(item, 'failure', message=error).text = f'See {log.name}'
                print(f'FAIL {key}: {error}', flush=True)
    report.set('failures', str(failures))
    skipped = len(report.findall('.//skipped'))
    report.set('skipped', str(skipped))
    junit = output / 'junit.xml'
    temporary = output / '.junit.xml.tmp'
    ET.ElementTree(report).write(temporary, encoding='utf-8', xml_declaration=True)
    temporary.replace(junit)
    if publisher is not None:
        publisher.publish_junit()
    print(f'{len(cases) - failures - skipped}/{len(cases)} passed')
    return int(bool(failures))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('platform', choices=PLATFORMS)
    parser.add_argument('--validate-only', action='store_true')
    parser.add_argument('--binary-dir', type=Path, default=Path('build/perftest'))
    parser.add_argument('--mpi-interface')
    parser.add_argument('--output', type=Path)
    parser.add_argument('--hostfile', type=Path)
    parser.add_argument('--continue-after-failure', action='store_true')
    parser.add_argument('--split-output', action='store_true')
    parser.add_argument('--publish-dir', type=Path)
    parser.add_argument('--publish-uid', type=int)
    parser.add_argument('--publish-gid', type=int)
    args = parser.parse_args()
    cases = load_cases(args.platform)
    if args.validate_only:
        print(f'{args.platform}: {len(cases)} cases')
    else:
        if not args.output or not args.mpi_interface:
            parser.error('--output and --mpi-interface are required to run cases')
        if bool(args.hostfile) != args.platform.endswith('-2n'):
            parser.error('--hostfile is required only for two-node profiles')
        env = dict(os.environ, NVSHMEM_MACHINE_READABLE_OUTPUT='1', UMD_PLATFORM_TYPE='1')
        if not args.hostfile:
            count = max(int(case['ranks_per_node']) for case in cases)
            env['HGGC_VISIBLE_DEVICES'] = allocated_devices(os.getenv('NVIDIA_VISIBLE_DEVICES', ''), count)
        if args.publish_dir is not None and (args.publish_uid is None or args.publish_gid is None):
            parser.error('--publish-dir requires --publish-uid and --publish-gid')
        if args.publish_dir is None and (args.publish_uid is not None or args.publish_gid is not None):
            parser.error('--publish-uid and --publish-gid require --publish-dir')
        publisher = (NASPublisher(args.output, args.publish_dir, args.publish_uid, args.publish_gid)
                     if args.publish_dir is not None else None)
        raise SystemExit(run(cases, args.binary_dir.resolve(), args.mpi_interface, args.output, env, args.hostfile,
                             args.continue_after_failure, args.split_output, publisher))
