#!/usr/bin/env bash
# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
# Bound the public build script's bare `make -j` without editing that script.
set -eu
if [[ $# == 1 && $1 == -j ]]; then
    set -- "-j${CMAKE_BUILD_PARALLEL_LEVEL:-4}"
fi
exec "${REAL_MAKE:?REAL_MAKE must name the real make executable}" "$@"
