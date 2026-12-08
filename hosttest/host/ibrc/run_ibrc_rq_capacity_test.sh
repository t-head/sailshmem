#!/usr/bin/env bash
set -euo pipefail
test_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
repo_root=$(cd -- "$test_dir/../../.." && pwd)
artifact_dir=$(mktemp -d /tmp/sailshmem-ibrc-rq-test.XXXXXX)
printf 'Test binaries: %s\n' "$artifact_dir"
emit_source() {
    printf '#include "%s/ibrc_rq_capacity_test.cpp"\n' "$test_dir"
    awk '
        /^static int (ensure_rq_buffer_pool_capacity|ibrc_connect_endpoints)\(/ { emit=1 }
        emit { print }
        emit && /^}/ { emit=0 }
    ' "$repo_root/src/modules/transport/ibrc/ibrc.cpp"
}
for mode in normal ubsan; do
    flags=(-std=c++17 -O2 -Wall -Wextra -Werror)
    if [[ "$mode" == ubsan ]]; then
        flags+=(-fsanitize=undefined -fsanitize-undefined-trap-on-error -fno-sanitize-recover=all)
    fi
    binary="$artifact_dir/ibrc_rq_$mode"
    emit_source | "${CXX:-g++}" "${flags[@]}" -x c++ - -o "$binary"
    printf '%s: ' "$mode"
    "$binary"
done
