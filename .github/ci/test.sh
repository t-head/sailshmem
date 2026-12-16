#!/usr/bin/env bash
# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
set -eo pipefail
platform=${1:?missing platform}
results=${2:?missing results directory}
args=()
if [[ $platform == *-2n ]]; then
    : "${CLUSTER_HOSTS_FILE:?two-node job requires the scheduler hostfile}"
    placement=$(timeout -k 5s 60s mpirun --allow-run-as-root --hostfile "$CLUSTER_HOSTS_FILE" \
        -n 2 -npernode 1 hostname)
    [[ $(sort -u <<< "$placement" | wc -l) -eq 2 ]]
    args+=(--hostfile "$CLUSTER_HOSTS_FILE")
fi
if [[ ${SAILSHMEM_FULLTEST:-0} == 1 ]]; then
    args+=(--continue-after-failure --split-output --publish-dir "$results" --publish-uid "$3" --publish-gid "$4")
fi
logs=$(mktemp -d)
trap 'rm -rf "$logs"' EXIT
chmod 0755 "$logs"
umask 022
status=0
python3 -B .github/xtest/run_cases.py "$platform" --mpi-interface "${OMPI_MCA_oob_tcp_if_include:?}" \
    --output "$logs" "${args[@]}" || status=$?
if [[ ${SAILSHMEM_FULLTEST:-0} != 1 ]]; then
    # The orchestrator owns the private NAS directory. Copy as that uid/gid, so no
    # world-writable result directory or root-owned leftovers are needed.
    setpriv --reuid="$3" --regid="$4" --clear-groups cp -a -- "$logs"/. "$results/"
fi
exit "$status"
