/*
 * Copyright (c) 2020, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#include "nvshmem.h"
#include "nvshmemx.h"
#include "utils.h"

#define N 100

int test_wait_until_all_on_stream(uint64_t *flags, int *status, int mype, int npes,
                                  hggcStream_t stream) {
    for (int i = 0; i < npes; i++)
        nvshmemx_signal_op_on_stream(flags + mype, 1, NVSHMEM_SIGNAL_SET, i, stream);
    nvshmemx_quiet_on_stream(stream);
    nvshmemx_uint64_wait_until_all_on_stream(flags, npes, status, NVSHMEM_CMP_EQ, 1, stream);
    HGGC_CHECK(hggcStreamSynchronize(stream));

    uint64_t *flags_h = (uint64_t *)malloc(sizeof(uint64_t) * npes);
    HGGC_CHECK(hggcMemcpy(flags_h, flags, npes * sizeof(uint64_t), hggcMemcpyDeviceToHost));
    /* Check the flags array */
    for (int i = 0; i < npes; i++) {
        if (flags_h[i] != 1) {
            printf("Incorrect flag value = %lu, expected = %lu\n", flags_h[i], (uint64_t)1);
            free(flags_h);
            return 1;
        }
    }

    free(flags_h);
    return 0;
}

int main(int argc, char **argv) {
    int ret_val = 0;
    read_args(argc, argv);
    init_wrapper(&argc, &argv);
    int mype = nvshmem_my_pe();
    int npes = nvshmem_n_pes();

    hggcStream_t stream;
    HGGC_CHECK(hggcStreamCreate(&stream));

    uint64_t *flags = NULL;
    if (use_mmap) {
        flags =
            (uint64_t *)allocate_mmap_buffer(npes * sizeof(uint64_t), _mem_handle_type, use_egm);
    } else {
        flags = (uint64_t *)nvshmem_malloc(npes * sizeof(uint64_t));
    }
    int *status = NULL;
    HGGC_CHECK(hggcMalloc((void **)&status, npes * sizeof(int)));
    HGGC_CHECK(hggcMemset(status, 0, npes * sizeof(int)));
    nvshmem_barrier_all();

    ret_val = test_wait_until_all_on_stream(flags, status, mype, npes, stream);
    HGGC_CHECK(hggcDeviceSynchronize());

    if (use_mmap) {
        free_mmap_buffer(flags);
    } else {
        nvshmem_free(flags);
    }
    HGGC_CHECK(hggcStreamDestroy(stream));
    finalize_wrapper();

    return ret_val;
}
