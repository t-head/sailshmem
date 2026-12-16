# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
"""Create and stage the immutable Case baseline used by incremental NAS scans."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import tempfile

from fulltest_matrix import matrix
from run_cases import load_cases

CASE_FIELDS = ('case_id', 'name', 'plan', 'suite', 'report_suite', 'case_path', 'profile',
               'ranks', 'ranks_per_node', 'nodes', 'transport')
_SHA = re.compile(r'[0-9a-f]{40}\Z')


def build_selection(platform='all', nodes='all', *, source_revision, build_artifact_id):
    if not _SHA.fullmatch(source_revision) or not re.fullmatch(r'[1-9][0-9]*', str(build_artifact_id)):
        raise ValueError('invalid source or build artifact identity')
    profiles = []
    case_ids, identities = set(), set()
    for worker in matrix(platform, nodes)['include']:
        profile = worker['profile']
        cases = []
        for original in load_cases(profile):
            case = {key: original[key] for key in CASE_FIELDS if key != 'nodes'}
            case['nodes'] = worker['nodes']
            for key in ('ranks', 'ranks_per_node'):
                case[key] = int(case[key])
            if case['ranks'] != case['ranks_per_node'] * case['nodes']:
                raise ValueError('invalid Case rank layout: ' + case['case_id'])
            identity = profile, case['plan'], case['report_suite'], case['name']
            if case['case_id'] in case_ids or identity in identities:
                raise ValueError('duplicate Case identity: ' + case['case_id'])
            case_ids.add(case['case_id'])
            identities.add(identity)
            cases.append(case)
        profiles.append({'profile': profile, 'platform': worker['platform'], 'nodes': worker['nodes'],
                         'cards_per_node': worker['cards'], 'node_selector': worker['selector'], 'cases': cases})
    if not profiles:
        raise ValueError('empty incremental selection')
    return {'schema_version': 1, 'repository': 't-head/sailshmem', 'source_revision': source_revision,
            'build_artifact_id': str(build_artifact_id), 'platform': platform, 'nodes': nodes,
            'case_count': sum(len(profile['cases']) for profile in profiles), 'profiles': profiles}


def encoded_selection(selection):
    return (json.dumps(selection, ensure_ascii=False, sort_keys=True, indent=2, allow_nan=False) + '\n').encode()


def selection_sha256(raw):
    name = b'selection.json'
    return hashlib.sha256(len(name).to_bytes(4, 'big') + name + len(raw).to_bytes(8, 'big') + raw).hexdigest()


def _parent_permissions(parent):
    if parent.name != 'case-groups' or parent.parent.name != 'cache':
        raise ValueError('Case baseline path must end in cache/case-groups')
    for directory in (parent.parent, parent):
        if directory.is_symlink() or not directory.is_dir():
            raise ValueError('Case baseline parents must be real directories')
        directory.chmod(0o755)


def write_selection(directory, selection):
    directory = Path(directory)
    directory.mkdir(parents=True, exist_ok=True)
    raw = encoded_selection(selection)
    digest = selection_sha256(raw)
    destination = directory / 'selection.json'
    if destination.exists():
        if destination.is_symlink() or not destination.is_file() or destination.read_bytes() != raw:
            raise ValueError('existing incremental selection differs')
    else:
        temporary = directory / '.selection.json.tmp'
        try:
            temporary.write_bytes(raw)
            temporary.chmod(0o644)
            temporary.replace(destination)
        finally:
            temporary.unlink(missing_ok=True)
    destination.chmod(0o644)
    return digest


def stage_selection(parent, selection):
    parent = Path(parent)
    parent.mkdir(parents=True, exist_ok=True)
    _parent_permissions(parent)
    raw = encoded_selection(selection)
    digest = selection_sha256(raw)
    destination = parent / digest
    if destination.exists():
        if (destination.is_symlink() or not destination.is_dir()
                or any(path.name != 'selection.json' for path in destination.iterdir())
                or not (destination / 'selection.json').is_file()):
            raise ValueError('invalid staged Case baseline')
        if write_selection(destination, selection) != digest:
            raise ValueError('staged Case baseline digest mismatch')
        destination.chmod(0o755)
        return digest
    staging = Path(tempfile.mkdtemp(prefix='.staging-', dir=parent))
    try:
        if write_selection(staging, selection) != digest:
            raise ValueError('Case baseline changed while staging')
        # mkdtemp defaults to 0700; NAS readers may use a different identity.
        staging.chmod(0o755)
        os.rename(staging, destination)
    finally:
        if staging.exists():
            (staging / 'selection.json').unlink(missing_ok=True)
            (staging / '.selection.json.tmp').unlink(missing_ok=True)
            staging.rmdir()
    return digest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--platform', default='all')
    parser.add_argument('--nodes', default='all')
    parser.add_argument('--source-revision', required=True)
    parser.add_argument('--build-artifact-id', required=True)
    parser.add_argument('--expected-sha256')
    target = parser.add_mutually_exclusive_group(required=True)
    target.add_argument('--output', type=Path)
    target.add_argument('--stage-root', type=Path)
    args = parser.parse_args()
    selection = build_selection(args.platform, args.nodes, source_revision=args.source_revision,
                                build_artifact_id=args.build_artifact_id)
    digest = selection_sha256(encoded_selection(selection))
    if args.expected_sha256 is not None and digest != args.expected_sha256:
        raise ValueError('Case baseline digest does not match prepare output')
    stage_selection(args.stage_root, selection) if args.stage_root else write_selection(args.output, selection)
    print(digest)


if __name__ == '__main__':
    main()
