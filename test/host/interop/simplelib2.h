/*
 * Copyright (c) 2022, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */
#include <cstdio>
#include "nvshmem.h"
#include "hggc.h"
#include "hggc_runtime.h"

extern "C" {
void simplelib2_init();
int simplelib2_dowork();
void simplelib2_finalize();
}
