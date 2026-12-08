#!/usr/bin/env bash
set -euo pipefail
test_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
repo_root=$(cd -- "$test_dir/../../.." && pwd)
artifact_dir=$(mktemp -d /tmp/sailshmem-registration-test.XXXXXX)
emit_function() {
    awk -v signature="$1" 'index($0, signature)==1 {emit=1} emit {print} emit && /^}/ {exit}' "$2"
}
emit_source() {
    printf '#include <infiniband/verbs.h>\n#include <cstddef>\n#include <cstdint>\n'
    for name in nvshmemt_ib_common_mem_handle nvshmemt_ibv_function_table nvshmemt_ib_dmabuf_registration; do
        emit_function "struct $name {" "$repo_root/src/modules/transport/common/transport_ib_common.h"
    done
    emit_function 'struct nvshmemt_mlx5dv_function_table {' "$repo_root/src/modules/transport/common/transport_mlx5_common.h"
    printf '#include "%s/ib_registration_test.cpp"\n' "$test_dir"
    for fn in 'int nvshmemt_ib_common_reg_mem_handle_ex(' 'int nvshmemt_ib_common_release_mem_handle('; do
        emit_function "$fn" "$repo_root/src/modules/transport/common/transport_ib_common.cpp"
    done
    printf '#ifdef NVSHMEM_USE_MLX5DV\n'
    emit_function 'static struct ibv_mr *mlx5_reg_data_direct_dmabuf(' "$repo_root/src/modules/transport/common/transport_mlx5_common.cpp"
    printf '#endif\n'
    emit_function 'int nvshmemt_mlx5_reg_mem_handle_ex(' "$repo_root/src/modules/transport/common/transport_mlx5_common.cpp"
}
for dv in 0 1; do
    for mode in normal ubsan; do
        flags=(-std=c++17 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -DHAVE_IBV_ACCESS_RELAXED_ORDERING=1)
        if [[ "$dv" == 1 ]]; then flags+=(-DNVSHMEM_USE_MLX5DV); fi
        if [[ "$mode" == ubsan ]]; then flags+=(-fsanitize=undefined -fsanitize-undefined-trap-on-error -fno-sanitize-recover=all); fi
        binary="$artifact_dir/reg_${dv}_${mode}"
        emit_source | "${CXX:-g++}" "${flags[@]}" -x c++ - -o "$binary"
        printf 'MLX5DV=%s %s: ' "$dv" "$mode"
        "$binary"
    done
done
