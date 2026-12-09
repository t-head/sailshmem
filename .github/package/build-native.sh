#!/usr/bin/env bash
# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
# All compilers, MPI headers, RDMA providers and SDK binaries are native to
# this row's OS. Nothing from the Docker host is linked into the package.
set -eo pipefail
case "$TARGET_OS" in
    ubuntu*)
        bash /checkout/.github/ci/ubuntu-deps.sh build-essential git python3 perl file \
            libopenmpi-dev libboost-all-dev libibverbs-dev librdmacm-dev libnuma-dev
        mpi=/usr/lib/x86_64-linux-gnu/openmpi ;;
    alios7u2|alios8u2|afa3|afa4)
        source /checkout/.github/package/rpm-env.sh
        mpi=/usr/lib64/openmpi ;;
    *) echo "Unsupported OS: $TARGET_OS" >&2; exit 2 ;;
esac
bash /inputs/hpn.bin --install --force
if [[ $TARGET_OS == ubuntu* ]] && ! ldconfig -p | grep -F 'libmpi_cxx.so.40' >/dev/null; then
    apt-get install -y --reinstall openmpi-bin libopenmpi-dev
fi
bash /inputs/sdk.run --prefix=/opt --silent </dev/null
source /opt/PPU_SDK/envsetup.sh
export MPI_HOME="$mpi" DISABLE_LLVM_WERROR=1 CMAKE_BUILD_PARALLEL_LEVEL=4
# The public build script invokes a bare `make -j`. Keep the concurrency limit
# in CI without changing that script.
export REAL_MAKE=$(command -v make)
mkdir -p /opt/ci-bin
ln -sf /checkout/.github/package/make-limit.sh /opt/ci-bin/make
export PATH="/opt/ci-bin:$PATH"
# Use a fixed CMake on every OS, including Focal and EL7 where system CMake
# predates the custom HG language support required by this source tree.
mkdir -p /opt/ci-cmake
tar -xzf /inputs/cmake.tar.gz -C /opt/ci-cmake --strip-components=1
export PATH="/opt/ci-cmake/bin:$MPI_HOME/bin:$PATH"
if [[ $TARGET_OS == alios7u2 ]]; then
    export PATH="/opt/ci-bin:/opt/rh/devtoolset-11/root/usr/bin:$PATH"
    # CMake prefers $PPU_SDK/bin/hgcc over PATH. Select the wrapper through
    # HGCC, while keeping it under the SDK so toolkit-root discovery stays intact.
    export HGCC="$PPU_SDK/bin/hgcc-el7"
    ln -sf /checkout/.github/package/hgcc-el7.sh "$HGCC"
    export REAL_CXX=$(readlink -f "$(command -v c++)")
    ln -sf /checkout/.github/package/cxx-el7.sh /opt/ci-bin/c++
    export LD_LIBRARY_PATH="/opt/ci-lib:${LD_LIBRARY_PATH:-}"
    # GCC uses LIBRARY_PATH for -lstdc++; the native linker uses
    # LD_LIBRARY_PATH for the SDK libraries' indirect dependencies. Neither
    # variable embeds this container path in the packaged executables.
    export LIBRARY_PATH="/opt/ci-lib${LIBRARY_PATH:+:$LIBRARY_PATH}"
    # Exercise an actual HG host link against the SDK before the long build.
    sdk_target="$PPU_SDK/targets/x86_64-linux"
    c++ -std=c++11 -I"$sdk_target/include" -x c++ -c -o /tmp/hgrtc-probe.o - <<'CPP'
#include <hgrtc.h>
int main() { return hgrtcGetErrorString(HGRTC_SUCCESS) == nullptr; }
CPP
    "$HGCC" /tmp/hgrtc-probe.o -L"$sdk_target/lib" -lhgrtc -o /tmp/hgrtc-probe
    c++ /tmp/hgrtc-probe.o -L"$sdk_target/lib" -lhgrtc -o /tmp/hgrtc-cxx-probe
    # After SDK activation, use the same verified interpreter for argparse and CMake.
    export cmake_option="${cmake_option:-} -DPython3_EXECUTABLE:FILEPATH=/usr/bin/python3.6"
    python3 -c 'import os,sys; assert sys.version_info.major == 3 and os.path.samefile(sys.executable, "/usr/bin/python3.6"); print(sys.executable, sys.version)'
fi
cmake --version; c++ --version; hgcc --version; mpicxx --showme:version
grep -F '2.2.1-184ee6' /opt/PPU_SDK/release.yaml || grep -F '2.2.1+184ee6' /opt/PPU_SDK/release.yaml
cp -a /checkout /tmp/sailshmem
cd /tmp/sailshmem
git config --global --add safe.directory "$PWD"
test "$(git rev-parse HEAD)" = "$SOURCE_SHA"
bash build.sh --rebuild
bash .github/package/pack.sh "$PWD" /out "$PACKAGE_NAME" "$SOURCE_SHA"
