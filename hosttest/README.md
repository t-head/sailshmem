# SAILSHMEM Host Tests

This directory contains CPU software regressions for common infrastructure,
IBRC, and IBGDA helpers. These tests are separate from PPU functional tests
and performance benchmarks.

## Test Layout

- [`host/common/`](host/common/): Provider selection, configuration, registration,
  and resource-management helpers.
- [`host/ibrc/`](host/ibrc/): Queue, endpoint, ordering, and cleanup helpers.
- [`host/ibgda/`](host/ibgda/): Descriptor, MTU, and allocation helpers.

## Building

Each suite script compiles its tests before running them, so you can run the
suites directly from a source checkout. The scripts use Bash, awk, standard
coreutils, libibverbs development headers, and a C++17-capable host compiler
with UBSan support. Set `CXX` to override the default compiler (`g++`).

The host suites run without the T-Head SAIL SDK, a PPU, or an RDMA device.

## Running Tests

From the repository root in a development or test environment:

```bash
bash hosttest/run_host_tests.sh
```

The runner executes all registered suites in normal and UBSan modes and
stops on the first failure. To run just the IBGDA MTU suite:

```bash
bash hosttest/host/ibgda/run_ibgda_mtu_test.sh
```

## Adding a Test

Place a focused regression in the appropriate `host/` directory and register
its runner in [`run_host_tests.sh`](run_host_tests.sh). Exercise the production
helper under test and stub unrelated dependencies as needed. Tests must run
non-interactively and report failures through a nonzero exit status.

For PPU functional testing and performance measurements, see
[`test/`](../test/README.md) and [`perftest/`](../perftest/README.md).
Host-test success does not replace device or multi-node validation.
