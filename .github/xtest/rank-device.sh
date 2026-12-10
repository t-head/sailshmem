#!/usr/bin/env bash
# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
# Each pod can receive different physical IDs. Never use rank 0's device on rank 1.
set -eu
if [[ -f /run/sailshmem-ci-devices ]]; then
    IFS=, read -ra devices < /run/sailshmem-ci-devices
    rank=${OMPI_COMM_WORLD_LOCAL_RANK:?missing local rank}
    (( rank >= 0 && rank < ${#devices[@]} ))
    HGGC_VISIBLE_DEVICES=${devices[$rank]}
else
    read -r HGGC_VISIBLE_DEVICES < /run/sailshmem-ci-device
fi
[[ $HGGC_VISIBLE_DEVICES =~ ^[0-9]+$ ]]
export HGGC_VISIBLE_DEVICES
exec "$@"
