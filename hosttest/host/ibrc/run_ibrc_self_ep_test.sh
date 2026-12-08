#!/usr/bin/env bash
set -euo pipefail
test_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
repo_root=$(cd -- "$test_dir/../../.." && pwd)
artifact_dir=$(mktemp -d /tmp/sailshmem-ibrc-self-ep.XXXXXX)
# The extracted helpers use AMO constants, not generated release metadata.
mkdir -p "$artifact_dir/non_abi"
printf '#pragma once\n' > "$artifact_dir/non_abi/nvshmem_version.h"
printf 'Test binaries: %s\n' "$artifact_dir"
emit_source() {
    printf '#include "%s/ibrc_self_ep_test.cpp"\n' "$test_dir"
    for signature in 'int nvshmemt_ib_common_connect_endpoints(' 'int nvshmemt_ib_common_quiet(' 'nvshmemt_ib_common_ep_ptr_t nvshmemt_ib_common_get_ep_from_qp_index('; do
        awk -v signature="$signature" '
            index($0, signature) == 1 { emit=1; found=1 }
            emit { print }
            emit && /^}/ { exit }
            END { if (!found) exit 1 }
        ' "$repo_root/src/modules/transport/common/transport_ib_common.cpp"
    done
}
for mode in normal ubsan; do
    flags=(-std=c++17 -O2 -Wall -Wextra -Werror)
    if [[ "$mode" == ubsan ]]; then
        flags+=(-fsanitize=undefined -fsanitize-undefined-trap-on-error -fno-sanitize-recover=all)
    fi
    binary="$artifact_dir/self_ep_$mode"
    emit_source | "${CXX:-g++}" "${flags[@]}" -I "$artifact_dir" -I "$repo_root/src/include" -x c++ - -o "$binary"
    printf '%s: ' "$mode"
    "$binary"
done
