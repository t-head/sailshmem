#!/usr/bin/env bash
set -euo pipefail

test_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
repo_root=$(cd -- "$test_dir/../../.." && pwd)
ibgda_dir="$repo_root/src/modules/transport/ibgda"
artifact_dir=$(mktemp -d /tmp/sailshmem-control-alloc-test.XXXXXX)
printf 'Test binaries: %s\n' "$artifact_dir"

emit_source() {
    awk '/^#define (IBGDA_GPAGE_BITS|IBGDA_GPAGE_SIZE) /;
         /^#define IBGDA_MAX\(/' "$ibgda_dir/ibgda_internal.h"
    printf '#include "%s/control_alloc_test.cpp"\n' "$test_dir"
    awk '
        /^int ibgda_nic_control_alloc\(/ { emit=1 }
        emit { print }
        emit && /^}/ { exit }
    ' "$ibgda_dir/ibgda.cpp"
}

for mode in normal ubsan; do
    flags=(-std=gnu++11 -O2 -Wall -Wextra -Werror)
    if [[ "$mode" == ubsan ]]; then
        flags+=(-fsanitize=undefined -fsanitize-undefined-trap-on-error -fno-sanitize-recover=all)
    fi
    binary="$artifact_dir/control_alloc_$mode"
    emit_source | "${CXX:-g++}" "${flags[@]}" -x c++ - -o "$binary"
    printf '%s: ' "$mode"
    "$binary"
done
