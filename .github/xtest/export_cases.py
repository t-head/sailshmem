# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
"""Trusted-side exporter. Read pinned git objects, never import the private suites."""

import argparse
import ast
import csv
import io
import shlex
import subprocess
import sys
from pathlib import PurePosixPath


XTEST_REV = '4baaddf2cb8419dabcdd85e59e2cc0825ab02e24'
AONE_REV = '88c1b62e0a78a2762f3cbfc0271e106df36b9b5d'
SOURCES = {'m890p': 'shm', 'oam810e_eic': '810E_EIC',
           'm890p-2n': 'rdma_shm', 'oam810e_eic-2n': '810E_EIC',
           'm890p-ibrc-2n': 'rdma_shm', 'oam810e_eic-ibrc-2n': '810E_EIC'}
# Existing sanity retains its reviewed two-node selection. Fulltest has no allowlist.
TWO_NODE_IDS = {
    'm890p-2n': {'perf-op_perf_rdma_shm-multi_nodes2-' + s for s in
                 ('7bc05e5c331dae50', '1c115cc99c03fa35', '4c888867ef0361b1', '0061a40137b2175d',
                  '2000ae3135160dd1', '9df6cb381efdcd0e', 'e8e1905ca631bbb1', '5697230f24d0a411')},
    'oam810e_eic-2n': {'perf-op_perf_810E_EIC-multi_nodes2-' + s for s in
                      ('88ba52b11c425faa', '48271dbe7b4cbd3a', '5d72cad17b9d2481', 'b3db83185129cecc',
                       '7d01e5e7c7cb2d8e', '0892c1e1a2bf60e3', '3906172335c7d564', 'fc91673ca8894f75')},
    'm890p-ibrc-2n': {'perf-op_perf_rdma_shm-multi_nodes2-' + s for s in
                      ('dab2f9ecd221ecac', '6a3c622efa3dbf60', 'aaf8b42b8f38c37b', '8c78b8c7c89529cd',
                       '7e547b3df0bf945c', '8443cf84c2455635', '186c72ba56da8a26', '731884299b72dc67')},
    'oam810e_eic-ibrc-2n': {'perf-op_perf_810E_EIC-multi_nodes2-' + s for s in
                           ('aef7e68465f12b5f', 'bc5445f2ab5dce99', 'c03793de444218ee', '04fc2dd5cb388b35',
                            'f43a1dc8c61c7bbd', '1b9991606fb51a0f', '96762b03d44986fb', 'c1495225837ca3a0')},
}
FULL_PLANS = {
    'm890p-func-1n': ('shm', 'func', 1),
    'm890p-func-2n': ('shm', 'func', 2),
    'm890p-icn-perf-1n': ('shm', 'op_perf', 1),
    'm890p-icn-perf-2n': ('shm', 'op_perf', 2),
    'm890p-rdma-perf-1n': ('rdma_shm', 'op_perf', 1),
    'm890p-rdma-perf-2n': ('rdma_shm', 'op_perf', 2),
    'oam810e_eic-func-1n': ('810E_EIC', 'func', 1),
    'oam810e_eic-func-2n': ('810E_EIC', 'func', 2),
    'oam810e_eic-perf-1n': ('810E_EIC', 'op_perf', 1),
    'oam810e_eic-perf-2n': ('810E_EIC', 'op_perf', 2),
}
HEADER = ['case_id', 'name', 'binary', 'args', 'ranks', 'ranks_per_node',
          'report_suite', 'case_path', 'transport', 'suite_profile']
BARE_BINARY_DIRS = {
    **{name: 'host/pt-to-pt' for name in ('bw', 'latency', 'stream_latency')},
    'malloc': 'host/init',
    **{name: 'host/coll' for name in (
        'alltoall_on_stream', 'barrier_all_on_stream', 'barrier_on_stream', 'broadcast_on_stream',
        'fcollect_on_stream', 'reduction_on_stream', 'reducescatter_on_stream', 'sync_all_on_stream',
        'sync_on_stream')},
    **{name: 'device/coll' for name in (
        'alltoall_latency', 'barrier_latency', 'bcast_latency', 'fcollect_latency',
        'reducescatter_latency', 'reduction_latency', 'sync_latency')},
}


def read(repo, rev, path):
    return subprocess.check_output(['git', '-C', repo, 'show', f'{rev}:{path}'], text=True)


def portable(command, two_nodes=False):
    """Bind only deployment-specific values; keep the source MPI and benchmark arguments."""
    argv = shlex.split(command)
    host_opt, host = ('--hostfile', './hosts.cfg') if two_nodes else ('--host', 'localhost')
    if argv[0] != 'mpirun' or argv[argv.index(host_opt) + 1] != host:
        raise ValueError(f'unexpected MPI placement: {command}')
    i = argv.index('-npernode')
    if argv[i - 2] != '-n' or argv[i] != '-npernode':
        raise ValueError(f'unexpected rank layout: {command}')
    ranks, ranks_per_node = int(argv[i - 1]), int(argv[i + 1])
    if ranks != ranks_per_node * (2 if two_nodes else 1) or ranks_per_node < 1:
        raise ValueError(f'inconsistent rank layout: {command}')
    binary = argv[i + 2]
    if binary.startswith('${SAILSHMEM_HOME}/build/perftest/'):
        binary = binary.split('/perftest/', 1)[1]
    elif binary.startswith('shmem_') and '/' not in binary:
        binary = 'device/pt-to-pt/' + binary
    elif binary in BARE_BINARY_DIRS:
        binary = BARE_BINARY_DIRS[binary] + '/' + binary
    else:
        raise ValueError(f'unknown perftest binary: {binary}')
    j = argv.index('btl_tcp_if_include') + 1
    if argv[j] not in ('bond0', 'bond1'):
        raise ValueError(f'unexpected MPI interface: {argv[j]}')
    argv[j] = '{mpi_interface}'
    launch = [{'PATH=$PATH': 'PATH', 'LD_LIBRARY_PATH=$LD_LIBRARY_PATH': 'LD_LIBRARY_PATH'}.get(a, a)
              for a in argv[:argv.index(host_opt)]]
    return ' '.join(launch), binary, shlex.join(argv[i + 3:]), ranks, ranks_per_node


