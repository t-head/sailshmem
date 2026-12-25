/*
 * Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */
'use strict';

const assert = require('node:assert/strict');
const test = require('node:test');
const {validTitle, issueProblem, ownerId, triage} = require('./issue-policy.cjs');
const {reviewPlan, rotations} = require('./review-gate.cjs');
const modules = require('../review-modules.json');

const repo = {owner: 't-head', repo: 'sailshmem'};
const sha = 'a'.repeat(40);
const title = '[Task]: Update the test guide';

function check(body, pages = [[]]) {
  async function graphql(query, {after}) {
    const index = Number(after || 0);
    const hasNextPage = index + 1 < pages.length;
    const closingIssuesReferences = {
      nodes: pages[index],
      pageInfo: {hasNextPage, endCursor: hasNextPage ? String(index + 1) : null},
    };
    return {repository: {pullRequest: {headRefOid: sha, closingIssuesReferences}}};
  }

  async function get({owner, repo, issue_number: number}) {
    if (number === 7 || number === 8) {
      throw Object.assign(new Error('Issue lookup failed'), {status: number === 7 ? 404 : 503});
    }
    const expected = number === 2 || number === 3 ? 'example/docs' : 't-head/sailshmem';
    assert.equal(`${owner}/${repo}`, expected);
    const data = {number, title, state: 'open'};
    if (number === 4) data.title = 'Missing prefix';
    if (number === 5) data.state = 'closed';
    if (number === 6) data.pull_request = {};
    return {data};
  }

  const github = {graphql, rest: {issues: {get}}};
  return issueProblem(github, repo, {number: 27, body, head: {sha}});
}

function assertProblem(problem) {
  assert.equal(typeof problem, 'string');
  assert.ok(problem.trim());
}

test('titles require an exact form prefix, a space and a summary', () => {
  for (const type of ['Bug', 'Feature', 'Question', 'Task']) {
    assert.equal(validTitle(`[${type}]: Example`), true);
  }
  for (const invalid of ['[bug]: Example', '[Fix]: Example', '[Bug] Example', '[Bug]:Example',
                         '[Task]: ', '[Task]:    ', 'Extra [Feature]: Example']) {
    assert.equal(validTitle(invalid), false, invalid);
  }
});

test('body references support local numbers, qualified numbers and issue URLs', async () => {
  for (const ref of ['#1', 'example/docs#2', 'https://github.com/example/docs/issues/3']) {
    assert.equal(await check(`Refs ${ref}`), undefined);
    assertProblem(await check(`Refs ${ref}, #4`));
  }
});

test('comments, closed issues, pull requests and missing issues do not count', async () => {
  const body = '<!-- Refs #1\nRefs #4 -->\nRefs #5, #6, #7 and ##4';
  assertProblem(await check(body));
  assert.equal(await check(`${body}\nRefs #1`), undefined);
});

test('all pages of linked issues and all body references must qualify', async () => {
  const issue = {number: 1, title, state: 'OPEN', repository: {nameWithOwner: 't-head/sailshmem'}};
  const closed = {...issue, number: 5, title: 'Old issue', state: 'CLOSED'};
  const invalid = {...issue, number: 4, title: 'Missing prefix'};
  assert.equal(await check('', [[closed], [issue]]), undefined);
  assertProblem(await check('', [[issue], [invalid]]));
  assertProblem(await check('Refs #4', [[issue]]));
});

test('lookup failures other than 404 propagate even with a valid issue', async () => {
  await assert.rejects(check('Refs #1, #8'), {status: 503});
  assertProblem(await check('Refs #1, #004'));
  assertProblem(await check(Array.from({length: 101}, (_, i) => '#' + (i + 1)).join(' ')));
});

test('the affected module or path selects its maintainer with a default owner', () => {
  const heading = '### Affected module or path\n\n';
  for (const value of ['checkin', '.github/ci/build.sh']) {
    assert.equal(ownerId(heading + value), modules.checkin.maintainer);
  }
  assert.equal(ownerId(''), 341341178);
  assert.equal(ownerId(heading + 'unknown-module'), 341341178);
});

test('triage assigns once, marks a bad title and clears the warning after an edit', async () => {
  const issue = {state: 'open', title: 'Missing prefix', labels: [], assignees: [],
    body: '### Affected module or path\r\n\r\ncheckin'};
  const calls = [];
  const github = {
    async request(route, {account_id: id}) {
      return {data: {type: 'User', id, login: id === modules.checkin.maintainer ? 'maintainer' : 'fallback'}};
    },
    rest: {issues: {
      async get() { return {data: issue}; },
      async addLabels({labels}) { issue.labels = labels.map(name => ({name})); },
      async removeLabel({name}) { issue.labels = issue.labels.filter(label => label.name !== name); },
      async addAssignees({assignees}) {
        calls.push(...assignees);
        // Simulate an unavailable maintainer silently ignored by the API.
        if (assignees[0] === 'fallback') issue.assignees = assignees;
        return {data: issue};
      },
    }},
  };
  let failures = 0;
  const run = () => triage(github, {repo, payload: {issue: {number: 1}}}, {setFailed() { failures++; }});
  await run();
  assert.deepEqual(issue.labels, [{name: 'needs-title'}]);
  assert.deepEqual(issue.assignees, ['fallback']);
  issue.title = title;
  issue.assignees = ['manual'];
  await run();
  assert.equal(failures, 1);
  assert.deepEqual(issue.labels, []);
  assert.deepEqual(issue.assignees, ['manual']);
  assert.deepEqual(calls, ['maintainer', 'fallback']);
});

