#!/usr/bin/env bash
set -euo pipefail
test_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
repo_root=$(cd -- "$test_dir/../../.." && pwd)
artifact_dir=$(mktemp -d /tmp/sailshmem-ibrc-multipath-test.XXXXXX)
printf 'Test binaries: %s\n' "$artifact_dir"
mkdir -p "$artifact_dir/non_abi"
printf '#pragma once\n' > "$artifact_dir/non_abi/nvshmem_build_options.h"

emit_function() {
    awk -v signature="$1" '
        index($0, signature) == 1 { emit=1; found=1 }
        emit { print }
        emit && (/^}/ || (index($0, signature) == 1 && /\{.*\}/)) { exit }
        END { if (!found) exit 1 }
    ' "$2"
}
emit_source() {
    printf '#include "%s/ibrc_multipath_test.cpp"\n' "$test_dir"
    for signature in 'static int mlx5_ftable_init(' 'static void mlx5_ftable_fini(' 'static bool mlx5_query_multi_path_support(' \
                     'static struct ibv_qp *mlx5_create_multi_path_qp('; do
        emit_function "$signature" "$repo_root/src/modules/transport/ibrc/ibrc_mlx5.cpp"
    done
    emit_function 'static inline int get_ibrc_qp_depth(' "$repo_root/src/modules/transport/ibrc/ibrc.cpp"
    emit_function 'static inline int get_ibrc_srq_depth(' "$repo_root/src/modules/transport/ibrc/ibrc.cpp"
    emit_function 'static bool send_cq_has_room(' "$repo_root/src/modules/transport/ibrc/ibrc.cpp"
    emit_function 'static int get_send_cq(' "$repo_root/src/modules/transport/ibrc/ibrc.cpp"
    emit_function 'static void release_send_cq(' "$repo_root/src/modules/transport/ibrc/ibrc.cpp"
    printf '#define malloc request_malloc\n'
    emit_function 'static int ep_create(' "$repo_root/src/modules/transport/ibrc/ibrc.cpp"
    printf '#undef malloc\n'
}

for config in ooo old_headers no_dv; do
    definitions=(-UNVSHMEM_USE_MLX5DV -UHAVE_MLX5DV_OOO_DP)
    if [[ "$config" != no_dv ]]; then definitions+=(-DNVSHMEM_USE_MLX5DV); fi
    if [[ "$config" == ooo ]]; then definitions+=(-DHAVE_MLX5DV_OOO_DP=1); fi
    for mode in normal ubsan; do
        flags=(-std=c++17 -O2 -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-parameter -pthread)
        if [[ "$mode" == ubsan ]]; then
            flags+=(-fsanitize=undefined -fsanitize-undefined-trap-on-error -fno-sanitize-recover=all)
        fi
        binary="$artifact_dir/${config}_${mode}"
        emit_source | "${CXX:-g++}" "${flags[@]}" "${definitions[@]}" \
            -I "$artifact_dir" -I "$repo_root/src/include" \
            -I "$repo_root/src/modules/transport/common" \
            -I "$repo_root/src/modules/transport/ibrc" -x c++ - -o "$binary"
        printf '%s %s: ' "$config" "$mode"
        "$binary"
    done
done
