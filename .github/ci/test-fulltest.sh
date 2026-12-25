#!/usr/bin/env bash
# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
# Execute from the exact source and build restored from this run's for_test bundle.
set -euo pipefail
root=/workspace/sailshmem-for-test/sailSHMEM
test -d "$root/build/perftest"
cd "$root"
export SAILSHMEM_FULLTEST=1
bash .github/ci/test.sh "$@"
