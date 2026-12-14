# Module review

When a PR targeting `main` or `release/**` becomes ready, the workflow
classifies it from the changed paths in [the module roster](review-modules.json).
It invites the primary module Maintainer and rotates through one Reviewer per
selected module, up to two modules. Rotation skips the author and Reviewers
without write access. If a needed Maintainer or Reviewer lacks access, the
gate waits for an eligible account. An existing classification survives later
pushes. Retargeting the PR to a different branch starts a new classification. Manage additional
requests and cancellations in the **Reviewers** sidebar.

**PCCL Review Gate** requires every invited roster member to approve the
current commit. The minimum coverage is two distinct roster members, including
an invited Maintainer from any module. An eligible author who maintains an
affected module covers the Maintainer slot. At least one other member must
approve. Reviewers who only approved an older commit are invited again. For a
stalled gate, run **Refresh sailSHMEM
review gate** on `main` with the PR number.

The trusted workflow reads GitHub review events and stores reviewer choices
and rotation on the separate `workflow/review` branch. Limit edits there to
the workflow and authorized maintainers. Use a separate head commit for each
open PR. The approval check requires the review notification workflow to be
deployed on the target branch and unchanged on the PR revision.

For PR check-in, authors with Write, Maintain, or Admin access can run CI
immediately from a branch in this repository. Other same-repository PRs wait
for human approval before building. Merge approval is checked independently.

After deployment, update an open test PR to include the deployed notification
workflow. Verify the invitations, current-commit approval, dismissal and
refresh after a push. Enable the **sailSHMEM module review** ruleset only once
the **PCCL Review Gate** status is visible and passing on that PR. The existing
**sailSHMEM Tests Gate** continues to provide the independent CI check.
