'use strict';

const {createHmac, timingSafeEqual} = require('node:crypto');
const modules = require('../review-modules.json');
const policy = require('./issue-policy.cjs');
const CHECK = 'sailSHMEM Review Gate';
const SIGNALS = ['.github/workflows/review-event.yml', '.github/workflows/review-event-backup.yml'];
const QUEUE_SIGNAL = '.github/workflows/review-queue-event.yml';
const STATE = 'workflow/review';
const ACTIONS_BOT_ID = 41898282;
const WRITE = new Set(['write', 'maintain', 'admin']);
const VERDICTS = new Set(['APPROVED', 'CHANGES_REQUESTED', 'DISMISSED']);
const MAINTAINERS = new Set(Object.values(modules).map(spec => spec.maintainer));
const SUMMARY = '<!-- sailshmem-module-summary -->';

function identify(context) {
  const {eventName, payload} = context;
  let number;
  if (eventName === 'pull_request_target') {
    number = payload.pull_request.number;
  } else if (eventName === 'workflow_dispatch' && context.ref === 'refs/heads/main') {
    number = Number(payload.inputs.pr_number);
  } else if (eventName === 'workflow_run') {
    const run = payload.workflow_run;
    const title = /^sailSHMEM review for PR #(\d+)$/.exec(run.display_title);
    const path = run.path.split('@')[0];
    const review = SIGNALS.includes(path) && run.event === 'pull_request_review';
    const activity = path === SIGNALS[0] && run.event === 'pull_request_target';
    if ((!review && !activity) || run.repository.id !== payload.repository.id || !title) return;
    number = Number(title[1]);
    if (run.pull_requests.length && !run.pull_requests.some(pr => pr.number === number)) return;
  }
  return Number.isSafeInteger(number) && number > 0 ? number : undefined;
}

function supported(pr) {
  return pr.state === 'open' && !pr.draft &&
    (pr.base.ref === 'main' || pr.base.ref.startsWith('release/'));
}

async function queuedTarget(github, repo) {
  const result = await github.graphql(`
    query QueueEntry($owner: String!, $repo: String!) {
      repository(owner: $owner, name: $repo) {
        mergeQueue(branch: "main") {
          entries(first: 1) {
            nodes {
              headCommit { oid }
              pullRequest { number headRefOid }
            }
          }
        }
      }
    }`, repo);
  const entry = result.repository.mergeQueue?.entries.nodes[0];
  if (!entry?.headCommit?.oid) return;
  return {number: entry.pullRequest.number, head: entry.pullRequest.headRefOid, merge_sha: entry.headCommit.oid};
}

async function withQueueTarget(github, repo, selected) {
  if (!selected.length) return selected;
  const queued = await queuedTarget(github, repo);
  return queued && selected.some(target => target.number === queued.number) ?
    [...selected, queued] : selected;
}

function sameTarget(a, b) {
  return a?.number === b.number && a.head === b.head && a.merge_sha === b.merge_sha;
}

async function targets(github, context) {
  const {repo, eventName, payload} = context;
  if (eventName === 'issues' && payload.action === 'edited' && !payload.changes?.title) return [];
  if (['push', 'schedule', 'repository_dispatch', 'issues'].includes(eventName)) {
    const open = await github.paginate(github.rest.pulls.list, {...repo, state: 'open', per_page: 100});
    const selected = [];
    for (const pr of open.filter(supported)) {
      // Closing, deleting or transferring an issue may remove its sidebar link.
      // Refresh all open PRs in those cases, even if the link has disappeared.
      if (eventName === 'issues' && ['opened', 'edited', 'reopened'].includes(payload.action)) {
        const id = policy.key(payload.repository.full_name, payload.issue.number);
        try {
          if (!(await policy.links(github, repo, pr)).has(id)) continue;
        } catch {
          // Invalidate this PR and retry with its latest head in refresh().
          // A concurrent push must not prevent other PRs from being checked.
        }
      }
      selected.push({number: pr.number});
    }
    return withQueueTarget(github, repo, selected);
  }
  const run = payload.workflow_run;
  if (eventName === 'workflow_run' && run.event === 'merge_group') {
    const title = /^sailSHMEM merge check ([0-9a-f]{40})$/.exec(run.display_title);
    if (run.path.split('@')[0] !== QUEUE_SIGNAL || run.repository.id !== payload.repository.id ||
        title?.[1] !== run.head_sha) return [];
    const target = await queuedTarget(github, repo);
    return target?.merge_sha === run.head_sha ? [target] : [];
  }
  const number = identify(context);
  if (!number) return [];
  const {data: pr} = await github.rest.pulls.get({...repo, pull_number: number});
  if (!supported(pr)) return [];
  if (run?.event === 'pull_request_review' && !run.pull_requests.length &&
      (run.head_repository?.id !== pr.head.repo?.id || run.head_branch !== pr.head.ref)) return [];
  return withQueueTarget(github, repo, [{number}]);
}