def upload_suite(case):
    suites = []
    for node in ast.walk(case):
        if not isinstance(node, ast.Call):
            continue
        keywords = {k.arg: k.value for k in node.keywords}
        kind = keywords.get('type')
        if isinstance(kind, ast.Constant) and kind.value == 'ppu.UploadResult':
            suites.append(ast.literal_eval(keywords['suite']))
    if len(suites) != 1:
        raise ValueError(f'expected one UploadResult suite, got {suites}')
    return suites[0]


def transport_for(name, label):
    if '_ibgda_' in name:
        return 'ibgda'
    if '_ibrc_' in name:
        return 'ibrc'
    return {'shm': 'icn', 'rdma_shm': 'rdma', '810E_EIC': 'eic'}[label]


def is_use_bulk(flags):
    return '--use_bulk' in shlex.split(flags)


def xtest_rows(repo, platform):
    full = platform in FULL_PLANS
    if full:
        label, domain, nodes = FULL_PLANS[platform]
        suffix = f'nodes{nodes}' if domain == 'func' else f'node{nodes}'
    else:
        label = SOURCES[platform]
        domain = 'op_perf'
        nodes = 2 if platform in TWO_NODE_IDS else 1
        suffix = f'node{nodes}'
    selected = None if full else TWO_NODE_IDS.get(platform)
    plan = f'sailSHMEM_{label}_{domain}_plan_{suffix}'
    index = read(repo, XTEST_REV, f'csv/{domain}/{plan}.csv')
    rows = list(csv.DictReader(io.StringIO(index)))
    if selected:
        rows = [r for r in rows if r['case ID'] in selected]
        if len(rows) != len(selected) or {r['case ID'] for r in rows} != selected:
            raise ValueError(f'missing or duplicate selected case in {plan}')
    for row in rows:
        case = ast.parse(read(repo, XTEST_REV, 'v2/' + row['case path']))
        command, = [ast.literal_eval(n.value) for n in case.body if isinstance(n, ast.Assign)
                    and isinstance(n.targets[0], ast.Name) and n.targets[0].id == 'command']
        python, runner, flag, mpi, timeout_flag, timeout = shlex.split(command)
        if (PurePosixPath(python).name, runner, flag, timeout_flag) != (
                'python3.11', 'perftestRunner.py', '--run-args', '--timeout'):
            raise ValueError(f'unsupported runner in {row["case path"]}')
        launch, binary, flags, ranks, ranks_per_node = portable(mpi, two_nodes=nodes == 2)
        if is_use_bulk(flags):
            continue
        suite = upload_suite(case)
        transport = transport_for(row['name'], label)
        # A mixed-transport plan has distinct launchers. Bind each case to the
        # right suite row instead of collapsing them into one MPI environment.
        suite_profile = platform + ('-' + transport if nodes == 2 and transport in ('ibgda', 'ibrc') else '')
        yield ((suite_profile, plan, row['suite'], int(timeout), launch),
               (row['case ID'], row['name'], binary, flags, ranks, ranks_per_node,
                suite, row['case path'], transport, suite_profile))


def native_rows(repo):
    script = read(repo, AONE_REV, '.aoneci/test/hggcrt13_test.sh')
    for line_no, line in enumerate(script.splitlines(), 1):
        if '--run-args' not in line:
            continue
        python, runner, flag, mpi = shlex.split(line)
        if (python, runner, flag) != ('python', 'perftest/perftestRunner.py', '--run-args'):
            raise ValueError(f'unexpected check-in command on line {line_no}')
        launch, binary, flags, ranks, ranks_per_node = portable(mpi)
        if is_use_bulk(flags):
            continue
        yield ('native', 'sailSHMEM_checkin', 'hggcrt13_ubuntu24', 60, launch), (
            f'aone-L{line_no}', binary.split('/')[-1], binary, flags, ranks, ranks_per_node,
            'sailSHMEM_native_sanity', f'.aoneci/test/hggcrt13_test.sh#L{line_no}', 'native', 'native')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('profile', choices=['native', *SOURCES, *FULL_PLANS])
    parser.add_argument('repository', help='path to the corresponding source git repository')
    parser.add_argument('--suite', action='store_true', help='emit the matching suites.csv row instead')
    args = parser.parse_args()
    rows = native_rows(args.repository) if args.profile == 'native' else xtest_rows(args.repository, args.profile)
    writer = csv.writer(sys.stdout, lineterminator='\n')
    suites, cases = zip(*rows)
    if args.suite:
        writer.writerows(dict.fromkeys(suites))
    else:
        writer.writerow(HEADER)
        writer.writerows(cases)
