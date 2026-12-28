#!/usr/bin/env bash
# Copyright (c) 2026 T-HEAD (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
# Run on every fulltest rank; keep each rank's counters in a separate archive.
set -euo pipefail
shared=${1:?missing shared coverage directory}
rank=${OMPI_COMM_WORLD_RANK:-0}
umask 022
python3 -B .github/ci/coverage.py profiles \
    --build build --output "$shared/profiles-rank${rank}.tar.gz"
