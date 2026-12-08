#!/usr/bin/env bash
set -euo pipefail
test_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
repo_root=$(cd -- "$test_dir/../../.." && pwd)
artifact_dir=$(mktemp -d /tmp/sailshmem-signal-order.XXXXXX)
# The extracted helpers use AMO constants, not generated release metadata.
mkdir -p "$artifact_dir/non_abi"
printf '#pragma once\n' > "$artifact_dir/non_abi/nvshmem_version.h"
for gdr in off on; do
    for mode in normal ubsan; do
        flags=(-std=c++17 -O2 -Wall -Wextra -Werror -Wno-unused-variable -Wno-unused-function -Wno-unused-parameter)
        if [[ "$gdr" == on ]]; then flags+=(-DNVSHMEM_USE_GDRCOPY); fi
        if [[ "$mode" == ubsan ]]; then
            flags+=(-fsanitize=undefined -fsanitize-undefined-trap-on-error -fno-sanitize-recover=all)
        fi
        {
            printf '#include "%s/ibrc_signal_order_test.cpp"\n' "$test_dir"
            for signature in 'static int ibrc_resolve_qp_index(' 'int nvshmemt_ibrc_amo('; do
                awk -v signature="$signature" 'index($0, signature)==1 && $0 !~ /;$/ {emit=1} emit {print} emit && /^}/ {exit}' \
                    "$repo_root/src/modules/transport/ibrc/ibrc.cpp"
            done
            awk 'index($0, "nvshmemt_ib_common_ep_ptr_t nvshmemt_ib_common_get_ep_from_qp_index(")==1 {emit=1} emit {print} emit && /^}/ {exit}' "$repo_root/src/modules/transport/common/transport_ib_common.cpp"
            awk 'index($0, "int nvshmemt_ib_common_check_poll_avail(")==1 {emit=1} emit {print} emit && /^}/ {exit}' "$repo_root/src/modules/transport/common/transport_ib_common.cpp"
            awk 'index($0, "static void troce_prepare_signal_set_wr(")==1 {emit=1} emit {print} emit && /^}/ {exit}' \
                "$repo_root/src/modules/transport/ibrc/ibrc_troce.cpp"
            for entry in 'device/nvshmemx_defines.h:nvshmemi_signal(' \
                         'non_abi/device/coll/utils.cuh:nvshmemi_signal_for_barrier('; do
                printf 'template <typename T>\n'
                awk -v signature="${entry#*:}" 'index($0, signature) {emit=1} emit {print} emit && /^}/ {exit}' \
                    "$repo_root/src/include/${entry%%:*}"
            done
        } | "${CXX:-g++}" "${flags[@]}" -I "$artifact_dir" -I "$repo_root/src/include" \
                -I "$repo_root/src/modules/transport/ibrc" -I "$repo_root/src/modules/transport/common" -x c++ - -o "$artifact_dir/${gdr}_${mode}"
        "$artifact_dir/${gdr}_${mode}"
    done
done
