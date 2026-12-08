/*
 * Copyright (c) 2018-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#include "internal/host/util.h"
#include "internal/non_abi/nvshmemi_h_to_d_sync_defs.cuh"

static int nvshmemi_quiet_maxblocksize = -1;

void nvshmemi_call_proxy_quiet_entrypoint(hggcStream_t cstrm) {
    if (nvshmemi_quiet_maxblocksize == -1) {
        int tmp;
        HGGC_RUNTIME_CHECK(hggcOccupancyMaxPotentialBlockSize(
            &tmp, (int *)&nvshmemi_quiet_maxblocksize, nvshmemi_proxy_quiet_entrypoint));
    }
    int status = hggcLaunchKernel((const void *)nvshmemi_proxy_quiet_entrypoint, 1,
                                  nvshmemi_quiet_maxblocksize, NULL, 0, cstrm);
    if (status) {
        NVSHMEMI_ERROR_PRINT("hggcLaunchKernel() failed in nvshmem_quiet_on_stream \n");
    }
}
