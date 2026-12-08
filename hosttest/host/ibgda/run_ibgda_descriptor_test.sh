#!/usr/bin/env bash
set -euo pipefail
test_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
repo_root=$(cd -- "$test_dir/../../.." && pwd)
artifact_dir=$(mktemp -d /tmp/sailshmem-ibgda-descriptor.XXXXXX)
printf 'Test binaries: %s\n' "$artifact_dir"
emit_source() {
    printf '#include "%s/ibgda_descriptor_test.cpp"\n' "$test_dir"
    awk '
        /^static int ibgda_eic_rc_init2rtr\(/ { emit=1; found=1 }
        emit { print }
        emit && /^}/ { exit }
        END { if (!found) exit 1 }
    ' "$repo_root/src/modules/transport/ibgda/ibgda_eic.cpp"
}
for mode in normal ubsan; do
    flags=(-std=c++17 -O2 -Wall -Wextra -Werror)
    if [[ "$mode" == ubsan ]]; then
        flags+=(-fsanitize=undefined -fsanitize-undefined-trap-on-error -fno-sanitize-recover=all)
    fi
    binary="$artifact_dir/descriptor_$mode"
    emit_source | "${CXX:-g++}" "${flags[@]}" -I "$repo_root/src/include" \
        -I "$repo_root/src/modules/transport/ibgda" -x c++ - -o "$binary"
    printf '%s: ' "$mode"
    "$binary"
done
