#!/usr/bin/env bash
set -euo pipefail
test_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
repo_root=$(cd -- "$test_dir/../../.." && pwd)
artifact_dir=$(mktemp -d /tmp/sailshmem-ibgda-descriptor.XXXXXX)
printf 'Test binaries: %s\n' "$artifact_dir"

extract_func() {
    local file="$1" pattern="$2"
    awk -v pat="$pattern" '
        $0 ~ pat { emit=1; found=1 }
        emit { print }
        emit && /^}/ { exit }
        END { if (!found) exit 1 }
    ' "$file"
}

emit_source() {
    local ibgda_dir="$repo_root/src/modules/transport/ibgda"
    printf '#include "%s/ibgda_descriptor_test.cpp"\n' "$test_dir"
    awk '
        /^static inline int ibgda_resolve_qp_pkey_index[(]/ { emit=1; found=1 }
        emit && /^#endif/ { exit }
        emit { print }
        END { if (!found) exit 1 }
    ' "$ibgda_dir/ibgda_internal.h"
    extract_func "$ibgda_dir/ibgda_eic.cpp" '^static int ibgda_eic_qp_rst2init[(]'
    extract_func "$ibgda_dir/ibgda_eic.cpp" '^static int ibgda_eic_rc_init2rtr[(]'
    extract_func "$ibgda_dir/ibgda_eic.cpp" '^static int ibgda_eic_qp_rtr2rts[(]'
    extract_func "$ibgda_dir/ibgda_troce.cpp" '^static int ibgda_troce_qp_rst2init[(]'
    extract_func "$ibgda_dir/ibgda_troce.cpp" '^static int ibgda_troce_qp_rtr2rts[(]'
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
