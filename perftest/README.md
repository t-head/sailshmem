# SAILSHMEM Performance Tests

These benchmarks measure latency, bandwidth, and message rate for host- and
device-initiated communication.

## Building

The top-level `./build.sh` builds the performance tests by default. To rebuild
the benchmarks and their dependencies in the existing build tree, run this
command from the repository root:

```bash
make -C build/perftest -j
```

## Running Performance Tests

See [Verify the Installation](../README.md#verify-the-installation) for a
two-PE PUT bandwidth example. To run the benchmark you just built, use the
same launch command with `./build/perftest/device/pt-to-pt/shmem_put_bw` as
the executable.

## Command-Line Options

To see the common benchmark options, run a benchmark such as `shmem_put_bw`
with `--help`. The list covers message sizes, iteration counts, and
operation-specific settings. Each benchmark uses only the options that apply
to it. The shared parser and help text are in [`common/utils.cu`](common/utils.cu).
