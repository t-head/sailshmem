# sailSHMEM source sanity

`source-sanity.yml` follows the `t-head/pccl` **main** source-sanity worker
configuration at `c83b84012932617ce91ff15e944ea3e5c27d87a6`. Scope is
sailSHMEM's own check-in, not a release/package publishing pipeline.

| Build | Docker coverage | What runs |
| --- | --- | --- |
| HGGCRT 13 | PCCL `docker_release/ppu:sdk2.2.2-hggcrt3-ubuntu24.04-py312-20261210` + HPN SDK 2.1.3 | Build once; every worker restores this run's same archive and checks SHA-256 and source revision |

| Worker (one node) | Allocation | Reviewed cases |
| --- | ---: | --- |
| ZW-M890P / CX8 | 8 PPUs | 19 `sailSHMEM_shm_op_perf_plan_node1` cases |
| OAM-810E / EIC | 2 PPUs | 66 native `hggcrt13_test.sh` commands + 19 `sailSHMEM_810E_EIC_op_perf_plan_node1` cases |

Native coverage includes all atomic variants, device PUT/GET and host bandwidth
and latency modes from the upstream check-in. All single-node MPI commands use two
local ranks (including M890P cases whose **names** say `ranks_8`). Only the first
two distinct physical IDs in the worker allocation are exposed to those ranks.
The MPI control interface is bound at runtime; `bond0`/`bond1` are not assumed.
On M890P workers, the launcher excludes Open MPI's `memory/patcher` component:
with the same Open MPI 4.1.6 build, the benchmarks otherwise segfault during HGGC
module unload after printing their measurements. This worker setting does not
change the MPI libraries, the benchmark arguments, or the exit-status check.

**Two-node PR coverage:** both M890P/CX8 (RDMA SHM plan) and OAM-810E/EIC
run bandwidth and latency for `p`, `g`, `get` and `put` on **each** transport.
The `*-ibrc-2n.csv` profiles contain eight IBRC cases; the existing `m890p-2n.csv`
and `oam810e_eic-2n.csv` profiles contain the eight IBGDA cases. Atomic tests
remain in single-node CI only. This is 16 two-node cases per platform, not a
full functional or performance suite. The two transport jobs have separate
allocations and results. MPI forwards explicit sailSHMEM settings to both ranks:
P2P is disabled, IBRC selects the `ibrc` host transport with IBGDA off, and IBGDA
enables the device transport with the host transport set to `none`. PCCL's
master-mode scheduler allocates two distinct workers (same rack for M890P),
and MPI runs one rank per worker using its own pod's first allocated PPU.
Each worker installs the SDK environment and verifies the same archive locally.
Only the master launches cases and publishes results; after a two-node failure
the remaining cases in that job are reported as skipped and the required gate fails.

## Running and diagnosing CI

Pushes to `main` or the dedicated `ci/custom-hggcrt13-ubuntu24` validation branch,
manual dispatches, and PRs targeting `main` or `release/**` trigger the workflow.
CSV validation runs on GitHub-hosted Linux. The repository needs
the `x86-ubuntu2404-8-32` Docker runner, the `k8s-runner-group-cpu-thead`
orchestrator, and the same `ppu-sched` and NAS mounts as PCCL. See the
[review policy](../review-policy.md) for the approvals required to build.
Approving a fork PR triggers CI for the merge containing the approved commit.
To validate an existing approval manually, run **sailSHMEM source sanity**
with the `fork_pr` input. This checks the approval again and reports **Fork CI
validation** on the dispatch ref. The PR's required check comes from a PR event.

Use **sailSHMEM Tests Gate** as the required check. Each hardware result artifact
contains `junit.xml` and one log per source case ID. A nonzero MPI exit, timeout,
or absence of a positive finite machine-readable performance sample fails the
case. There is no bandwidth or latency regression threshold. Later cases still
run after a failure. Build artifacts are retained for 7 days and results for 14.

## Dual-platform fulltest

`sailshmem-fulltest.yml` follows PCCL's artifact-dispatch model. After the
Ubuntu 24.04 / HGGCRT 13 row of `build-packages.yml` uploads
`sailSHMEM_hggcrt13_ubuntu2404_for_test`, it dispatches fulltest with the
artifact ID. Fulltest verifies the originating build, downloads that bundle
once to NAS and shares it with all hardware workers. There is no independent
fulltest schedule and no second package build. The worker supplies its SDK.

| Profile | Cases | Allocation |
| --- | ---: | --- |
| `m890p-func-{1,2}n` | 154 single-node + 301 two-node SHM functional | 8 PPUs per M890P node |
| `m890p-icn-perf-{1,2}n` | 17 single-node + 16 two-node ICN perf | 8 PPUs per M890P node |
| `m890p-rdma-perf-{1,2}n` | 17 single-node + 29 two-node RDMA perf | 8 PPUs per M890P node |
| `oam810e_eic-func-{1,2}n` | 171 single-node + 335 two-node EIC functional | 16 PPUs per 810E node |
| `oam810e_eic-perf-{1,2}n` | 17 single-node + 29 two-node EIC perf | 16 PPUs per 810E node |

