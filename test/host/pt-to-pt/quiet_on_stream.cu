/*
 * Copyright (c) 2018-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#include <cstdio>
#include "nvshmem.h"
#include "nvshmemx.h"

#include "utils.h"

#define NUM_ITERS 100

int main(int argc, char **argv) {
    int status = 0;
    int num_iters = NUM_ITERS;
    hggcStream_t cstrm;

    init_wrapper(&argc, &argv);

    HGGC_CHECK(hggcStreamCreate(&cstrm));

    for (int i = 0; i < num_iters; i++) {
        nvshmemx_quiet_on_stream(cstrm);
        HGGC_CHECK(hggcStreamSynchronize(cstrm));
    }

    HGGC_CHECK(hggcStreamDestroy(cstrm));

    nvshmem_barrier_all();
    finalize_wrapper();

    return status;
}
