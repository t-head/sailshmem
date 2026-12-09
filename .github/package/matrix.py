# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
"""Map native comm_pipelines package names to PCCL's Docker base images."""
import argparse
import csv
import json
import re
from pathlib import Path


def matrix(os_filter='all', runtime_filter='all'):
    entries = []
    with Path(__file__).with_name('targets.csv').open() as stream:
        for target in csv.DictReader(stream):
            os_name = target['os']
            for version in ('12', '13'):
                if os_filter not in ('all', os_name) or runtime_filter not in ('all', version):
                    continue
                sdk = f'ppu_hggcrt{int(version)-10}_{os_name}-2.2.1-184ee6.run'
                hpn = f'hpnsdk2.1.3-{target["hpn_os"]}-202611121836-x86_64.bin'
                checksums = [target[f'sdk{version}_sha256'], target['hpn_sha256']]
                if not all(re.fullmatch('[0-9a-f]{64}', value) for value in checksums):
                    raise ValueError(f'invalid installer checksum for {os_name}/{version}')
                name = f'sailSHMEM_hggcrt{version}_{os_name}'
                entries.append(dict(os=os_name, hggcrt=version, name=name,
                                    for_test=name + '_for_test' if (os_name, version) == ('ubuntu2404', '13') else '',
                                    image='download.t-head.cn/docker_base/' + target['image'],
                                    sdk=sdk, hpn=hpn, sdk_sha256=checksums[0], hpn_sha256=checksums[1]))
    if not entries or len({e['name'] for e in entries}) != len(entries):
        raise ValueError('empty or duplicate package selection')
    return {'include': entries}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--os', default='all')
    parser.add_argument('--hggcrt', choices=['all', '12', '13'], default='all')
    args = parser.parse_args()
    print(json.dumps(matrix(args.os, args.hggcrt), separators=(',', ':')))
