#!/usr/bin/env bash
# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
# /checkout is read-only; only the run artifact is returned to the CPU runner.
set -eo pipefail
bash /checkout/.github/ci/ubuntu-deps.sh build-essential cmake git python3 \
    libopenmpi-dev libboost-all-dev libibverbs-dev librdmacm-dev libnuma-dev
bash /checkout/.github/ci/install-hpn.sh
source /usr/local/PPU_SDK/envsetup.sh
cp -a /checkout /tmp/sailshmem
cd /tmp/sailshmem
git config --global --add safe.directory "$PWD"
export MPI_HOME=/usr/lib/x86_64-linux-gnu/openmpi DISABLE_LLVM_WERROR=1
export CMAKE_BUILD_PARALLEL_LEVEL=4
# The public build script invokes a bare `make -j`; route it through the
# reviewed wrapper so the 8-core runner cannot create unbounded compiler jobs.
export REAL_MAKE=$(command -v make)
mkdir -p /opt/ci-bin
ln -sf /checkout/.github/package/make-limit.sh /opt/ci-bin/make
export PATH="/opt/ci-bin:$MPI_HOME/bin:$PATH"
bash build.sh --rebuild
test -s build/src/lib/libsailshmem_host.so
test -s build/src/lib/sailshmem_bootstrap_mpi.so
# Only package the binaries used by the manifests, not object files or the SDK.
python3 - <<'PY' > /tmp/sanity-files
import csv
from pathlib import Path

files = set()
for path in Path('.github/xtest/minimal-csv').glob('*.csv'):
    if path.stem != 'suites':
        with path.open() as stream:
            files.update('build/perftest/' + row['binary'] for row in csv.DictReader(stream))
print('\n'.join(sorted(files)))
PY
git rev-parse HEAD > revision.txt
tar -czf /out/sanity.tar.gz revision.txt build/src/lib -T /tmp/sanity-files
(cd /out && sha256sum sanity.tar.gz > sanity.sha256)
