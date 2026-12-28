#!/usr/bin/env bash
# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
set -euo pipefail
test_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
include=$(cd -- "$test_dir/../../../src/include" && pwd)
ptp="$include/non_abi/device/pt-to-pt"
tmp=$(mktemp -d /tmp/sailshmem-ibgda-with-ep.XXXXXX)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/non_abi"
touch "$tmp/non_abi/nvshmem_version.h"

# Compile the transfer entry points with recorders in place of the transport.
{
    sed -n '/^ibgda_qp_from_ep(/,/^}/p' "$ptp/ibgda_device.cuh" |
        sed '1s/^/static nvshmemx_qp_handle_t /'
    awk '
        /^template </ { signature = $0 }
        /^sailshmemi_transfer_rma_nbi_with_ep_hint\(/ { print signature; print "void"; emit=1 }
        /^NVSHMEMI_TRANSFER_STATIC .* sailshmemi_transfer_amo_nonfetch_with_ep\(/ { print signature; emit=1 }
        emit { print }
        /^}/ { emit=0 }
    ' "$ptp/transfer_device.cuh.in"
} > "$tmp/with_ep.inc"

for mode in normal ubsan; do
    flags=(-std=c++17 -O2 -Wall -Wextra -Werror)
    if [[ "$mode" == ubsan ]]; then
        flags+=(-fsanitize=undefined -fno-sanitize-recover=all)
    fi
    "${CXX:-g++}" "${flags[@]}" -I "$tmp" -I "$include" \
        "$test_dir/ibgda_with_ep_test.cpp" -o "$tmp/$mode"
    printf '%s: ' "$mode"
    "$tmp/$mode"
done
