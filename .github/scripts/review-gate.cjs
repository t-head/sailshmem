'use strict';

const modules = require('../review-modules.json');
const CHECK = 'PCCL Review Gate';
const SIGNAL = '.github/workflows/review-event.yml';
const STATE = 'workflow/review';
const WRITE = new Set(['write', 'maintain', 'admin']);
const VERDICTS = new Set(['APPROVED', 'CHANGES_REQUESTED', 'DISMISSED']);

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
    if (run.event !== 'pull_request_review' ||
        run.path.split('@')[0] !== SIGNAL || run.repository.id !== payload.repository.id || !title) return;
    number = Number(title[1]);
    if (run.pull_requests.length && !run.pull_requests.some(pr => pr.number === number)) return;
  }
  return Number.isSafeInteger(number) && number > 0 ? number : undefined;
}

function classify(files) {
  const patterns = Object.entries(modules).map(([module, spec]) =>
    [module, spec.paths.map(pattern => new RegExp(pattern))]);
  const counts = new Map();
  for (const {filename, previous_filename} of files) {
    const paths = [filename, previous_filename].filter(Boolean);
    const matched = patterns.filter(([, rules]) => rules.some(rule => paths.some(path => rule.test(path))));
    for (const [module] of matched.length ? matched : [['other']]) {
      counts.set(module, (counts.get(module) || 0) + 1);
    }
  }
  return [...counts].sort(([a, ac], [b, bc]) => bc - ac || a.localeCompare(b))
    .map(([module]) => module);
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

function latestReviews(reviews) {
  const decisions = new Map();
  const ordered = [...reviews].sort((a, b) =>
    (a.submitted_at || '').localeCompare(b.submitted_at || '') || a.id - b.id);
  for (const review of ordered) {
    if (review.user?.type === 'User' && VERDICTS.has(review.state)) {
      decisions.set(review.user.id, review);
    }
  }
  return decisions;
}

function verdict(record, author, eligible, required, decisions, sha) {
  const authorCredit = eligible.has(author) &&
    record.affected.some(module => modules[module]?.maintainer === author);
  const maintainers = new Set(Object.values(modules).map(spec => spec.maintainer));
  if (!required.size || required.size + Number(authorCredit) < 2) {
    return 'Invite enough listed reviewers for two-person coverage';
  }
  if (!authorCredit && ![...required].some(id => maintainers.has(id) && eligible.has(id))) {
    return 'Invite an eligible module maintainer';
  }
  if ([...required].some(id => !eligible.has(id))) {
    return 'An invited reviewer needs repository Write access';
  }
  const missing = [...required].filter(id =>
    decisions.get(id)?.state !== 'APPROVED' || decisions.get(id).commit_id !== sha);
  return missing.length ? `Waiting for ${missing.length} current-commit approval(s)` : null;
}

async function readState(github, repo, number) {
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
      return JSON.parse(Buffer.from(data.content, 'base64').toString());
    } catch (error) {
      if (optional && error.status === 404) return;
      throw error;
    }
  }
  const [record, rotation] = await Promise.all([read(path, true), read('rotation.json')]);
  return {path, revision, record, rotation};
}