function publisher(github, context) {
  const repo = context.repo;
  const url = `https://github.com/${repo.owner}/${repo.repo}/actions/runs/${context.runId}`;
  return async (sha, state, description) => {
    if (!/^[0-9a-f]{40}$/.test(sha)) throw new Error('Invalid status commit');
    const {data: statuses} = await github.rest.repos.listCommitStatusesForRef({
      ...repo, ref: sha, per_page: 100,
    });
    const last = statuses.find(status => status.context === CHECK && status.creator?.id === ACTIONS_BOT_ID);
    const invalidation = state === 'pending' && description === 'Checking module review requirements';
    if (last?.state === state && last.description === description &&
        (!invalidation || last.target_url === url)) return;
    const pendingRun = Number(last?.target_url?.match(/\/actions\/runs\/(\d+)$/)?.[1]);
    if (state === 'success' && last?.state === 'pending' &&
        last.description === 'Checking module review requirements' && pendingRun > context.runId) return;
    await github.rest.repos.createCommitStatus({
      ...repo, sha, state, description, context: CHECK, target_url: url,
    });
  };
}

async function invalidate(github, context, target, publish) {
  const {data: pr} = await github.rest.pulls.get({...context.repo, pull_number: target.number});
  if (supported(pr) && (!target.head || target.head === pr.head.sha)) {
    await publish(target.merge_sha || pr.head.sha, 'pending', 'Checking module review requirements');
  }
}

function isGitHubPath(path) {
  return path?.startsWith('.github/');
}

function classify(files, {excludeGitHub = false} = {}) {
  const patterns = Object.entries(modules).map(([module, spec]) =>
    [module, spec.paths.map(pattern => new RegExp(pattern))]);
  const counts = new Map();
  for (const {filename, previous_filename} of files) {
    const paths = [filename, previous_filename].filter(path =>
      path && !(excludeGitHub && isGitHubPath(path)));
    if (!paths.length) continue;
    const matched = patterns.filter(([, rules]) => rules.some(rule => paths.some(path => rule.test(path))));
    for (const [module] of matched.length ? matched : [['other']]) {
      counts.set(module, (counts.get(module) || 0) + 1);
    }
  }
  return [...counts].sort(([a, ac], [b, bc]) => bc - ac || a.localeCompare(b))
    .map(([module]) => module);
}

function reviewPlan(files) {
  // Keep ownership and maintainer credit based on the full change.
  const affected = classify(files);
  const touchesGitHub = files.some(({filename, previous_filename}) =>
    isGitHubPath(filename) || isGitHubPath(previous_filename));
  if (!touchesGitHub) return {affected, reviewerModules: affected.slice(0, 2)};

  // Reserve one slot for the check-in rotation. Rank the other slot using
  // only paths outside .github, including either side of a rename.
  const outside = classify(files, {excludeGitHub: true});
  const reviewerModules = ['checkin', ...outside.filter(module => module !== 'checkin')];
  return {affected, reviewerModules: reviewerModules.slice(0, 2)};
}

function rotations(candidates, previous, author) {
  const start = candidates.indexOf(previous) + 1;
  return [...candidates.slice(start), ...candidates.slice(0, start)].filter(id => id !== author);
}