The full selection is 1086 cases: 534 M890P and 552 810E EIC. All `use_bulk`
cases are excluded from both sanity and fulltest during export. Functional rank layouts and benchmark arguments
come from the pinned testsuites revision: SHM uses 2/4/8 ranks and 810E EIC uses
2/4/8/16 ranks on one node; two-node functional cases reach 16 and 32 total ranks
respectively. No fulltest case allowlist is applied. Manual dispatch
can select `m890p` or `oam810e_eic`, and one or two nodes. Scheduled fulltest runs
at 22:00 Asia/Shanghai on weekdays. Use **sailSHMEM Fulltest Gate** as its gate;
GitHub result artifacts contain only `results.jsonl`; JUnit and per-case logs remain in NAS.

Every case also records the `UploadResult.suite` from its source file in
`results.jsonl`: `sailSHMEM_shm_func`, `sailSHMEM_perf_icn`,
`sailSHMEM_shm_perf_rdma`, `sailSHMEM_eic_func`, or `sailSHMEM_eic_perf_rdma`.
Results remain under `/wl_nas/github/comm/<run>-<attempt>/results` on the runner,
and `/mnt/wl_nas/github/comm/<run>-<attempt>/results` in the cluster container.
The NAS directory is the comm-agent input for subsequent parsing and ES
reporting. Each fulltest case also retains `<case_id>.out` and `<case_id>.err`;
performance is parsed only from `.out`, and `results.jsonl` records the relative
stdout/stderr/log paths. GitHub does not connect to Elasticsearch and stores only
`results.jsonl` as the fulltest result artifact. Fulltest never skips the rest
of a two-node plan after an individual failure.

## Reproducing the export

For xtest cases, `case_id` is intentionally blank in CSV and reconstructed with
xtest's path-based algorithm (directory prefix plus the first 16 MD5 digits of the
Python filename). Native `aone-Lxx` IDs remain explicit. This preserves the exact
NAS/ES identity without duplicating derived hash literals in the public manifests.

GitHub consumes only `minimal-csv/` and the Python standard library. It never
contacts the private repositories, installs xtest, or uploads to its collectors.
The exporter reads immutable Git objects, not the current working tree:

* `sailSHMEM_test_suites` master `4baaddf2cb8419dabcdd85e59e2cc0825ab02e24`:
  enumerate each selected plan's `csv/op_perf/` or `csv/func/` index, retain the
  case ID/name, rank layout and suite,
  and extract the literal `perftestRunner.py --run-args` command and timeout from
  the referenced `v2/test/cases/` file. `suites.csv` factors out the identical
  MPI launcher and timeout within each suite.
* `opensource/sailSHMEM` master `88c1b62e0a78a2762f3cbfc0271e106df36b9b5d`:
  the HGGCRT 13 / Ubuntu 24.04 job from `.aoneci/sailSHMEM_checkin.yaml`; `aone-L<N>`
  identifies the command at line N of `.aoneci/test/hggcrt13_test.sh`.

The exporter preserves the MPI options and benchmark arguments; only paths,
inherited environment and the worker's network interface are rebound. The
executor invokes MPI directly with an argv list, using the binaries and shared
libraries from this build rather than an xtest machine's installed package.

From the repository root (Bash), with `SUITES_REPO` and `AONE_REPO` pointing to
the local source clones:

```bash
ci=.github/xtest
for p in native m890p oam810e_eic m890p-2n m890p-ibrc-2n oam810e_eic-2n oam810e_eic-ibrc-2n m890p-func-1n m890p-func-2n m890p-icn-perf-1n m890p-icn-perf-2n m890p-rdma-perf-1n m890p-rdma-perf-2n oam810e_eic-func-1n oam810e_eic-func-2n oam810e_eic-perf-1n oam810e_eic-perf-2n; do
  repo=$SUITES_REPO; if [[ $p == native ]]; then repo=$AONE_REPO; fi
  diff -u "$ci/minimal-csv/$p.csv" <(python3 "$ci/export_cases.py" "$p" "$repo") || exit 1
  diff -u <(grep -E "^$p(-ibgda|-ibrc)?," "$ci/minimal-csv/suites.csv") \
          <(python3 "$ci/export_cases.py" "$p" "$repo" --suite) || exit 1
done
```

To update coverage, review changes in the two source refs, update the pinned
revision(s) in `export_cases.py`, regenerate the affected CSVs and update the
coverage tests. To validate a checkout without the source clones or any PPU:

```bash
python3 -B -m unittest discover -s .github/xtest -v
python3 .github/xtest/run_cases.py m890p --validate-only
python3 .github/xtest/run_cases.py oam810e_eic --validate-only
```
