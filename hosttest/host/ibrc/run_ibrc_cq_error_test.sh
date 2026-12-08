#!/usr/bin/env bash
set -euo pipefail
test_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
repo_root=$(cd -- "$test_dir/../../.." && pwd)
artifact_dir=$(mktemp -d /tmp/sailshmem-ibrc-cq-error.XXXXXX)
printf 'Test binaries: %s\n' "$artifact_dir"
emit_function() {
    awk -v signature="$1" '
        index($0, signature) == 1 && /\{[[:space:]]*$/ { emit=1; found=1 }
        emit { print }
        emit && /^}/ { exit }
        END { if (!found) exit 1 }
    ' "$repo_root/src/modules/transport/ibrc/ibrc.cpp"
}
emit_source() {
    printf '#include "%s/ibrc_cq_error_test.cpp"\n' "$test_dir"
    emit_function 'static bool send_cq_has_room('
    emit_function 'static int get_send_cq('
    emit_function 'static void release_send_cq('
    emit_function 'int progress_send('
}
for gdrcopy in off on; do
    for mode in normal ubsan; do
        flags=(-std=c++17 -O2 -Wall -Wextra -Werror -pthread)
        if [[ "$gdrcopy" == on ]]; then flags+=(-DNVSHMEM_USE_GDRCOPY); fi
        if [[ "$mode" == ubsan ]]; then
            flags+=(-fsanitize=undefined -fsanitize-undefined-trap-on-error -fno-sanitize-recover=all)
        fi
        binary="$artifact_dir/cq_error_${gdrcopy}_$mode"
        emit_source | "${CXX:-g++}" "${flags[@]}" -x c++ - -o "$binary"
        printf 'gdrcopy=%s %s: ' "$gdrcopy" "$mode"
        "$binary"
    done
done
