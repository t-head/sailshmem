# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
"""Publish fulltest NAS records to the testsuites Elasticsearch convention."""

import argparse
import collections
from datetime import datetime, timezone, timedelta
import hashlib
import json
import math
from pathlib import Path
import time
from urllib import request
from urllib.parse import quote


ENDPOINT = 'http://ai-elasticsearch.eng.t-head.cn:9200'
INDEX_PREFIX = 'xtest_sailshmem_test'


def read_records(root):
    root = Path(root)
    records = []
    for path in sorted(root.glob('results/*/results.jsonl')):
        if path.is_symlink() or not path.is_file():
            raise ValueError(f'invalid result file: {path}')
        with path.open() as stream:
            for line_no, line in enumerate(stream, 1):
                record = json.loads(line)
                required = {'case_id', 'name', 'plan', 'suite', 'report_suite', 'case_path', 'profile',
                            'ranks', 'ranks_per_node', 'nodes', 'transport', 'status', 'return_code',
                            'measurements'}
                if not required <= record.keys() or record['status'] not in ('PASSED', 'FAILED', 'SKIPPED'):
                    raise ValueError(f'invalid result record: {path}:{line_no}')
                record['nas_log'] = str(path.parent / record.get('log', '')) if record.get('log') else ''
                records.append(record)
    if not records:
        raise ValueError(f'no fulltest results under {root}/results')
    return records


def build_documents(records, run_id, attempt, source_sha, event, run_url, now=None):
    now = now or datetime.now(timezone(timedelta(hours=8)))
    documents = []
    for record in records:
        performance = '_op_perf_' in record['plan']
        product = 'btv1.0' if record['profile'].startswith('oam810e') else 'btv1.5'
        metadata = {
            'product': product, 'platform': 'ppu', 'framework': record['report_suite'],
            'category': 'performance' if performance else 'function', 'suite': record['report_suite'],
            'runType': 'performance' if performance else 'function',
            'verifyType': 'daily' if event == 'schedule' else 'custom',
            'transport': record['transport'], 'execution_suite': record['suite'],
        }
        samples = record['measurements'] or [None]
        for sample in samples:
            if sample is None:
                subcase = record['name']
                data = {'Status': record['status'], 'ReturnCode': record['return_code']}
            else:
                size = sample['size']
                subcase = f"{sample['model']}_{size}_scope={quote(sample['scope'], safe='')}"
                data = {
                    'Size': size, 'Scope': sample['scope'], 'Type': 'None',
                    'BW': str(sample['value']) if sample['metric'] == 'bw' else 'None',
                    'Latency': str(sample['value']) if sample['metric'] == 'latency' else 'None',
                    'Unit': sample['unit'], 'IBRC': '1' if record['transport'] == 'ibrc' else 'None',
                    'IBGDA': '1' if record['transport'] == 'ibgda' else 'None',
                }
            key = f"{run_id}-{attempt}/{record['case_id']}/{subcase}"
            documents.append({
                'id': hashlib.sha256(key.encode()).hexdigest(),
                'document_key': key,
                'suite': record['report_suite'],
                'payload': {
                    'test_execution_id': f'{run_id}-{attempt}', 'case_id': record['case_id'],
                    'case_name': record['name'], 'case_file': record['case_path'],
                    'case_duration': record.get('duration_seconds', 0), 'sub_case_name': subcase,
                    'test_plan': record['plan'], 'branch': 'github', 'model_name': record['name'],
                    'metadata': metadata, 'runtime_config': {
                        'node_num': str(record['nodes']), 'ppu_num': str(record['ranks']),
                        'ranks_per_node': str(record['ranks_per_node']),
                    },
                    'version': {'revision': source_sha, 'run_url': run_url},
                    'metrics': data, 'data': data, 'status': record['status'],
                    'return_code': record['return_code'], 'error': record.get('error', ''),
                    'log_links': {'exec_log': record.get('nas_log', '')},
                    '@timestamp': now.isoformat(),
                },
            })
    return documents


def post_bulk(endpoint, index, documents, retries=3):
    body = ''.join(json.dumps({'index': {'_index': index, '_id': d['id']}}) + '\n' +
                   json.dumps(d['payload'], allow_nan=False) + '\n' for d in documents).encode()
    for attempt in range(1, retries + 1):
        try:
            req = request.Request(endpoint + '/_bulk', data=body,
                                  headers={'Content-Type': 'application/x-ndjson'})
            with request.urlopen(req, timeout=60) as response:
                result = json.load(response)
            if result.get('errors'):
                raise RuntimeError('Elasticsearch rejected one or more documents')
            return
        except Exception:
            if attempt == retries:
                raise
            time.sleep(attempt * 2)


def publish(root, run_id, run_attempt, source_sha, event, run_url, endpoint=ENDPOINT,
            index_prefix=INDEX_PREFIX, dry_run=False, now=None):
    now = now or datetime.now(timezone(timedelta(hours=8)))
    records = read_records(root)
    documents = build_documents(records, run_id, run_attempt, source_sha, event, run_url, now)
    index = f'{index_prefix}_{now:%Y%m%d}'
    by_suite = collections.defaultdict(list)
    for document in documents:
        by_suite[document['suite']].append(document)
    counts = collections.Counter(r['report_suite'] for r in records)
    status = collections.Counter((r['report_suite'], r['status']) for r in records)
    summary = {'run_id': run_id, 'run_attempt': run_attempt, 'source_revision': source_sha,
               'index': index, 'dry_run': dry_run, 'cases': dict(counts), 'documents': {},
               'status': {f'{suite}/{state}': count for (suite, state), count in sorted(status.items())},
               'nas_root': str(root)}
    for suite, items in sorted(by_suite.items()):
        if not dry_run:
            for start in range(0, len(items), 200):
                post_bulk(endpoint, index, items[start:start + 200])
        summary['documents'][suite] = len(items)
        print(f'{suite}: {counts[suite]} cases, {len(items)} documents, index={index}', flush=True)
    output = Path(root) / 'es-upload-summary.json'
    output.write_text(json.dumps(summary, indent=2, ensure_ascii=False) + '\n')
    print(f'ES summary: {output}')
    return summary


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, required=True)
    parser.add_argument('--run-id', required=True)
    parser.add_argument('--run-attempt', required=True)
    parser.add_argument('--source-sha', required=True)
    parser.add_argument('--event', required=True)
    parser.add_argument('--run-url', required=True)
    parser.add_argument('--endpoint', default=ENDPOINT)
    parser.add_argument('--index-prefix', default=INDEX_PREFIX)
    parser.add_argument('--dry-run', action='store_true')
    args = parser.parse_args()
    publish(**{k: v for k, v in vars(args).items() if k not in ('root',)}, root=args.root)
