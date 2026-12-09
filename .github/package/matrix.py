# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
"""Map native comm_pipelines package names to PCCL's Docker base images."""
import argparse
import csv
import json
import re
from datetime import datetime, timedelta, timezone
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


def upload_metadata(os_filter='all', runtime_filter='all', ref_name='unknown', source_sha='',
                    event_name='', now=None):
    """Build the PCCL-compatible transfer-back matrix and destination."""
    now = now or datetime.now(timezone(timedelta(hours=8)))
    version = now.strftime('%Y-%m-%d-1900' if event_name == 'schedule' else '%Y-%m-%d-%H%M')
    ref_slug = re.sub(r'[^A-Za-z0-9._-]', '_', ref_name).strip('_') or 'unknown'
    stamp = re.sub(r'[^A-Za-z0-9._]', '_', version.replace('-', ''))
    uploads = []
    for row in matrix(os_filter, runtime_filter)['include']:
        sdk = re.search(r'-(\d+\.\d+\.\d+)-([0-9A-Za-z]+)\.run$', row['sdk'])
        if not sdk:
            raise ValueError(f'invalid SDK identity: {row["sdk"]}')
        comment = json.dumps({'comment': f'sailSHMEM-{ref_slug}-{source_sha[:7]}@sail-{sdk.group(1)}-{sdk.group(2)}'},
                             separators=(',', ':'))
        package_rows = [(row['name'], 'standard')]
        if row['for_test']:
            package_rows.append((row['for_test'], 'test'))
        for artifact, edition in package_rows:
            uploads.append(dict(artifact=artifact, package='sailSHMEM', edition=edition,
                                os=row['os'], hggcrt=row['hggcrt'], extra_info=comment))
    return {'ref_slug': ref_slug, 'upload_stamp': stamp, 'version': version,
            'upload_matrix': {'include': uploads}}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--os', default='all')
    parser.add_argument('--hggcrt', choices=['all', '12', '13'], default='all')
    parser.add_argument('--uploads', action='store_true')
    parser.add_argument('--ref-name', default='unknown')
    parser.add_argument('--source-sha', default='')
    parser.add_argument('--event-name', default='')
    args = parser.parse_args()
    result = (upload_metadata(args.os, args.hggcrt, args.ref_name, args.source_sha, args.event_name)
              if args.uploads else matrix(args.os, args.hggcrt))
    print(json.dumps(result, separators=(',', ':')))
