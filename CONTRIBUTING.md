# Contributing to sailSHMEM

Thank you for your interest in contributing to sailSHMEM! We appreciate the time and effort you're putting into helping improve the library. This document will help guide you through the contribution process.

## Before You Start

To help ensure your contribution can be accepted smoothly:

- **Open an issue first** for significant changes or new features. This allows us to discuss the approach before you invest significant time.
- **Search existing issues** before opening one. If you can reproduce a reported bug, add your version, reproducer, or observations to that issue.
- **Ask questions** if you're unsure about anything. We're happy to help!

## Opening an Issue

Choose the [issue form](.github/ISSUE_TEMPLATE/) that fits your report. Use the bug report form for performance regressions. Give the issue a title that identifies the affected operation and the symptom or goal.

Start the title with `[Bug]:`, `[Feature]:`, `[Task]:` or `[Question]:`, followed by a space and a short summary. For example, `[Bug]: The build fails with a custom install path`. This applies to issues created through the web, CLI and API. The issue workflow marks an invalid title with `needs-title` and removes the label when you correct it.

If you know the affected area, enter one [module key](.github/review-modules.json) or a repository-relative file path in **Affected module or path**. For example, `build` and `CMakeLists.txt` both select the build maintainer. The workflow preserves existing assignees. It assigns an unclaimed issue to the matching maintainer, or to `snowdrift-zw` if the area is missing or ambiguous or the maintainer is unavailable.

### What to include