async function saveState(github, repo, number, state) {
  const {path, revision, record, rotation} = state;
  const tree = [[path, record], ['rotation.json', rotation]].map(([path, data]) => ({
    path, mode: '100644', type: 'blob', content: JSON.stringify(data, null, 2) + '\n',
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
  return b.state === 'open' && !b.draft && a.head.sha === b.head.sha && a.base.ref === b.base.ref;
}

async function refresh(github, context, core) {
  const repo = context.repo;
  if (`${repo.owner}/${repo.repo}` !== 't-head/sailshmem') return;
  const number = identify(context);
  if (!number) return;
  const params = {...repo, pull_number: number};
  const {data: pr} = await github.rest.pulls.get(params);
  if (pr.state !== 'open' || pr.draft ||
      (pr.base.ref !== 'main' && !pr.base.ref.startsWith('release/'))) return;
  const run = context.payload.workflow_run;
  if (run && !run.pull_requests.length &&
      (run.head_repository?.id !== pr.head.repo?.id || run.head_branch !== pr.head.ref)) return;

  const sha = pr.head.sha;
  const author = pr.user.id;
  const url = `https://github.com/${repo.owner}/${repo.repo}/actions/runs/${context.runId}`;
  const status = (state, description) => github.rest.repos.createCommitStatus({
    ...repo, sha, state, context: CHECK, description, target_url: url,
  });
  let operation = 'publish the pending review status';
  try {
    await status('pending', 'Checking module review requirements');
    operation = 'check for shared head commits';
    const open = await github.paginate(github.rest.pulls.list, {...repo, state: 'open', per_page: 100});
    if (open.some(other => other.number !== number && other.head.sha === sha)) {
      await status('pending', 'Use a distinct head commit for each open pull request');
      return;
    }
    const eligible = new Map();
    async function user(id) {
      if (!eligible.has(id)) {
        const {data: account} = await github.request('GET /user/{account_id}', {account_id: id});
        if (account.id !== id || account.type !== 'User') return null;
        const {data: permission} = await github.rest.repos.getCollaboratorPermissionLevel({
          ...repo, username: account.login,
        });
        eligible.set(id, WRITE.has(permission.permission) ? account.login : null);
      }
      return eligible.get(id);
    }

    operation = 'read the saved reviewer assignments';
    const state = await readState(github, repo, number);
    if (!state.record || state.record.base !== pr.base.ref) {
      operation = 'classify changed paths and select reviewers';
      const files = await github.paginate(github.rest.pulls.listFiles, {...params, per_page: 100});
      if (!files.length || files.length !== pr.changed_files ||
          !samePR(pr, (await github.rest.pulls.get(params)).data)) {
        throw new Error('The PR changed or GitHub did not return the complete file list');
      }
      const affected = classify(files);
      const primary = affected.slice(0, 2);
      const owner = modules[primary[0]].maintainer;
      const defaults = owner === author ? [] : [owner];
      if (!await user(owner)) {
        await status('pending', 'The primary module maintainer needs repository Write access');
        return;
      }
      const chosen = {};
      for (const module of primary) {
        const candidates = rotations(modules[module].reviewers, state.rotation[module], author);
        for (const candidate of candidates) {
          if (await user(candidate)) {
            chosen[module] = candidate;
            defaults.push(candidate);
            break;
          }
        }
        if (candidates.length && !chosen[module]) {
          await status('pending', 'A module reviewer needs repository Write access');
          return;
        }
      }
      state.record = {base: pr.base.ref, affected, defaults: [...new Set(defaults)]};
      state.rotation = {...state.rotation, ...chosen};
      operation = 'save reviewer assignments';
      await saveState(github, repo, number, state);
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
    const required = new Set([...requested, ...record.defaults].filter(id =>
      members.has(id) && id !== author && !cancelled.has(id)));
    const decisions = latestReviews(reviews);
    const pending = new Set(current.requested_reviewers.map(reviewer => reviewer.id));
    const requests = [];
    const eligibleIds = new Set();
    operation = 'verify reviewer permissions';
    for (const id of required) {
      const login = await user(id);
      if (!login) continue;
      eligibleIds.add(id);
      const firstRequest = record.defaults.includes(id) && !requested.has(id);
      const oldReview = decisions.has(id) && decisions.get(id).commit_id !== sha;
      if (!pending.has(id) && (firstRequest || oldReview)) requests.push(login);
    }
    if (requests.length) {
      operation = 'request reviews';
      if (!samePR(pr, (await github.rest.pulls.get(params)).data)) return;
      await github.rest.pulls.requestReviewers({...params, reviewers: requests});
    }
    if (members.has(author) && await user(author)) eligibleIds.add(author);
    const reason = verdict(record, author, eligibleIds, required, decisions, sha);
    await core.summary.addHeading('Module review').addRaw(record.affected.join(', ')).write();
    if (reason) {
      await status('pending', reason);
      return;
    }

    // Successful approvals rely on the unchanged signal to forward future dismissals.
    operation = 'verify the review notification workflow';
    async function readSignal(ref) {
      try {
        return await github.rest.repos.getContent({...repo, path: SIGNAL, ref});
      } catch (error) {
        if (error.status !== 404) throw error;
      }
    }
    const [trusted, proposed] = await Promise.all([
      readSignal(pr.base.ref),
      readSignal(sha),
    ]);
    if (!trusted) {
      await status('pending', 'Install the review notification workflow on the target branch');
      return;
    }
    if (trusted.data.sha !== proposed?.data.sha) {
      await status('pending', 'Update this branch to include the deployed review signal');
      return;
    }
    if (samePR(pr, (await github.rest.pulls.get(params)).data)) {
      operation = 'publish the successful review status';
      await status('success', 'All required module approvals are current');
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

module.exports = {refresh, identify, classify, rotations, invitations, latestReviews, verdict};
