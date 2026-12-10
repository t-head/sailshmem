#!/usr/bin/env bash
# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
# Run only inside an ephemeral build container or PPU worker. Some SDK images
# ship an apt proxy unreachable by the GitHub runners. Keep signature checks on.
set -eo pipefail
source /etc/os-release
export DEBIAN_FRONTEND=noninteractive TZ=Etc/UTC
mirror=https://mirrors.aliyun.com/ubuntu
for pocket in "$VERSION_CODENAME" "$VERSION_CODENAME-updates" "$VERSION_CODENAME-security"; do
    echo "deb $mirror $pocket main universe restricted multiverse"
done > /etc/apt/sailshmem-ci.list
# SDK installers may themselves invoke apt. Use the same signed repositories.
printf '%s\n' 'Dir::Etc::sourcelist "sailshmem-ci.list";' 'Dir::Etc::sourceparts "-";' \
    'Acquire::Retries "3";' 'Acquire::https::Timeout "45";' > /etc/apt/apt.conf.d/99sailshmem-ci
# Some PPU workers cannot create apt-key's temporary configuration in /tmp.
# Use a dedicated directory and prove writability without disabling signatures.
apt_tmp=/var/tmp/sailshmem-ci-apt
mkdir -p "$apt_tmp"
chmod 1777 "$apt_tmp"
probe="$apt_tmp/.sailshmem-ci-write-test"
printf '%s\n' writable > "$probe"
unlink "$probe"
export TMPDIR="$apt_tmp"
df -h "$apt_tmp"
# Minimal OS images may not yet have ca-certificates. The Ubuntu archive is
# signed independently of the transport; bootstrap only from its signed index.
if [[ ! -s /etc/ssl/certs/ca-certificates.crt ]]; then
    sed -i 's|https://|http://|' /etc/apt/sailshmem-ci.list
fi
apt-get update
apt-get install -y --no-install-recommends ca-certificates curl rdma-core openmpi-bin "$@"
