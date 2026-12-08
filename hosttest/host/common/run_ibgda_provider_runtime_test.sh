#!/usr/bin/env bash
set -euo pipefail
test_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
repo_root=$(cd -- "$test_dir/../../.." && pwd)
source_file=${IBGDA_RUNTIME_SOURCE:-$repo_root/src/modules/transport/ibgda/ibgda.cpp}
artifact_dir=$(mktemp -d /tmp/sailshmem-provider-runtime-test.XXXXXX)
printf 'Test binaries: %s\n' "$artifact_dir"
emit_function() {
    awk -v signature="$1" '
        index($0, signature) == 1 { emit=1 }
        emit { print }
        emit && /^}/ { exit }
    ' "$source_file"
}
emit_source() {
    printf '#include "%s/ibgda_provider_runtime_test.cpp"\n' "$test_dir"
    emit_function 'static const struct ibgda_nic_ops *ibgda_ops_for_provider('
    emit_function 'static void ibgda_provider_runtimes('
    emit_function 'static bool ibgda_provider_runtime_available('
}
for mode in normal ubsan; do
    flags=(-std=c++11 -O2 -Wall -Wextra -Werror)
    if [[ "$mode" == ubsan ]]; then
        flags+=(-fsanitize=undefined -fsanitize-undefined-trap-on-error -fno-sanitize-recover=all)
    fi
    binary="$artifact_dir/provider_runtime_$mode"
    emit_source | "${CXX:-g++}" "${flags[@]}" \
        -I "$repo_root/src/include" -I "$repo_root/src/modules/transport/common" \
        -x c++ - -o "$binary"
    printf '%s: ' "$mode"
    "$binary"
done
