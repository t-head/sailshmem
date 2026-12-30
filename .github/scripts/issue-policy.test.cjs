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

const maintainer = modules.checkin.maintainer;
// Use two non-Maintainer IDs independent of changes to the reviewer rotation.
const first = 2;
const second = 3;
const invitees = [maintainer, first, second];
const oldSha = 'b'.repeat(40);

function reviewStatus(reviews, {author = 1, eligible = invitees, events = []} = {}) {
  const {latestReviews, verdict} = require('./review-gate.cjs');
  const decisions = latestReviews(reviews.map(([id, state = 'APPROVED', commit_id = sha], index) => ({
    user: {type: 'User', id}, id: index + 1, state, commit_id,
    submitted_at: '2026-01-01T00:00:00Z',
  })), events);
  return verdict({affected: ['checkin']}, author, new Set(eligible), decisions, sha).reason;
}

test('a Maintainer and either invited Reviewer can approve the current commit', () => {
  assert.equal(reviewStatus([[maintainer], [first]]), null);
  assert.equal(reviewStatus([[maintainer], [second]]), null);
  assert.equal(reviewStatus([[maintainer], [first], [second, 'APPROVED', oldSha]]), null);
  const other = modules.workflow.maintainer;
  assert.equal(reviewStatus([[other], [second]], {eligible: [other, second]}), null);
  assertProblem(reviewStatus([[maintainer], [maintainer]]));
  assertProblem(reviewStatus([[first], [second]]));
  assert.equal(reviewStatus([[maintainer], [first, 'APPROVED', oldSha]]), null);
  assertProblem(reviewStatus([[maintainer, 'APPROVED', oldSha], [first], [second]]));
  assertProblem(reviewStatus([[maintainer, 'APPROVED', oldSha], [maintainer]]));
  assertProblem(reviewStatus([[maintainer], [first], [first, 'DISMISSED']]));
});

test('a retained approval needs a matching push dismissal or an active approval', () => {
  const reviews = [[maintainer], [first, 'DISMISSED', oldSha]];
  const dismissal = {review_id: 2, state: 'approved', dismissal_commit_id: sha};
  const events = [{event: 'review_dismissed', dismissed_review: dismissal}];
  assert.equal(reviewStatus(reviews, {events}), null);
  assertProblem(reviewStatus(reviews));
  for (const change of [{review_id: 1}, {state: 'changes_requested'},
                        {dismissal_commit_id: null}, {dismissal_commit_id: 'invalid'}]) {
    assertProblem(reviewStatus(reviews, {events: [{event: 'review_dismissed',
      dismissed_review: {...dismissal, ...change}}]}));
  }
  assertProblem(reviewStatus([[first], [maintainer, 'DISMISSED', oldSha]], {events}));
  assertProblem(reviewStatus([[first], [maintainer, 'DISMISSED', sha]], {events}));
  assertProblem(reviewStatus([...reviews, [first, 'CHANGES_REQUESTED']], {events}));
  assert.equal(reviewStatus([[first, 'CHANGES_REQUESTED'], [first, 'DISMISSED', oldSha],
                            [maintainer]], {events}), null);
});

test('ineligible reviews and self-approval never count', () => {
  const pair = [maintainer, first];
  assertProblem(reviewStatus([[maintainer], [second]], {eligible: pair}));
  assertProblem(reviewStatus([[maintainer], [second]], {author: second}));
  assert.equal(reviewStatus([[maintainer], [first], [second, 'CHANGES_REQUESTED']], {eligible: pair}), null);
});

test('an outstanding request for changes blocks an otherwise sufficient pair', () => {
  for (const commit of [sha, oldSha]) {
    const reviews = [[maintainer], [first], [second, 'CHANGES_REQUESTED', commit]];
    assertProblem(reviewStatus([...reviews, [second, 'COMMENTED']]));
    assertProblem(reviewStatus([...reviews, [second, 'DISMISSED']]));
    assert.equal(reviewStatus([[maintainer], [first], [second, 'DISMISSED', commit]]), null);
    assert.equal(reviewStatus([...reviews, [second]]), null);
  }
});

test('only an eligible author maintaining an affected module covers the Maintainer slot', () => {
  const options = {author: maintainer, eligible: invitees};
  assertProblem(reviewStatus([], options));
  assertProblem(reviewStatus([[maintainer]], options));
  assertProblem(reviewStatus([[second, 'APPROVED', oldSha]], options));
  assert.equal(reviewStatus([[second]], options), null);
  assertProblem(reviewStatus([[second]], {...options, eligible: [first, second]}));
  const other = modules.workflow.maintainer;
  assertProblem(reviewStatus([[second]], {...options, author: other, eligible: [other, first, second]}));
});

