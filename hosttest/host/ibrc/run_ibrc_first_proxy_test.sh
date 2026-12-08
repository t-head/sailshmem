#!/usr/bin/env bash
set -euo pipefail
test_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
repo_root=$(cd -- "$test_dir/../../.." && pwd)
artifact_dir=$(mktemp -d /tmp/sailshmem-ibrc-first-proxy.XXXXXX)
# The extracted helpers use QP constants, not generated release metadata.
mkdir -p "$artifact_dir/non_abi"
printf '#pragma once\n' > "$artifact_dir/non_abi/nvshmem_version.h"
printf 'Test binaries: %s\n' "$artifact_dir"
emit_source() {
    printf '#include <climits>\n'
    awk '
        /^enum \{/ { block=$0; emit=1; found=0; next }
        emit { block=block "\n" $0 }
        /NVSHMEM_TRANSPORT_ATTR_SKIP_PROXY_POOL_FENCE/ { found=1 }
        emit && /^};/ { if (found) { print block; exit }; emit=0 }
    ' "$repo_root/src/include/internal/host_transport/transport.h"
    printf '#include "%s/ibrc_first_proxy_test.cpp"\n' "$test_dir"
    for signature in 'static int ibrc_get_transport_attr(' 'static int ibrc_resolve_qp_index(' 'static int nvshmemt_ibrc_quiet(' 'static int nvshmemt_ibrc_fence('; do
        awk -v signature="$signature" '
            index($0, signature) == 1 { emit=1; found=1 }
            emit { print }
            emit && /^}/ { exit }
            END { if (!found) exit 1 }
        ' "$repo_root/src/modules/transport/ibrc/ibrc.cpp"
    done
    awk '
        /^inline int process_channel_fence\(/ { emit=1; found=1 }
        emit { print }
        emit && /^}/ { exit }
        END { if (!found) exit 1 }
    ' "$repo_root/src/host/proxy/proxy.cpp"
    awk '
        /^int nvshmemt_ib_common_fence\(/ { emit=1; found=1 }
        emit {
            gsub(/nvshmemt_ib_common_fence/, "nvshmemt_ib_common_fence_actual")
            print
        }
        emit && /^}/ { exit }
        END { if (!found) exit 1 }
    ' "$repo_root/src/modules/transport/common/transport_ib_common.cpp"
}
for mode in normal ubsan; do
    flags=(-std=c++17 -O2 -Wall -Wextra -Werror)
    if [[ "$mode" == ubsan ]]; then
        flags+=(-fsanitize=undefined -fsanitize-undefined-trap-on-error -fno-sanitize-recover=all)
    fi
    binary="$artifact_dir/first_proxy_$mode"
    emit_source | "${CXX:-g++}" "${flags[@]}" -I "$artifact_dir" -I "$repo_root/src/include" -x c++ - -o "$binary"
    printf '%s: ' "$mode"
    "$binary"
done
