#!/usr/bin/env bash
# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
set -euo pipefail
tmp=$(mktemp -d "$RUNNER_TEMP/sailshmem-package.XXXXXX")
trap 'rm -rf -- "$tmp"' EXIT
mkdir -p "$tmp/inputs" "$PACKAGE_OUT"
for attempt in 1 2 3; do
    if docker pull "$IMAGE"; then break; fi
    [[ $attempt != 3 ]] || exit 1
    sleep 15
done
download() {
    local dest="$tmp/inputs/$3"
    bash .github/package/download-file.sh "$1" "$2" "$dest"
}
download "https://download.t-head.cn/artifactory/ptgai-generic-release/PPU_SDK/v2.2.1/$SDK_NAME" "$SDK_SHA" sdk.run
download "https://zone-ci.oss-cn-hangzhou.aliyuncs.com/hpn-sdk/2.1.3/$HPN_NAME" "$HPN_SHA" hpn.bin
download 'https://github.com/Kitware/CMake/releases/download/v3.28.4/cmake-3.28.4-linux-x86_64.tar.gz' \
    1f74731c80cbba3263c64fca6f6af0fb8dd1d06365425e404f79564773080d11 cmake.tar.gz
if [[ $TARGET_OS == alios7u2 ]]; then
    download 'https://conda.anaconda.org/conda-forge/linux-64/libstdcxx-ng-12.2.0-h46fd767_19.tar.bz2' \
        0289e6a7b9a5249161a3967909e12dcfb4ab4475cdede984635d3fb65c606f08 libstdcxx.tar.bz2
fi
cp /etc/ssl/certs/ca-certificates.crt "$tmp/inputs/ca.crt"
docker run --rm --pull=never --entrypoint bash \
    -e TARGET_OS -e PACKAGE_NAME -e FOR_TEST_NAME -e SDK_NAME -e HPN_NAME -e SOURCE_SHA \
    -v "$GITHUB_WORKSPACE:/checkout:ro" -v "$tmp/inputs:/inputs:ro" -v "$PACKAGE_OUT:/out" \
    "$IMAGE" /checkout/.github/package/build-native.sh
