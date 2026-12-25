#!/usr/bin/env bash
# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
# hgcc does not consistently honor LIBRARY_PATH. Make the C++ runtime search
# path explicit so CMake observes and reuses it for every HG host link.
set -eu
exec "${PPU_SDK:?PPU_SDK is required}/bin/hgcc" -L/opt/ci-lib "$@"
