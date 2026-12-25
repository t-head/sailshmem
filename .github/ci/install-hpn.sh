#!/usr/bin/env bash
# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
# Use the same HPN release in build and hardware containers as PCCL sanity.
set -euo pipefail
installer=$(mktemp)
trap 'rm -f "$installer"' EXIT
curl --fail --silent --show-error --retry 3 --max-time 300 \
    https://zone-ci.oss-cn-hangzhou.aliyuncs.com/hpn-sdk/2.1.3/hpnsdk2.1.3-ubuntu2404-202611121836-x86_64.bin \
    --output "$installer"
echo "9d8f5fd048c6f345e31538713ddf26471a00f64175b5cb309eb43835ea2ed1ac  $installer" | sha256sum -c -
bash "$installer" --install --force