test('GitHub files share the checkin rotation without changing module ownership', () => {
  for (const [filename, owner] of [
    ['.github/workflows/build-packages.yml', 'build'],
    ['.github/scripts/review-gate.cjs', 'workflow'],
    ['.github/ci/build.sh', 'checkin'],
    ['.github/actions/new/action.yml', 'other'],
  ]) {
    assert.deepEqual(reviewPlan([{filename}]), {affected: [owner], reviewerModules: ['checkin']});
  }
  const files = ['.github/package/pack.sh', '.github/review-policy.md', '.github/xtest/test_eic.csv'];
  assert.deepEqual(reviewPlan(files.map(filename => ({filename}))).reviewerModules, ['checkin']);
  assert.deepEqual(new Set(modules.checkin.reviewers), new Set([340459893, 359605308]));
  const [first, second] = modules.checkin.reviewers;
  assert.deepEqual(rotations(modules.checkin.reviewers, first, null), [second, first]);
  assert.deepEqual(rotations(modules.checkin.reviewers, first, second), [first]);
});

test('mixed changes keep a separate reviewer for the leading non-GitHub module', () => {
  const files = ['.github/package/pack.sh', '.github/package/README.md', '.github/review-policy.md',
                 'test/smoke.cu', 'src/host/mem/heap.cpp'];
  const plan = reviewPlan(files.map(filename => ({filename})));
  assert.equal(plan.affected[0], 'build');
  assert.deepEqual(plan.reviewerModules, ['checkin', 'init-memory']);
  const github = '.github/workflows/build-packages.yml';
  const source = 'src/host/mem/heap.cpp';
  for (const [filename, previous_filename] of [[github, source], [source, github]]) {
    assert.deepEqual(reviewPlan([{filename, previous_filename}]).reviewerModules, ['checkin', 'init-memory']);
  }
});

test('a single GitHub path still gets a slot when two other modules rank higher', () => {
  const files = ['src/host/mem/heap.cpp', 'src/host/mem/map.cpp', 'src/host/mem/copy.cpp',
                 'examples/demo.cu', 'examples/demo.h', '.github/review-policy.md'];
  const plan = reviewPlan(files.map(filename => ({filename})));
  assert.deepEqual(plan.affected, ['init-memory', 'examples', 'workflow']);
  assert.deepEqual(plan.reviewerModules, ['checkin', 'init-memory']);
});

test('paths outside the root .github directory retain the usual two-module ranking', () => {
  const files = ['src/host/mem/heap.cpp', 'src/host/mem/map.cpp', 'examples/.github/demo.cu'];
  const plan = reviewPlan(files.map(filename => ({filename})));
  assert.deepEqual(plan.reviewerModules, ['init-memory', 'examples']);
});

test('issue events select linked PRs conservatively when links or heads change', async () => {
  const {targets} = require('./review-gate.cjs');
  const pulls = [1, 2, 3].map(number => ({
    number, state: 'open', base: {ref: 'main'}, head: {sha}, body: 'Refs #' + number,
  }));
  let changedHead = false;
  const github = {
    rest: {pulls: {list() {}}},
    async paginate() { return pulls; },
    async graphql(query, {number}) {
      if (query.includes('mergeQueue')) return {repository: {mergeQueue: null}};
      const closingIssuesReferences = {nodes: [], pageInfo: {hasNextPage: false}};
      const headRefOid = changedHead && number === 1 ? 'b'.repeat(40) : sha;
      return {repository: {pullRequest: {headRefOid, closingIssuesReferences}}};
    },
  };
  const payload = {repository: {full_name: 't-head/sailshmem'}, action: 'edited',
    issue: {number: 2}, changes: {title: {from: 'Old title'}}};
  const select = () => targets(github, {repo, eventName: 'issues', payload});
  assert.deepEqual(await select(), [{number: 2}]);
  changedHead = true;
  assert.deepEqual(await select(), [{number: 1}, {number: 2}]);
  changedHead = false;
  payload.action = 'closed';
  pulls[1].body = ''; // A sidebar-only link was removed when the issue closed.
  assert.deepEqual(await select(), [{number: 1}, {number: 2}, {number: 3}]);
});