function invitations(events, pending) {
  const requested = new Set();
  const cancelled = new Set();
  const invitationEvents = events.filter(event =>
    event.requested_reviewer?.type === 'User' &&
    (event.event === 'review_requested' || event.event === 'review_request_removed'));
  for (const event of invitationEvents.sort((a, b) => a.created_at.localeCompare(b.created_at) || a.id - b.id)) {
    const id = event.requested_reviewer.id;
    if (event.event === 'review_requested') {
      requested.add(id);
      cancelled.delete(id);
    } else {
      requested.delete(id);
      cancelled.add(id);
    }
  }
  for (const user of pending) {
    if (user.type === 'User') {
      requested.add(user.id);
      cancelled.delete(user.id);
    }
  }
  return {requested, cancelled};
}

function latestReviews(reviews, events = []) {
  // A push and a manual dismissal both produce DISMISSED reviews. Only the
  // former identifies a dismissing commit on the matching timeline event.
  const stale = new Set();
  for (const {event, dismissed_review: review} of events) {
    if (event === 'review_dismissed' && Number.isSafeInteger(review?.review_id) && review.review_id > 0 &&
        String(review.state).toUpperCase() === 'APPROVED' && /^[0-9a-f]{40}$/.test(review.dismissal_commit_id)) {
      stale.add(review.review_id);
    }
  }
  const decisions = new Map();
  const ordered = [...reviews].sort((a, b) =>
    (a.submitted_at || '').localeCompare(b.submitted_at || '') || a.id - b.id);
  for (const review of ordered) {
    if (review.user?.type !== 'User' || !VERDICTS.has(review.state)) continue;
    const id = review.user.id;
    if (review.state === 'DISMISSED' && stale.has(review.id)) {
      decisions.set(id, {...review, state: 'RETAINED'});
    } else if (review.state !== 'DISMISSED' || decisions.get(id)?.state !== 'CHANGES_REQUESTED') {
      // Dismissing one review cannot clear a separate, outstanding request.
      decisions.set(id, review);
    }
  }
  return decisions;
}

function verdict(record, author, eligible, decisions, sha) {
  const authorCredit = eligible.has(author) &&
    record.affected.some(module => modules[module]?.maintainer === author);
  const current = new Set();
  const retained = new Set();
  const changes = new Set();
  for (const [id, review] of decisions) {
    if (id === author || !eligible.has(id)) continue;
    if (review.state === 'CHANGES_REQUESTED') changes.add(id);
    if (!/^[0-9a-f]{40}$/.test(review.commit_id)) continue;
    if (review.state === 'APPROVED' && review.commit_id === sha) {
      current.add(id);
    } else if (review.commit_id !== sha &&
               (review.state === 'APPROVED' || review.state === 'RETAINED')) {
      retained.add(id);
    }
  }

  const isMaintainer = id => MAINTAINERS.has(id);
  const needsHead = authorCredit ? !current.size : ![...current].some(isMaintainer);
  const count = current.size + retained.size + Number(authorCredit);
  const needsSecond = !authorCredit && count < 2 && [...current, ...retained].every(isMaintainer);
  let reason = null;
  if (changes.size) reason = 'Resolve outstanding requests for changes';
  else if (needsHead && authorCredit) reason = 'Waiting for a member to approve the current commit';
  else if (needsHead && !count) reason = 'Waiting for a Maintainer and one other member to approve';
  else if (needsHead) reason = 'Waiting for a Maintainer to approve the current commit';
  else if (count < 2) reason = 'Waiting for one other module member to approve';
  const canVerify = id => needsHead && (authorCredit || isMaintainer(id));
  return {authorCredit, current, retained, changes, canVerify, needsSecond, reason};
}