test('refresh counts volunteers with Write access and updates one bot summary in place', async () => {
  const {refresh} = require('./review-gate.cjs');
  const [assigned, volunteer] = modules.checkin.reviewers;
  const user = id => ({type: 'User', id, login: 'member-' + id});
  const pr = {number: 7, state: 'open', base: {ref: 'main'}, head: {sha}, user: user(1),
    requested_reviewers: [user(maintainer), user(assigned)], changed_files: 1};
  const marker = '<!-- sailshmem-module-summary -->';
  const events = [{event: 'commented', user: user(1), id: 90, body: marker}];
  const reviews = [maintainer, volunteer, 42].map((id, index) => ({
    user: user(id), id: index + 1, state: 'APPROVED', commit_id: id === volunteer ? oldSha : sha,
  }));
  const writes = [];
  const requests = [];
  const warnings = [];
  const saved = new Map();
  let permission = 'read';
  let missing;
  const github = {
    async paginate(list) { return list(); },
    async request(route, {account_id}) {
      if (account_id === missing) throw Object.assign(new Error('Unknown account'), {status: 404});
      return {data: user(account_id)};
    },
    async graphql() {
      const nodes = [{number: 1, title, state: 'OPEN', repository: {nameWithOwner: 't-head/sailshmem'}}];
      const closingIssuesReferences = {nodes, pageInfo: {hasNextPage: false}};
      return {repository: {pullRequest: {headRefOid: sha, closingIssuesReferences}}};
    },
    rest: {
      git: {
        async getRef() {
          if (!saved.size) throw Object.assign(new Error('No assignments yet'), {status: 404});
          return {data: {object: {sha}}};
        },
        async createTree({tree}) {
          for (const {path, content} of tree) saved.set(path, Buffer.from(content).toString('base64'));
          return {data: {sha}};
        },
        async createCommit() { return {data: {sha}}; },
        async createRef() {},
      },
      repos: {
        async getCollaboratorPermissionLevel({username}) {
          return {data: {permission: username === user(volunteer).login ? permission : 'write'}};
        },
        async getContent({path}) {
          return {data: saved.has(path) ? {encoding: 'base64', content: saved.get(path)} : {sha}};
        },
      },
      pulls: {
        async get() { return {data: pr}; },
        async requestReviewers({reviewers}) { requests.push(...reviewers); },
        list: () => [pr], listFiles: () => [{filename: 'hosttest/example.cpp'}], listReviews: () => reviews,
      },
      issues: {
        listEventsForTimeline: () => events,
        async createComment({issue_number, body}) {
          writes.push(['create', issue_number]);
          events.push({event: 'commented', user: {id: 41898282, type: 'Bot'}, id: 91, body});
        },
        async updateComment({comment_id, body}) {
          writes.push(['update', comment_id]);
          events[1].body = body;
        },
      },
    },
  };
  const core = {summary: {addRaw() { return this; }, async write() {}},
    setFailed: assert.fail, warning: message => warnings.push(message)};
  async function run() {
    let status;
    await refresh(github, {repo}, core, {number: pr.number}, (_, state) => { status = state; }, 'fixture');
    return status;
  }
  assert.equal(await run(), 'pending');
  assert.match(events[1].body, /Reviewer · checkin/);
  assert.match(events[1].body, /Waiting for one other/);
  permission = 'write';
  assert.equal(await run(), 'success');
  assert.match(events[1].body, /volunteer.*Retained from/);
  assert.equal(await run(), 'success');
  assert.deepEqual(writes, [['create', 7], ['update', 91]]);
  assert.deepEqual(warnings, []);
  missing = assigned;
  pr.requested_reviewers = [];
  assert.equal(await run(), 'success');
  assert.doesNotMatch(events[1].body, /Reviewer · checkin/);
  assert.deepEqual(requests, []);
  missing = undefined;
  reviews[0].commit_id = oldSha;
  reviews.push({user: user(assigned), id: 4, state: 'APPROVED', commit_id: oldSha});
  assert.equal(await run(), 'pending');
  assert.deepEqual(requests, [user(maintainer).login]);
  github.rest.issues.updateComment = async () => { throw new Error('Unavailable'); };
  reviews[0].commit_id = sha;
  assert.equal(await run(), 'success');
  assert.equal(warnings.length, 1);
});
