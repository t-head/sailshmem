#!/usr/bin/env bash
set -euo pipefail
test_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
repo_root=$(cd -- "$test_dir/../../.." && pwd)
artifact_dir=$(mktemp -d /tmp/sailshmem-transport-cleanup.XXXXXX)
printf 'Test binaries: %s\n' "$artifact_dir"
emit_function() {
    awk -v signature="$1" '
        index($0, signature) == 1 { emit=1; found=1 }
        emit { print }
        emit && /^}/ { exit }
        END { if (!found) exit 1 }
    ' "$2"
}
emit_source() {
    printf '#include "%s/transport_cleanup_test.cpp"\nnamespace cq_cleanup {\n' "$test_dir"
    emit_function 'int ibgda_destroy_cq_mobjects(' "$repo_root/src/modules/transport/ibgda/ibgda_mlx5.cpp"
    printf '}\nnamespace ibrc_cq_cleanup {\n'
    emit_function 'static int destroy_cqs(' "$repo_root/src/modules/transport/ibrc/ibrc.cpp"
    emit_function 'static int destroy_device_resources(' "$repo_root/src/modules/transport/ibrc/ibrc.cpp"
    emit_function 'static int destroy_devices(' "$repo_root/src/modules/transport/ibrc/ibrc.cpp"
    printf '}\n'
}
for ibgda in off on; do
    for mode in normal ubsan; do
        flags=(-std=c++17 -O2 -Wall -Wextra -Werror)
        if [[ "$ibgda" == on ]]; then flags+=(-DNVSHMEM_IBGDA_SUPPORT); fi
        if [[ "$mode" == ubsan ]]; then
            flags+=(-fsanitize=undefined -fsanitize-undefined-trap-on-error -fno-sanitize-recover=all)
        fi
        binary="$artifact_dir/cleanup_${ibgda}_$mode"
        emit_source | "${CXX:-g++}" "${flags[@]}" -x c++ - -o "$binary"
        printf 'ibgda=%s %s:\n' "$ibgda" "$mode"
        "$binary"
    done
done
