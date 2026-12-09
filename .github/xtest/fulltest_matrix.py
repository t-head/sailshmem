# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
"""Select workers for every SHM/810E func and perf plan, without an allowlist."""
import argparse
import json

from run_cases import load_cases

WORKERS = (
    ('m890p-func-1n', 'm890p', 1, 8),
    ('m890p-func-2n', 'm890p', 2, 8),
    ('m890p-icn-perf-1n', 'm890p', 1, 8),
    ('m890p-icn-perf-2n', 'm890p', 2, 8),
    ('m890p-rdma-perf-1n', 'm890p', 1, 8),
    ('m890p-rdma-perf-2n', 'm890p', 2, 8),
    ('oam810e_eic-func-1n', 'oam810e_eic', 1, 16),
    ('oam810e_eic-func-2n', 'oam810e_eic', 2, 16),
    ('oam810e_eic-perf-1n', 'oam810e_eic', 1, 16),
    ('oam810e_eic-perf-2n', 'oam810e_eic', 2, 16),
)


def matrix(platform='all', nodes='all'):
    if platform not in ('all', 'm890p', 'oam810e_eic') or nodes not in ('all', '1', '2'):
        raise ValueError('unsupported fulltest selection')
    include = []
    for profile, family, node_count, cards in WORKERS:
        if platform not in ('all', family) or nodes not in ('all', str(node_count)):
            continue
        include.append(dict(profile=profile, platform=family, nodes=node_count, cards=cards,
                            selector=('board-type=ZW-M890P,nic-type=cx8' if family == 'm890p' else
                                      'board-type=OAM-810E,nic-type=eic'),
                            cases=len(load_cases(profile))))
    if not include:
        raise ValueError('empty fulltest selection')
    return {'include': include}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--platform', default='all')
    parser.add_argument('--nodes', default='all')
    args = parser.parse_args()
    print(json.dumps(matrix(args.platform, args.nodes), separators=(',', ':')))