- **Bug report.** Describe what you expected, what happened, and the smallest example or command that shows the problem. Include the sailSHMEM release or commit, SDK version, and the first relevant error. For a communication failure, include the transport, node count, and number of processing elements (PEs) per node. If the failure is intermittent, say how often it occurs.
- **Performance regression.** Include the benchmark command, operation, and message sizes. Identify the baseline and affected versions or configurations. Give both sets of measurements with units and note any differences in the setup.
- **Feature request.** Describe the use case, what limits you today, and what result would meet your needs. For substantial proposals, see [New Features](#new-features).
- **Usage question.** State what you are trying to do, what you have tried, and where you got stuck.
- **Maintenance task.** Describe the work, how to verify completion, and any related issues.

## Getting Started

1. **Fork the Repository**: Fork the sailSHMEM repository and clone your fork locally.

2. **Create a Branch**: Create a feature branch for your work.
   ```bash
   git checkout -b <my-feature-branch>
   ```

3. **Commit your Changes**: Commit and push into feature branch.
   ```bash
   git add <files-to-commit>
   git commit -s --message "<descriptive message, see below>"
   git push origin <my-feature-branch> --set-upstream
   ```

4. Open a pull request from your branch to the intended sailSHMEM target branch. See [Pull Request Guidelines](#pull-request-guidelines) for what to include.

## What We're Looking For

We welcome contributions in the following areas:

- **Bug fixes**: Reproducible bugs with clear fixes are always appreciated
- **Performance improvements**: Targeted optimizations, guarded by appropriate checks
- **Platform support**: Extending sailSHMEM to new platforms, network fabrics, or transport backends
- **Documentation**: Improvements to README, comments, or usage examples
- **Test coverage**: New tests that exercise existing functionality

## Making Your Contribution Successful

To help us review and integrate your contribution efficiently:

### Scope and Focus
- Keep changes focused on a single issue or feature
- Break large changes into smaller, reviewable pieces when possible
- Avoid mixing unrelated changes (e.g., bug fix + formatting changes) in one PR

### Quality Standards
- Ensure your code compiles without warnings
- Test thoroughly on relevant hardware configurations
- Performance claims should be backed by measurements
- Public API changes require discussion (see below)

### Common Challenges

Some types of contributions require extra discussion before we can accept them:

- **Public API changes**: sailSHMEM's API stability is important to users. If your contribution changes public APIs, please open an issue to discuss the design first. We need to ensure backward compatibility and consistency with the OpenSHMEM specification.

- **Architecture-specific code**: sailSHMEM supports specific PPU architectures and network configurations. Contributions targeting unsupported architectures may not be accepted unless there's a clear plan for ongoing maintenance.

- **Transport-layer changes**: sailSHMEM supports multiple transport backends (IBRC, IBGDA, IBDevX, UCX, libfabric). Changes to transport modules should be tested across applicable configurations.

- **Workarounds for external issues**: If a change works around a problem in another component (drivers, libraries, frameworks), we may need to address it differently. Let's discuss the root cause first.

- **Incomplete implementations**: Partial features or fixes that don't fully address the problem are difficult to maintain. If you need help completing an implementation, let us know.

## New Features

If you're proposing a substantial new feature (e.g., new collective operations, transport mechanisms, algorithms, or significant architectural changes), we follow a more structured process:

1. **Open an issue** describing the feature and use case
2. **Discussion phase**: We'll discuss whether it fits sailSHMEM's direction
3. **Document Design**: Document the proposed architecture, a testing and validation plan, and any known performance impact
4. **Review**: The design will be reviewed by sailSHMEM maintainers
5. **Implementation**: We recommend waiting until the review has concluded. Once there's mutual agreement on the approach, proceed with implementation
6. **Pull request**: Submit your PR referencing the original issue and design doc

## Code Style

### General Guidelines
- Use clang-format for C/C++/HG code (configuration in `.clang-format`)
- Use yapf for Python code
- Follow the existing style in files you're modifying

### Return Codes
- sailSHMEM functions should return an `int` status code
- All function calls should be guarded by `NVSHMEMI_NZ_ERROR_JMP` or similar macro
- All HGGC calls should be guarded with `HG_CHECK` or equivalent

### Comments and Documentation
- Write clear comments for complex algorithms
- Document assumptions and invariants
- Explain "why" not just "what" for non-obvious code

### Copyright Header
- This project accepts contributions under the Apache 2.0 license. For new files, use the following header:

```
/*
 * Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */
```

- For modifications to existing files from NVSHMEM, add the T-Head modification line:

```
/*
 * Copyright (c) 2016-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */
```

## Pull Request Guidelines

### Before Submitting

1. Rebase your branch on the latest target branch and resolve any conflicts.
2. For code changes, follow the [build instructions](README.md) and check that the build completes without warnings.
3. Choose tests that exercise the change. See the [host regression tests](hosttest/README.md), [functional and integration tests](test/README.md), and [performance benchmarks](perftest/README.md).

### PR Title and Description

Use a title that summarizes the change. A prefix such as `fix:`, `feat:`, or `docs:` is optional. Fill in the applicable sections of the [PR template](.github/pull_request_template.md).

- **Summary and impact.** Explain the problem, how the change addresses it, and what users will observe. For a breaking change, describe how callers should adapt.
- **Related issues.** Link at least one open issue in the PR description, outside the template comments. Use `Refs #123` for related or partial work and `Closes #123` when merging the PR should close the issue. Replace `123` with the actual issue number.
- **Issue titles.** Every linked open issue must follow the [title format](#opening-an-issue). The required review gate checks the PR description and the Development sidebar. Correct the title or update the link if the check is blocked.
- **Validation.** List the commands you ran and their results. For communication tests, include the transport and PE layout you exercised. Mention relevant configurations you could not test.
- **Performance.** For a performance claim, include before-and-after results with units, measured with the same benchmark command, message sizes, and PE layout.

### Commit Messages
- Use imperative mood: "Add feature" not "Added feature"
- First line: brief summary (50 chars or less)
- Second line blank
- Detailed explanation including the problem, solution, and any limitations
- Reference issue numbers where applicable

### Signed Commits
All commits must be signed off to certify you have the right to submit the code:
```bash
git commit -s -m "Your commit message"
```
This adds: `Signed-off-by: Your Name <your@email.com>`

Use the same name and email for the commit author and the sign-off.

This certifies your agreement with the Developer Certificate of Origin (DCO).

## Developer Certificate of Origin

```
Developer Certificate of Origin
Version 1.1

Copyright (C) 2004, 2006 The Linux Foundation and its contributors.

Everyone is permitted to copy and distribute verbatim copies of this
license document, but changing it is not allowed.


Developer's Certificate of Origin 1.1

By making a contribution to this project, I certify that:

(a) The contribution was created in whole or in part by me and I
    have the right to submit it under the open source license
    indicated in the file; or

(b) The contribution is based upon previous work that, to the best
    of my knowledge, is covered under an appropriate open source
    license and I have the right under that license to submit that
    work with modifications, whether created in whole or in part
    by me, under the same open source license (unless I am
    permitted to submit under a different license), as indicated
    in the file; or

(c) The contribution was provided directly to me by some other
    person who certified (a), (b) or (c) and I have not modified
    it.

(d) I understand and agree that this project and the contribution
    are public and that a record of the contribution (including all
    personal information I submit with it, including my sign-off) is
    maintained indefinitely and may be redistributed consistent with
    this project or the open source license(s) involved.
```

## Code Review Process

See the [module review policy](.github/review-policy.md) for reviewer assignment,
current-commit approval, and CI requirements.

After you submit a PR:

1. **Maintainer review**: sailSHMEM engineers will review your code
2. **Discussion**: We may ask questions or request changes
3. **Iteration**: Address feedback and update your PR
4. **Approval**: Once approved, we'll merge your contribution

Please be patient during review. We aim to provide initial feedback within a week.

## Getting Help

If you need help at any stage:
- Comment on your issue or PR
- Ask questions in GitHub Issues
- Refer to the [sailSHMEM README](README.md)
- Contact us at sail.support@thead.com
