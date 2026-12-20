#!/usr/bin/env bash
# Copyright (c) 2026 T-HEAD (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
# Build the reviewed source with host GCOV instrumentation in a stable path.
set -eo pipefail
checkout=${1:?missing checkout directory}
src=${2:?missing stable source directory}
out=${3:?missing output directory}

bash "$checkout/.github/ci/ubuntu-deps.sh" build-essential cmake git python3 \
    libopenmpi-dev libboost-all-dev libibverbs-dev librdmacm-dev libnuma-dev
bash "$checkout/.github/ci/install-hpn.sh"
source /usr/local/PPU_SDK/envsetup.sh
mkdir -p "$(dirname "$src")" "$out"
test ! -e "$src"
cp -a "$checkout" "$src"
cd "$src"
git config --global --add safe.directory "$PWD"
export MPI_HOME=/usr/lib/x86_64-linux-gnu/openmpi DISABLE_LLVM_WERROR=1
export CMAKE_BUILD_PARALLEL_LEVEL=4
export CFLAGS="-fprofile-update=atomic ${CFLAGS:-}"
export CXXFLAGS="-fprofile-update=atomic ${CXXFLAGS:-}"
# build.sh invokes bare `make -j`; use the reviewed bounded wrapper.
export REAL_MAKE=$(command -v make)
mkdir -p /opt/ci-bin
ln -sf "$src/.github/package/make-limit.sh" /opt/ci-bin/make
export PATH="/opt/ci-bin:$MPI_HOME/bin:$PATH"
bash build.sh --rebuild --code_coverage
test -s build/src/lib/libsailshmem_host.so
test -s build/src/lib/sailshmem_bootstrap_mpi.so
gcov --version | sed -n '1p' > "$out/gcov-version.txt"

python3 - <<'PY' > /tmp/sailshmem-coverage-files
import csv
from pathlib import Path

files = set()
for path in Path('.github/xtest/minimal-csv').glob('*.csv'):
    if path.stem != 'suites':
        with path.open() as stream:
            files.update('build/perftest/' + row['binary'] for row in csv.DictReader(stream))
print('\n'.join(sorted(files)))
PY
while IFS= read -r binary; do test -x "$binary"; done < /tmp/sailshmem-coverage-files
find build -name '*.gcno' -type f >> /tmp/sailshmem-coverage-files
test -s /tmp/sailshmem-coverage-files
[[ $(find build -name '*.gcno' -type f | wc -l) -gt 0 ]]
git rev-parse HEAD > revision.txt
tar -czf "$out/sanity.tar.gz" revision.txt build/src/lib -T /tmp/sailshmem-coverage-files
(cd "$out" && sha256sum sanity.tar.gz > sanity.sha256)
