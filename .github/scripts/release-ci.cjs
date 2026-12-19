// Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
// SPDX-License-Identifier: Apache-2.0

'use strict';

const GATE = 'sailSHMEM Tests Gate';
const ACTIONS_BOT_ID = 41898282;

async function legacy(github, repo, pr) {
  if (!pr.base.ref.startsWith('release/')) return false;
  try {
    await github.rest.repos.getContent({
      ...repo, path: '.github/workflows/source-sanity.yml', ref: pr.base.sha,
    });
    return false;
  } catch (error) {
    if (error.status !== 404) throw error;
    return true;
  }
}

function description(pr) {
  return 'Release CI for PR #' + pr.number + ' against ' + pr.base.sha;
}

async function result(github, repo, pr) {
  const {data} = await github.rest.repos.listCommitStatusesForRef({
    ...repo, ref: pr.head.sha, per_page: 100,
  });
  const last = data.find(s => s.context === GATE && s.creator?.id === ACTIONS_BOT_ID);
  if (last?.description === description(pr)) return last.state;
}

async function shouldRun(github, context, pr, head) {
  if (context.ref !== 'refs/heads/main' || pr.draft || pr.state !== 'open' ||
      pr.head.sha !== head || !pr.mergeable || !await legacy(github, context.repo, pr)) return false;
  // The periodic review refresh must not start a new build every 15 minutes.
  const previous = await result(github, context.repo, pr);
  return previous !== 'success' && (previous !== 'failure' || context.eventName === 'workflow_dispatch');
}

async function publish(github, context, number, head, base, revision, passed) {
  if (context.ref !== 'refs/heads/main') throw new Error('Expected the default branch');
  const {repo} = context;
  const {data: pr} = await github.rest.pulls.get({...repo, pull_number: number});
  if (pr.state !== 'open' || pr.draft || !pr.base.ref.startsWith('release/') ||
      pr.head.sha !== head || pr.base.sha !== base || pr.merge_commit_sha !== revision ||
      !pr.mergeable) throw new Error('Release merge changed during validation');
  await github.rest.repos.createCommitStatus({
    ...repo, sha: head, context: GATE, state: passed ? 'success' : 'failure',
    description: description(pr),
    target_url: 'https://github.com/' + repo.owner + '/' + repo.repo + '/actions/runs/' + context.runId,
  });
}

module.exports = {legacy, result, shouldRun, publish};