function reviewSummary(record, author, eligible, invited, decisions, sha, result) {
  const {authorCredit, current, retained, changes, canVerify, reason} = result;
  const [primary, ...others] = record.affected;
  const lines = [SUMMARY, '', '### Module review', '',
    `**Primary module** \`${primary}\` · **Commit** \`${sha.slice(0, 12)}\``];
  if (others.length) lines.push('', '**Other affected modules** ' + others.map(m => `\`${m}\``).join(', '));
  lines.push('', '| Member | Assignment | Review |', '| --- | --- | --- |');
  if (authorCredit) lines.push(`| \`@${eligible.get(author)}\` | Maintainer | Author credit |`);
  const participants = new Set([...invited, ...current, ...retained, ...changes]);
  for (const id of participants) {
    if (!eligible.has(id)) continue;
    // Older assignments only recorded the invited IDs. Show matching roles
    // without reclassifying a PR or advancing the rotation.
    const assigned = record.chosen ?
      Object.keys(record.chosen).filter(module => record.chosen[module] === id) :
      record.affected.filter(module => modules[module]?.reviewers.includes(id));
    let role = MAINTAINERS.has(id) ? 'Maintainer' : 'Reviewer';
    if (!invited.has(id)) role += ' (volunteer)';
    else if (modules[primary]?.maintainer === id) role += ' · ' + primary;
    else if (assigned.length) {
      role = 'Reviewer · ' + assigned.join(', ');
      if (MAINTAINERS.has(id)) role += ' (also a Maintainer)';
    }

    let status = result.needsSecond ? 'Can provide the second approval' : 'Optional';
    if (changes.has(id)) status = 'Changes requested';
    else if (current.has(id)) status = 'Approved current commit';
    else if (retained.has(id)) status = 'Retained from \`' + decisions.get(id).commit_id.slice(0, 12) + '\`';
    if (canVerify(id) && !changes.has(id)) {
      status = (retained.has(id) ? status + ' · ' : '') + 'Can verify current commit';
    }
    lines.push(`| \`@${eligible.get(id)}\` | ${role} | ${status} |`);
  }
  lines.push('', `**Approvals** ${reason || 'Review requirements met'}.`);
  return lines.join('\n');
}

async function updateSummary(github, repo, pr, events, body) {
  const previous = events.find(event => event.event === 'commented' &&
    event.user?.id === ACTIONS_BOT_ID && event.body?.startsWith(SUMMARY));
  if (previous?.body.replace(/\r\n/g, '\n') === body) return;
  const {data: latest} = await github.rest.pulls.get({...repo, pull_number: pr.number});
  if (!samePR(pr, latest)) return;
  if (previous) {
    await github.rest.issues.updateComment({...repo, comment_id: previous.id, body});
  } else {
    await github.rest.issues.createComment({...repo, issue_number: pr.number, body});
  }
}

function authenticate(path, data, key) {
  return createHmac('sha256', key).update(path).update('\n').update(JSON.stringify(data)).digest('hex');
}

function signedState(path, record, key) {
  const {data, signature} = record;
  if (!/^[0-9a-f]{64}$/.test(signature) ||
      !timingSafeEqual(Buffer.from(signature, 'hex'), Buffer.from(authenticate(path, data, key), 'hex'))) {
    throw new Error('Review state authentication failed');
  }
  return data;
}

async function readState(github, repo, number, key) {
  let revision;
  const path = `assignments/${number}.json`;
  try {
    const ref = await github.rest.git.getRef({...repo, ref: `heads/${STATE}`});
    revision = ref.data.object.sha;
  } catch (error) {
    if (error.status === 404) return {path, rotation: {}};
    throw error;
  }
  async function read(path, optional = false) {
    try {
      const {data} = await github.rest.repos.getContent({...repo, ref: revision, path});
      if (data.encoding !== 'base64') throw new Error('Invalid review state');
      return signedState(path, JSON.parse(Buffer.from(data.content, 'base64').toString()), key);
    } catch (error) {
      if (optional && error.status === 404) return;
      throw error;
    }
  }
  const [record, rotation] = await Promise.all([read(path, true), read('rotation.json')]);
  return {path, revision, record, rotation};
}

