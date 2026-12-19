#!/usr/bin/env bash
# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
# Apply the SDK-compatible C++ runtime to CXX links as well as HG links.
set -eu
exec "${REAL_CXX:?REAL_CXX is required}" -L/opt/ci-lib "$@"
