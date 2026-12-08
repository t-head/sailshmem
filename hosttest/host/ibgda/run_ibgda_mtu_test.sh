#!/usr/bin/env bash
set -euo pipefail

test_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
repo_root=$(cd -- "$test_dir/../../.." && pwd)
artifact_dir=$(mktemp -d /tmp/sailshmem-mtu-test.XXXXXX)
printf 'Test binaries: %s\n' "$artifact_dir"

for mode in normal ubsan; do
    flags=(-std=c++11 -O2 -Wall -Wextra -Werror -pedantic)
    if [[ "$mode" == ubsan ]]; then
        flags+=(-fsanitize=undefined -fsanitize-undefined-trap-on-error -fno-sanitize-recover=all)
    fi
    binary="$artifact_dir/mtu_$mode"
    "${CXX:-g++}" "${flags[@]}" -I "$repo_root/src/modules/transport/ibgda" \
        "$test_dir/ibgda_mtu_test.cpp" -o "$binary"
    printf '%s: ' "$mode"
    "$binary"
done
