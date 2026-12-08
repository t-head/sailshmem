#!/usr/bin/env bash

SAILSHMEM_PATH="$(cd "$(dirname "${BASH_SOURCE[0]}")" >/dev/null && pwd)"

MODE=REL

if [ "$1" = "dev" ];then
    MODE=DEV
fi

if [ "$MODE" = "REL" ]; then
    echo "Setup sailSHMEM environment for Release"
    export SAILSHMEM_DIR=${SAILSHMEM_PATH}
    export LD_LIBRARY_PATH=${SAILSHMEM_PATH}/lib:${LD_LIBRARY_PATH}
else
    echo "Setup sailSHMEM environment for Development"
    export SAILSHMEM_HOME=${SAILSHMEM_PATH}
    export SAILSHMEM_DIR=${SAILSHMEM_PATH}/build/src
    export LD_LIBRARY_PATH=${SAILSHMEM_PATH}/build/src/lib:${LD_LIBRARY_PATH}
fi
