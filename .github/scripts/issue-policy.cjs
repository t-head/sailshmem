/*
 * Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

'use strict';

const modules = require('../review-modules.json');
const FALLBACK = 341341178; // snowdrift-zw
const LABEL = 'needs-title';

function validTitle(title) {
  return /^\[(Bug|Feature|Task|Question)\]: +\S/u.test(title);
}

function ownerId(body) {
  const field = /^### Affected module or path[ \t]*\r?\n\s*([^\r\n]+)/im.exec(body || '');
  const area = field?.[1].trim().replace(/^\.\//, '');
  if (!area || area.length > 512) return FALLBACK;
  if (Object.hasOwn(modules, area)) return modules[area].maintainer;
  const owners = new Set(Object.values(modules)
    .filter(spec => spec.paths.some(pattern => new RegExp(pattern).test(area)))
    .map(spec => spec.maintainer));
  return owners.size === 1 ? [...owners][0] : FALLBACK;
}

async function assign(github, params, id) {
  // Only resolve IDs from the roster. Never use user-supplied text as a login.
  for (const account_id of new Set([id, FALLBACK])) {
    try {
      const {data: account} = await github.request('GET /user/{account_id}', {account_id});
      if (account.id !== account_id || account.type !== 'User') continue;
      const {data: current} = await github.rest.issues.get(params);
      if (current.state !== 'open' || current.assignees.length) return;
      const {data: updated} = await github.rest.issues.addAssignees({...params, assignees: [account.login]});
      // GitHub can silently ignore a user who is not assignable.
      if (updated.assignees.length) return;
    } catch (error) {
      if (![404, 422].includes(error.status) || account_id === FALLBACK) throw error;
    }
  }
  throw new Error('Unable to assign the issue to the module maintainer or fallback owner.');
}

async function triage(github, context, core) {
  const params = {...context.repo, issue_number: context.payload.issue.number};
  const {data: issue} = await github.rest.issues.get(params);
  if (issue.pull_request) return;
  const valid = validTitle(issue.title);
  const marked = issue.labels.some(label => label.name === LABEL);
  if (!valid) {
    core.setFailed('Use [Bug]:, [Feature]:, [Task]: or [Question]: followed by a space and a summary.');
    if (!marked) await github.rest.issues.addLabels({...params, labels: [LABEL]});
  } else if (marked) {
    await github.rest.issues.removeLabel({...params, name: LABEL});
  }
  if (issue.state === 'open' && !issue.assignees.length) await assign(github, params, ownerId(issue.body));
}

function key(name, number) {
  return name.toLowerCase() + '#' + number;
}

// Include both the Development sidebar and plain references accepted by the
// organization check. A valid sidebar link must not hide a second bad title.
async function links(github, repo, pr) {
  const found = new Map();
  let after = null;
  do {
    const {repository} = await github.graphql(
      'query($owner:String!, $repo:String!, $number:Int!, $after:String) {' +
      ' repository(owner:$owner,name:$repo) { pullRequest(number:$number) {' +
      ' headRefOid closingIssuesReferences(first:100,after:$after) {' +
      ' nodes {number title state repository {nameWithOwner}} pageInfo {hasNextPage endCursor}' +
      ' } } } }', {...repo, number: pr.number, after});
    const current = repository.pullRequest;
    if (current.headRefOid !== pr.head.sha) throw new Error('The pull request changed.');
    const {nodes, pageInfo} = current.closingIssuesReferences;
    for (const issue of nodes) found.set(key(issue.repository.nameWithOwner, issue.number), issue);
    after = pageInfo.hasNextPage ? pageInfo.endCursor : null;
  } while (after);

  const body = (pr.body || '').replace(/<!--[\s\S]*?-->/g, ' ');
  const ref = /(?:^|[^\w./#-])(?:https?:\/\/github\.com\/([\w.-]+\/[\w.-]+)\/issues\/|(?:([\w.-]+\/[\w.-]+))?#)(\d+)/gi;
  for (const [, url, shorthand, digits] of body.matchAll(ref)) {
    const name = url || shorthand || repo.owner + '/' + repo.repo;
    const number = Number(digits);
    if (!Number.isSafeInteger(number) || !number) continue;
    const id = key(name, number);
    if (!found.has(id)) found.set(id, null);
  }
  return found;
}

async function issueProblem(github, repo, pr) {
  const refs = await links(github, repo, pr);
  // Bound REST work in the shared review queue. Never approve a partial scan.
  if ([...refs.values()].filter(issue => !issue).length > 100) {
    return 'Too many issue references to verify. Reduce the references in the PR description.';
  }
  let open = false;
  for (const [id, linked] of refs) {
    let issue = linked;
    if (!issue) {
      const [owner, name, number] = id.split(/[/#]/);
      try {
        const response = await github.rest.issues.get({owner, repo: name, issue_number: Number(number)});
        issue = response.data;
      } catch (error) {
        if (error.status === 404) continue;
        throw error;
      }
    }
    if (issue.pull_request || issue.state.toLowerCase() !== 'open') continue;
    if (!validTitle(issue.title)) return ('Fix the issue title prefix for ' + id).slice(0, 140);
    open = true;
  }
  if (!open) return 'Link an open issue with a valid title in the PR description or sidebar';
}

module.exports = {validTitle, ownerId, triage, links, key, issueProblem};
