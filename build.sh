#!/usr/bin/env bash
set -e
#set -x

ARGPARSE_DESCRIPTION="sailShmem build script"      # this is optional
source $(dirname $0)/argparse.bash || exit 1
argparse "$@" <<EOF || exit 1
parser.add_argument('--rebuild', default=False, action='store_true', help="clean and rebuild")
parser.add_argument('--build_bc', default=False, action='store_true', help="build bc")
parser.add_argument('--debug', default=False, action='store_true', help="build debug version, otherwise build release")
parser.add_argument('--verbose', default=False, action='store_true', help="show more compile message")
parser.add_argument('--use_simd', default=False, action='store_true', help="use simd to compile, default is simt")
parser.add_argument('--ppu_archs', default='', type=str, help="set ppu archs (semicolon- or comma-separated; empty defaults to all-ppu)")
parser.add_argument('--timeout_polling', default=False, action='store_true', help="poll timeout, for debug hang, default is false.")
parser.add_argument('--keep', default=False, action='store_true', help="compile with keep or not, default no keep")
parser.add_argument('--gdrcopy', default=False, action='store_true', help="compile with gdrcopy")
parser.add_argument('--install_dir', default="", type=str, help="install directory")
parser.add_argument('--gdrcopy_home', default=os.getenv("GDRCOPY_HOME", ""), type=str, help="set gdrcopy_home")
parser.add_argument('--mpi_home', default=os.getenv("MPI_HOME"), type=str, help="set mpi_home")
parser.add_argument('--mlx5_lib', default=os.getenv("MLX5_LIB"), type=str, help="set mlx5_lib")
parser.add_argument('--code_coverage', default=False, action='store_true', help="enable code coverage")
EOF

if [[ $REBUILD ]]; then
    if [[ -d build ]]; then
        rm -rf build
        echo "Delete the build directory and rebuild"
    fi

    if [[ -d .wheel-tmp ]]; then
        rm -rf .wheel-tmp
    fi

    if [[ -d dist ]]; then
        rm -rf dist
    fi
fi

if [[ $VERBOSE ]]; then
    cmake_option="${cmake_option} -DCMAKE_VERBOSE_MAKEFILE:BOOL=ON"
else
    cmake_option="${cmake_option} -DCMAKE_VERBOSE_MAKEFILE:BOOL=OFF"
fi

if [[ $USE_SIMD ]]; then
    cmake_option="${cmake_option} -DUSE_SIMD=$USE_SIMD"
    echo "use simd to build"
else
    echo "use simt to build"
fi

if [[ $KEEP ]]; then
    cmake_option="${cmake_option} -DKEEP=$KEEP"
    echo "keep temps"
fi

if [[ $MPI_HOME && ( -f "$MPI_HOME/include/mpi.h" || -f "$MPI_HOME/lib/libmpi.so" ) ]]; then
    echo "set MPI_HOME=$MPI_HOME"
else
    MPI_HOME=""
    paths=("/usr/local/mpi"
           "/usr/local/openmpi"
           "/usr/lib64/openmpi"
           "/usr/lib/x86_64-linux-gnu/openmpi"
           "/usr/lib/aarch64-linux-gnu/openmpi")

    for path in "${paths[@]}"; do
        if [[ -f "$path/include/mpi.h" || -f "$path/lib/libmpi.so" ]]; then
            MPI_HOME=$path
            echo "set MPI_HOME=$MPI_HOME"
            break
        fi
    done

    if [[ -z $MPI_HOME ]]; then
        echo "mpi.h not found, using system path"
    fi
fi
cmake_option="${cmake_option} -DCMAKE_INCLUDE_PATH=${MPI_HOME}/include"

# Check if GDRCOPY_HOME is empty
if [[ $GDRCOPY ]]; then
    if [ -z "$GDRCOPY_HOME" ]; then
        echo "Error: GDRCOPY_HOME is not set."
        echo "set GDRCOPY_HOME with export or "
        echo "bash ./build.sh --gdrcopy_home your_gdrcopy_home"
        exit 1
    fi
fi

if [[ $MLX5_LIB && -f "${MLX5_LIB}" ]]; then
    echo "set MLX5_LIB=${MLX5_LIB}"
else
    MLX5_LIB=""
    paths=("/usr/local/lib64"
           "/usr/lib64"
           "/usr/lib/x86_64-linux-gnu")

    for path in "${paths[@]}"; do
        if [[ -f "$path/libmlx5.so" ]]; then
            MLX5_LIB="$path/libmlx5.so"
            echo "set MLX5_LIB=${MLX5_LIB}"
            break
        fi
    done

    if [[ -z $MLX5_LIB ]]; then
        echo "libmlx5.so not found, using system path"
    fi
fi
cmake_option="${cmake_option} -DMLX5_lib=${MLX5_LIB}"

if [ -n "$INSTALL_DIR" ]; then
    cmake_option="${cmake_option} -DCMAKE_INSTALL_PREFIX=${install_dir}"
fi

if [ -n "$PPU_ARCHS" ]; then
    cmake_option="${cmake_option} -DCMAKE_HG_ARCHITECTURES=${PPU_ARCHS}"
fi

echo "CMAKE_OPTION: ${cmake_option}"

# Build environment variables
NVSHMEM_CLANG_DIR=$PPU_SDK/bin                      \
NVSHMEM_BUILD_BITCODE_LIBRARY=$BUILD_BC             \
NVSHMEM_BUILD_PYTHON_LIB=$BUILD_PY                  \
NVSHMEM_BUILD_RPM_PACKAGE=0                         \
NVSHMEM_BUILD_DEB_PACKAGE=0                         \
NVSHMEM_BUILD_TGZ_PACKAGE=0                         \
NVSHMEM_BUILD_HYDRA_LAUNCHER=0                      \
NVSHMEM_BUILD_TXZ_PACKAGE=0                         \
NVSHMEM_TEST_STATIC_LIB=0                           \
NVSHMEM_SHMEM_SUPPORT=0                             \
NVSHMEM_UCX_SUPPORT=0                               \
NVSHMEM_USE_NCCL=0                                  \
NVSHMEM_IBGDA_SUPPORT=1                             \
NVSHMEM_PMIX_SUPPORT=0                              \
NVSHMEM_TIMEOUT_DEVICE_POLLING=$TIMEOUT_POLLING     \
NVSHMEM_USE_GDRCOPY=$GDRCOPY                        \
NVSHMEM_DEBUG=$DEBUG                                \
SAILSHMEM_CODE_COVERAGE=$CODE_COVERAGE              \
GDRCOPY_HOME=$GDRCOPY_HOME                          \
MPI_HOME=$MPI_HOME                                  \
cmake -S . -B build/ ${cmake_option}

cd build
make -j
