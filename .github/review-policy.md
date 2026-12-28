# Module review

When a PR targeting `main` or `release/**` becomes ready, the workflow
classifies it from the changed paths in [the module roster](review-modules.json).
It invites the primary module Maintainer and rotates through one Reviewer per
selected module, up to two modules. Rotation skips the author and Reviewers
without write access. If a needed Maintainer or Reviewer lacks access, the
gate waits for an eligible account. An existing classification survives later
pushes. Retargeting the PR starts a new classification. Manage additional
requests and cancellations in the **Reviewers** sidebar.

**sailSHMEM Review Gate** requires approval of the current commit from two
distinct invited roster members with Write access, including a Maintainer
from any module. If the author has Write access and maintains an affected
module, the author covers the Maintainer slot and one other invited member
must approve.

For example, when a Maintainer and two Reviewers are invited, approval from
the Maintainer and either Reviewer is enough. An outstanding request for
changes from any eligible invitee still blocks the gate until that reviewer
approves or the review is dismissed. A new push requires fresh approvals.
Reviewers who only approved an older commit are invited again. For a stalled
gate, run **Refresh sailSHMEM review gate** on `main` with the PR number.

The trusted workflow resets the status when it receives a PR or review event,
before waiting for the reviewer assignment queue. Roster changes refresh open
PRs, and scheduled runs recheck repository access every 15 minutes. After an
access change, a maintainer can send the `review-eligibility-changed` repository
dispatch event for an immediate refresh.

The same gate also requires at least one open issue. It checks the
[title format](../CONTRIBUTING.md#opening-an-issue) of every open issue linked
in the Development sidebar or referenced in the PR description. It recognizes
`#123`, `owner/repo#123` and GitHub issue URLs outside HTML comments.
Closed issues and references to other PRs do not count. Local title changes,
closures and reopenings refresh affected PRs. For sidebar-only link changes
or updates in another repository, use the scheduled or manual refresh.
The separate organization link check may also need a rerun after a sidebar edit.

The workflow signs reviewer assignments and rotation stored on the
`workflow/review` branch. Use a separate head
commit for each open PR. To update a review notification workflow, change one
relay per PR. The other relay must match the target branch until the change
has merged.

For branches in this repository, CI starts immediately for authors with
Write, Maintain, or Admin access. Other same-repository PRs wait for human
approval before building. For a fork PR, a reviewer with Write, Maintain,
or Admin access must approve the current head commit, even if the author
has Write access. A new push needs a new approval. One qualifying approval
starts CI. The module review requirements for merging apply separately.

## Enabling the gate

The trusted workflow on `main` publishes the status using the built-in GitHub
Actions identity. Keep `statuses: write` scoped to the status-publishing jobs.
Workflows that run PR code use a read-only token. The required check trusts
the repository's GitHub Actions integration.
Set `REVIEW_GATE_STATE_KEY` in the `review-gate` environment as a randomly
generated 32-byte key for assignment state signing. Restrict the environment
to `main`.

Use an open PR that contains the deployed review relays to verify invitations,
current-commit approval, dismissal, and refresh after a push. Verify that the
status comes from GitHub Actions and select GitHub Actions as the expected
source for **sailSHMEM Review Gate** in the **sailSHMEM module review** ruleset.

### Optional merge queue

To enforce fresh approval checks on the merge candidate, configure a squash
merge queue on `main` with build concurrency and merge group size both set to
one. The gate checks the queued candidate against the PR's current reviews and
repository access. Review events also refresh the pending merge candidate.
Verify that each required organization check reports on merge-group commits,
along with **sailSHMEM Tests Gate** and **sailSHMEM Review Gate**,
before requiring the queue.
