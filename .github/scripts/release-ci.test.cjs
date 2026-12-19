// Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
// SPDX-License-Identifier: Apache-2.0

'use strict';

const assert = require('node:assert/strict');
const test = require('node:test');
const {targets} = require('./review-gate.cjs');
const {result, shouldRun, publish} = require('./release-ci.cjs');

const repo = {owner: 't-head', repo: 'sailshmem'};
const context = {repo, eventName: 'schedule', ref: 'refs/heads/main', runId: 42, payload: {}};
const head = 'a'.repeat(40);
const base = 'b'.repeat(40);
const revision = 'c'.repeat(40);
const pr = {
  number: 7, state: 'open', head: {sha: head}, base: {ref: 'release/v1/patch', sha: base},
  mergeable: true, merge_commit_sha: revision,
};

function fixture(current = pr) {
  const statuses = [];
  const github = {rest: {
    pulls: {async get() { return {data: current}; }},
    repos: {
      async getContent({ref}) {
        assert.equal(ref, base);
        throw Object.assign(new Error('No native workflow'), {status: 404});
      },
      async listCommitStatusesForRef({ref}) {
        return {data: statuses.filter(status => status.sha === ref)};
      },
      async createCommitStatus(status) {
        statuses.unshift({...status, creator: {id: 41898282}});
      },
    },
  }};
  return {github, statuses};
}

test('only open release targets carry a release head on refresh', async () => {
  const {github} = fixture();
  github.paginate = async () => [
    pr, {...pr, number: 8, base: {ref: 'main'}}, {...pr, number: 9, draft: true},
    {...pr, number: 10, state: 'closed'}, {...pr, number: 11, base: {ref: 'feature/test'}},
  ];
  github.graphql = async () => ({repository: {mergeQueue: null}});
  assert.deepEqual(await targets(github, context), [{number: 7, release: head}, {number: 8}]);
  const manual = {...context, eventName: 'workflow_dispatch', payload: {inputs: {pr_number: '7'}}};
  assert.deepEqual(await targets(github, manual), [{number: 7, release: head}]);
});

test('native CI, stale targets and unmergeable releases do not start a fallback build', async () => {
  const {github} = fixture();
  assert.equal(await shouldRun(github, context, pr, head), true);
  assert.equal(await shouldRun(github, context, pr, revision), false);
  assert.equal(await shouldRun(github, context, {...pr, mergeable: null}, head), false);
  assert.equal(await shouldRun(github, context, {...pr, base: {ref: 'main'}}, head), false);
  github.rest.repos.getContent = async () => ({data: {}});
  assert.equal(await shouldRun(github, context, pr, head), false);
  github.rest.repos.getContent = async () => { throw new Error('API error'); };
  await assert.rejects(shouldRun(github, context, pr, head), /API error/);
});

test('success belongs to the exact PR, head and base and must come from Actions', async () => {
  const {github, statuses} = fixture();
  await publish(github, context, pr.number, head, base, revision, true);
  assert.equal(statuses[0].context, 'sailSHMEM Tests Gate');
  assert.equal(await result(github, repo, pr), 'success');
  assert.equal(await shouldRun(github, context, pr, head), false);
  assert.equal(await result(github, repo, {...pr, number: 8}), undefined);
  assert.equal(await result(github, repo, {...pr, head: {sha: revision}}), undefined);
  assert.equal(await result(github, repo, {...pr, base: {sha: revision}}), undefined);
  statuses[0].creator.id = 1;
  assert.equal(await result(github, repo, pr), undefined);
});

test('failed builds wait for a manual retry', async () => {
  const {github} = fixture();
  await publish(github, context, pr.number, head, base, revision, false);
  assert.equal(await result(github, repo, pr), 'failure');
  assert.equal(await shouldRun(github, context, pr, head), false);
  assert.equal(await shouldRun(github, {...context, eventName: 'workflow_dispatch'}, pr, head), true);
});

test('a changed merge cannot receive a passing status', async () => {
  for (const change of [{head: {sha: base}}, {base: {...pr.base, sha: head}},
                        {merge_commit_sha: head}, {state: 'closed'}, {draft: true}]) {
    const {github, statuses} = fixture({...pr, ...change});
    await assert.rejects(publish(github, context, pr.number, head, base, revision, true));
    assert.equal(statuses.length, 0);
  }
});
