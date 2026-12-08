#!/usr/bin/env bash
set -euo pipefail
test_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
repo_root=$(cd -- "$test_dir/../../.." && pwd)
artifact_dir=$(mktemp -d /tmp/sailshmem-provider-scope.XXXXXX)
printf 'Test binaries: %s\n' "$artifact_dir"
emit_function() {
    awk -v signature="$1" '
        index($0, signature) == 1 { emit=1; found=1 }
        emit { print }
        emit && /^}/ { exit }
        END { if (!found) exit 1 }
    ' "$2"
}
emit_filter() {
    printf 'static bool filter_%s(const filter_options &options, const char *name) { return nvshmemt_check_hca_prefix(&options, name); }\n' "$1"
}

emit_source() {
    printf '#include <initializer_list>\n#include "%s/provider_scope_test.cpp"\n' "$test_dir"
    printf '#define NVSHMEMI_ENV_DEF(NAME, KIND, DEFAULT, ...) static const char *hca_default() { return DEFAULT; }\n'
    awk '
        /^NVSHMEMI_ENV_DEF\(HCA_PREFIX,/ { emit=1; found=1 }
        emit { print }
        emit && /\)$/ { exit }
        END { if (!found) exit 1 }
    ' "$repo_root/src/modules/transport/common/env_defs.h"
    printf '#undef NVSHMEMI_ENV_DEF\n'
    for signature in 'static inline const char *nvshmemi_getenv_helper(' \
                     'static inline const char *nvshmemi_getenv(' \
                     'static inline int nvshmemi_getenv_string('; do
        emit_function "$signature" "$repo_root/src/include/bootstrap_host_transport/env_defs_internal.h"
    done
    emit_function 'nic_provider_type_t nic_provider_from_name(' \
        "$repo_root/src/modules/transport/common/nic_detect.cpp"
    emit_function 'nic_provider_type_t nic_provider_from_ibv_device(' \
        "$repo_root/src/modules/transport/common/nic_detect.cpp"
    emit_function 'nic_provider_type_t nic_detect_provider(' \
        "$repo_root/src/modules/transport/common/nic_provider.cpp"
    emit_function 'inline const struct ibrc_nic_ops *ibrc_ops_for_provider(' \
        "$repo_root/src/modules/transport/ibrc/ibrc_nic_ops.h"
    emit_function 'bool nvshmemt_check_hca_prefix(' "$repo_root/src/modules/transport/common/transport_ib_common.cpp"
    for transport in ibrc ibgda; do emit_filter "$transport"; done
}
for mode in normal ubsan; do
    flags=(-std=c++11 -O2 -Wall -Wextra -Werror)
    if [[ "$mode" == ubsan ]]; then
        flags+=(-fsanitize=undefined -fsanitize-undefined-trap-on-error -fno-sanitize-recover=all)
    fi
    binary="$artifact_dir/provider_scope_$mode"
    emit_source | "${CXX:-g++}" "${flags[@]}" -I "$repo_root/src/include" \
        -I "$repo_root/src/modules/transport/common" -x c++ - -o "$binary"
    printf '%s: ' "$mode"
    "$binary"
done
