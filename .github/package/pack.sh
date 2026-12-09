#!/usr/bin/env bash
# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
# Keep the comm_pipelines native layout. Do not check out nvshmem-wrapper,
# transform headers, or produce a second CUDA compatibility tarball.
set -euo pipefail
src=${1:?}; out=${2:?}; name=${3:?}; sha=${4:?}
stage=$(mktemp -d)
trap 'rm -rf -- "$stage"' EXIT
root=$stage/sailSHMEM
mkdir -p "$root/bin" "$out"
cp -a "$src/build/src/lib" "$src/build/src/include" "$src/envsetup.sh" \
    "$src/LICENSE" "$src/License.txt" "$src/NOTICE" "$root/"
cp "$src/build/src/bin/sailshmem-info" "$root/bin/"
for subdir in examples perftest/{device/{pt-to-pt,coll},host/{pt-to-pt,coll,init}}; do
    mkdir -p "$root/bin/$subdir"
    [[ -d $src/build/$subdir ]] || continue  # Some examples are optional per SDK.
    find "$src/build/$subdir" -name CMakeFiles -prune -o -type f -perm -100 \
        -exec cp -p {} "$root/bin/$subdir/" \;
done
for member in include/nvshmem.h lib/libsailshmem_host.so lib/libsailshmem_device.a \
              lib/sailshmem_bootstrap_mpi.so envsetup.sh; do test -s "$root/$member"; done
for member in bin/sailshmem-info bin/perftest/device/pt-to-pt/shmem_put_bw; do test -x "$root/$member"; done
printf 'package=%s\nsource=%s\nsdk=%s\nhpn=%s\n' "$name" "$sha" "$SDK_NAME" "$HPN_NAME" > "$root/BUILD-INFO"
archive() {
    local file=$1.tar.gz
    shift
    COPYFILE_DISABLE=1 tar -czf "$out/$file" -C "$stage" "$@"
    (cd "$out" && tar -tzf "$file" >/dev/null && {
        if command -v sha256sum >/dev/null; then sha256sum "$file"; else shasum -a 256 "$file"; fi
    } > "$file.sha256")
}
archive "$name" sailSHMEM

if [[ -n ${FOR_TEST_NAME:-} ]]; then
    [[ $name == sailSHMEM_hggcrt13_ubuntu2404 && $FOR_TEST_NAME == "${name}_for_test" ]]
    mv "$root" "$stage/sailSHMEM_build"
    printf 'test_bundle=%s\n' "$FOR_TEST_NAME" >> "$stage/sailSHMEM_build/BUILD-INFO"
    # Export the tested commit, not the worktree: no .git, untracked installers,
    # checkout credentials, or compiler caches. The SDK is supplied by the test host.
    git -C "$src" archive --format=tar --prefix=sailSHMEM/ "$sha" -- . \
        ':(exclude)build' ':(exclude,glob)**/PPU_SDK/**' ':(exclude,glob)**/*.run' \
        ':(exclude,glob)**/nvshmem-wrapper/**' | tar -xf - -C "$stage"
    python3 "$(dirname "$0")/stage-test-build.py" "$src/build" "$stage"
    test -s "$root/perftest/perftestRunner.py"
    test -x "$root/build/perftest/device/pt-to-pt/shmem_put_bw"
    archive "$FOR_TEST_NAME" sailSHMEM_build sailSHMEM
fi