async function saveState(github, repo, number, state, key) {
  const {path, revision, record, rotation} = state;
  const tree = [[path, record], ['rotation.json', rotation]].map(([path, data]) => ({
    path, mode: '100644', type: 'blob',
    content: JSON.stringify({data, signature: authenticate(path, data, key)}, null, 2) + '\n',
  }));
  const base = revision && (await github.rest.git.getCommit({...repo, commit_sha: revision})).data.tree.sha;
  const {data: created} = await github.rest.git.createTree({...repo, tree, ...(base && {base_tree: base})});
  const {data: commit} = await github.rest.git.createCommit({
    ...repo, message: `Review assignments for PR #${number}`, tree: created.sha,
    parents: revision ? [revision] : [],
  });
  if (revision) {
    await github.rest.git.updateRef({...repo, ref: `heads/${STATE}`, sha: commit.sha, force: false});
  } else {
    await github.rest.git.createRef({...repo, ref: `refs/heads/${STATE}`, sha: commit.sha});
  }
}

function samePR(a, b) {
  return b.state === 'open' && !b.draft && a.head.sha === b.head.sha &&
    a.base.ref === b.base.ref && a.body === b.body;
}

async function refresh(github, context, core, target, publish, stateKey) {
  const repo = context.repo;
  if (`${repo.owner}/${repo.repo}` !== 't-head/sailshmem') return;
  const {number, merge_sha: mergeSha, head} = target;
  const params = {...repo, pull_number: number};
  const {data: pr} = await github.rest.pulls.get(params);
  if (!supported(pr) || (head && head !== pr.head.sha)) return;

  const sha = pr.head.sha;
  const author = pr.user.id;
  const status = (state, description) => publish(mergeSha || sha, state, description);
  const hold = description => status(mergeSha ? 'failure' : 'pending', description);
  let operation = 'check for shared head commits';
  try {
    if (!stateKey) {
      operation = 'load the review state signing key';
      throw new Error('Review state signing key is required');
    }
    if (mergeSha && !sameTarget(await queuedTarget(github, repo), target)) return;
    const open = await github.paginate(github.rest.pulls.list, {...repo, state: 'open', per_page: 100});
    if (open.some(other => other.number !== number && other.head.sha === sha)) {
      await hold('Use a distinct head commit for each open pull request');
      return;
    }
    const eligible = new Map();
    async function user(id) {
      if (!eligible.has(id)) {
        let account;
        try {
          const response = await github.request('GET /user/{account_id}', {account_id: id});
          account = response.data;
        } catch (error) {
          if (error.status !== 404) throw error;
          eligible.set(id, null);
          return null;
        }
        if (account.id !== id || account.type !== 'User') return null;
        const {data: permission} = await github.rest.repos.getCollaboratorPermissionLevel({
          ...repo, username: account.login,
        });
        eligible.set(id, WRITE.has(permission.permission) ? account.login : null);
      }
      return eligible.get(id);
    }

    operation = 'read the saved reviewer assignments';
    const state = await readState(github, repo, number, stateKey);
    if (!state.record || state.record.base !== pr.base.ref) {
      if (mergeSha) {
        await hold('Refresh module assignments on the pull request before queueing');
        return;
      }
      operation = 'classify changed paths and select reviewers';
      const files = await github.paginate(github.rest.pulls.listFiles, {...params, per_page: 100});
      if (!files.length || files.length !== pr.changed_files ||
          !samePR(pr, (await github.rest.pulls.get(params)).data)) {
        throw new Error('The PR changed or GitHub did not return the complete file list');
      }
      const {affected, reviewerModules} = reviewPlan(files);
      const owner = modules[affected[0]].maintainer;
      const defaults = owner === author ? [] : [owner];
      if (!await user(owner)) {
        await hold('The primary module maintainer needs repository Write access');
        return;
      }
      const chosen = {};
      for (const module of reviewerModules) {
        const candidates = rotations(modules[module].reviewers, state.rotation[module], author);
        for (const candidate of candidates) {
          if (await user(candidate)) {
            chosen[module] = candidate;
            defaults.push(candidate);
            break;
          }
        }
        if (candidates.length && !chosen[module]) {
          await hold('A module reviewer needs repository Write access');
          return;
        }
      }
      state.record = {base: pr.base.ref, affected, defaults: [...new Set(defaults)], chosen};
      state.rotation = {...state.rotation, ...chosen};
      operation = 'save reviewer assignments';
      await saveState(github, repo, number, state, stateKey);
    }

    const {record} = state;
    operation = 'read invitations and current reviews';
    const [events, reviews] = await Promise.all([
      github.paginate(github.rest.issues.listEventsForTimeline, {...repo, issue_number: number, per_page: 100}),
      github.paginate(github.rest.pulls.listReviews, {...params, per_page: 100}),
    ]);
    const {data: current} = await github.rest.pulls.get(params);
    if (!samePR(pr, current)) return;
    const {requested, cancelled} = invitations(events, current.requested_reviewers);
    const members = new Set(Object.values(modules).flatMap(spec => [spec.maintainer, ...spec.reviewers]));
    const invited = new Set([...requested, ...record.defaults].filter(id =>
      members.has(id) && id !== author && !cancelled.has(id)));
    const decisions = latestReviews(reviews, events);
    operation = 'verify reviewer permissions';
    const voters = new Map();
    for (const id of new Set([...invited, ...decisions.keys(), author])) {
      if (!members.has(id)) continue;
      const login = await user(id);
      if (login) voters.set(id, login);
    }
    const result = verdict(record, author, voters, decisions, sha);
    const pending = new Set(current.requested_reviewers.map(reviewer => reviewer.id));
    const requests = [];
    for (const id of invited) {
      if (!voters.has(id) || pending.has(id)) continue;
      const firstRequest = record.defaults.includes(id) && !requested.has(id) && !decisions.has(id);
      const oldReview = decisions.has(id) && decisions.get(id).commit_id !== sha;
      if (firstRequest || (result.reason && oldReview && (!result.retained.has(id) || result.canVerify(id)))) {
        requests.push(voters.get(id));
      }
    }
    if (requests.length && !mergeSha) {
      operation = 'request reviews';
      if (!samePR(pr, (await github.rest.pulls.get(params)).data)) return;
      await github.rest.pulls.requestReviewers({...params, reviewers: requests});
    }
    try {
      const body = reviewSummary(record, author, voters, invited, decisions, sha, result);
      if (!mergeSha) await updateSummary(github, repo, current, events, body);
      await core.summary.addRaw(body).write();
    } catch {
      core.warning('Unable to update the module review summary. The next refresh will retry.');
    }
    operation = 'verify linked issue titles';
    const issueError = await policy.issueProblem(github, repo, current);
    if (issueError || result.reason) {
      await hold(issueError || result.reason);
      return;
    }

    // At least one unchanged relay must forward future review changes.
    operation = 'verify the review notification workflow';
    async function readSignal(path, ref) {
      try {
        return (await github.rest.repos.getContent({...repo, path, ref})).data.sha;
      } catch (error) {
        if (error.status !== 404) throw error;
      }
    }
    const signals = await Promise.all(SIGNALS.map(path => Promise.all([
      readSignal(path, pr.base.ref), readSignal(path, sha),
    ])));
    if (!signals.some(([trusted]) => trusted)) {
      await hold('Install the review notification workflows on the target branch');
      return;
    }
    if (!signals.some(([trusted, proposed]) => trusted && trusted === proposed)) {
      await hold('Keep at least one deployed review signal unchanged');
      return;
    }
    if (mergeSha && !sameTarget(await queuedTarget(github, repo), target)) return;
    if (samePR(pr, (await github.rest.pulls.get(params)).data)) {
      operation = 'publish the successful review status';
      await status('success', 'Linked issue titles and module approvals passed');
    }
  } catch (error) {
    const code = Number.isInteger(error.status) ? ` (GitHub HTTP ${error.status})` : '';
    core.setFailed(`Unable to ${operation}${code}.`);
    try {
      await status('error', 'Unable to verify module reviews; see workflow details');
    } catch (publishError) {
      const statusCode = Number.isInteger(publishError.status) ? ` (GitHub HTTP ${publishError.status})` : '';
      core.error(`Unable to publish the error status${statusCode}.`);
    }
  }
}

module.exports = {
  refresh, identify, classify, reviewPlan, rotations, invitations, latestReviews, verdict, targets, invalidate, publisher,
};
