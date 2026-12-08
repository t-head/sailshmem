#!/usr/bin/env bash
set -euo pipefail

test_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
repo_root=$(cd -- "$test_dir/../../.." && pwd)
artifact_dir=$(mktemp -d /tmp/sailshmem-pci-test-build.XXXXXX)
printf 'Test binaries: %s\n' "$artifact_dir"

# Extract the actual functions without including unrelated GPU/RDMA code.
# Missing/renamed functions fail the harness at compile/link time.
emit_function() {
    awk -v signature="$1" '
        index($0, signature) == 1 { emit=1 }
        emit { print }
        emit && /^}/ { exit }
    ' "$2"
}

emit_source() {
    awk '/^#define MAXPATHSIZE /' "$repo_root/src/modules/transport/common/transport_common.h"
    printf '#include "%s/ib_pci_path_test.cpp"\n' "$test_dir"
    emit_function 'int nvshmemt_ib_iface_get_pci_path(' \
        "$repo_root/src/modules/transport/common/transport_ib_common.cpp"
    emit_function 'int nvshmemt_ib_iface_get_mlx_path(' \
        "$repo_root/src/modules/transport/common/transport_mlx5_common.cpp"
    for provider in eic; do
        emit_function "static int ${provider}_get_pci_path(" \
            "$repo_root/src/modules/transport/ibgda/ibgda_${provider}.cpp"
    done
    emit_function 'static int eic_get_pci_path(' "$repo_root/src/modules/transport/ibrc/ibrc_eic.cpp"
}

for mlx5dv in 0 1; do
    definitions=(-UNVSHMEM_USE_MLX5DV)
    if [[ "$mlx5dv" == 1 ]]; then definitions=(-DNVSHMEM_USE_MLX5DV); fi
    for mode in normal ubsan; do
        flags=(-std=c++11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter)
        if [[ "$mode" == ubsan ]]; then
            flags+=(-fsanitize=undefined -fsanitize-undefined-trap-on-error -fno-sanitize-recover=all)
        fi
        binary="$artifact_dir/pci_path_${mlx5dv}_${mode}"
        emit_source | "${CXX:-g++}" "${flags[@]}" "${definitions[@]}" \
            -I "$repo_root/src/include" -x c++ - -o "$binary"
        printf 'MLX5DV=%s %s: ' "$mlx5dv" "$mode"
        "$binary"
    done
done
