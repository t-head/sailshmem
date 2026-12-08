# SAILSHMEM

Device-initiated one-sided communication for PPU applications.

## Introduction

SAILSHMEM provides an OpenSHMEM-style partitioned global address space (PGAS)
for PPU applications. Applications allocate symmetric memory and access remote
data through one-sided PUT/GET, atomic updates, signaling, and collective
operations. Communication can be initiated from host threads, PPU kernels, or
stream-ordered APIs, allowing applications to combine communication and
computation within device programs.

SAILSHMEM uses the T-Head SAIL SDK and HGGC runtime, with ICNLink and supported
RDMA providers including Mellanox, EIC, and SNIC. Additional interfaces include
endpoint-aware operations, typed bulk transfers, and host integration helpers.

## Quick Start

### Prerequisites

- A Linux development system with an HGGC driver and T-Head SAIL SDK.
- Two available PPUs for the two-PE example below.
- A compatible process launcher, such as Open MPI.
- ICNLink connectivity or a supported RDMA network and provider.

### Set Up an Installed Package

Load the T-Head SAIL SDK and SAILSHMEM package environments using their
installation paths.

```bash
source /path/to/sdk/envsetup.sh
source /path/to/sailSHMEM/envsetup.sh
```

The package environment sets `SAILSHMEM_DIR` and its library search path.

### Verify the Installation

Launch two SAILSHMEM processing elements (PEs), one per PPU, using Open MPI:

```bash
export SAILSHMEM_BOOTSTRAP=MPI
mpirun -np 2 -x SAILSHMEM_BOOTSTRAP \
  "$SAILSHMEM_DIR/bin/perftest/device/pt-to-pt/shmem_put_bw" \
  --min_size 8 --max_size 1048576
```

A successful run prints PUT bandwidth in GB/s and exits with status zero. To see
initialization logs from each rank, add `-x SAILSHMEM_DEBUG=INFO` to the
`mpirun` options above.

## Build from Source

From the repository root, load the T-Head SAIL SDK and build SAILSHMEM.

```bash
source /path/to/sdk/envsetup.sh
./build.sh
source ./envsetup.sh dev
```

For build options, run `./build.sh --help`.

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md) for contribution requirements and the DCO
sign-off process.

## Copyright

SAILSHMEM is derived from NVIDIA NVSHMEM.

Copyright (c) 2016-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.

Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.

See [LICENSE](LICENSE) for the Apache 2.0 license and [NOTICE](NOTICE) and
[License.txt](License.txt) for third-party notices.
