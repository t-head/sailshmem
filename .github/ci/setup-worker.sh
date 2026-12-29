#!/usr/bin/env bash
# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
# Sourced on EVERY pod, before master-mode SSH launches any remote ranks.
set -eo pipefail
set +u  # SDK environment scripts reference optional unset variables.
platform=${1:?missing platform}
revision=${2:?missing source revision}
package=${3:-sanity}
artifact_dir=${4:-ci-build}
bash .github/ci/ubuntu-deps.sh
bash .github/ci/install-hpn.sh
source /usr/local/PPU_SDK/envsetup.sh
if [[ $package == sanity ]]; then
    (cd ci-build && sha256sum -c sanity.sha256)
    tar -xzf ci-build/sanity.tar.gz
    test "$(cat revision.txt)" = "$revision"
    source ./envsetup.sh dev
elif [[ $package == for-test ]]; then
    archive=sailSHMEM_hggcrt13_ubuntu2404_for_test.tar.gz
    (cd "$artifact_dir" && sha256sum -c "$archive.sha256")
    mkdir -p /workspace/sailshmem-for-test
    tar -xzf "$artifact_dir/$archive" -C /workspace/sailshmem-for-test
    root=/workspace/sailshmem-for-test
    grep -Fx "source=$revision" "$root/sailSHMEM_build/BUILD-INFO"
    test ! -e "$root/sailSHMEM/PPU_SDK"
    source "$root/sailSHMEM/envsetup.sh" dev
else
    echo "Unsupported CI package: $package" >&2
    exit 2
fi
ulimit -l unlimited
ulimit -s 65536
iface=$(awk '$2 == "00000000" {print $1; exit}' /proc/net/route)
: "${iface:?worker has no default route for MPI}"
export HWLOC_COMPONENTS=-gl OMPI_MCA_oob_tcp_if_include="$iface" UMD_PLATFORM_TYPE=1
if [[ $platform == m890p* ]]; then
    # Prevent Open MPI 4.1.6's memory patcher from interfering with HGGC module unload.
    export OMPI_MCA_memory='^patcher'
fi
export PATH="/usr/lib/x86_64-linux-gnu/openmpi/bin:$PATH"
if [[ $platform == *-2n ]]; then
    export OMPI_MCA_plm_rsh_agent=cluster-ssh OMPI_MCA_orte_keep_fqdn_hostnames=1
    if [[ $platform != *-perf-2n ]]; then
        devices=$(PYTHONPATH=.github/xtest python3 -Bc 'import os, run_cases, sys; cases = run_cases.load_cases(sys.argv[1]); count = max(int(c["ranks_per_node"]) for c in cases); print(run_cases.allocated_devices(os.environ["NVIDIA_VISIBLE_DEVICES"], count))' "$platform")
        printf '%s\n' "${devices%%,*}" > /run/sailshmem-ci-device
        printf '%s\n' "$devices" > /run/sailshmem-ci-devices
    fi
fi
