/*
 * Copyright (c) 2018-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#include "coll_test.h"
int coll_max_iters = BARRIER_MAX_ITERS;

int main(int c, char *v[]) {
    int status = 0;
    int mype;
    size_t size = 1;
    int iters = BARRIER_MAX_ITERS;
    int skip = BARRIER_MAX_SKIP;
    float ms = 0;
    hggcEvent_t start_event, stop_event;
    hggcStream_t stream;
    double latency_value;

    init_wrapper(&c, &v);

    mype = nvshmem_my_pe();
#ifdef _NVSHMEM_DEBUG
    int npes = nvshmem_n_pes();
#endif
    HGGC_CHECK(hggcStreamCreateWithFlags(&stream, hggcStreamNonBlocking));
    HGGC_CHECK(hggcEventCreate(&start_event));
    HGGC_CHECK(hggcEventCreate(&stop_event));

    DEBUG_PRINT("SHMEM: [%d of %d] hello shmem world! \n", mype, npes);

    for (iters = 0; iters < skip; iters++) {
        nvshmemx_barrier_all_on_stream(stream);
    }
    HGGC_CHECK(hggcStreamSynchronize(stream));
    nvshmem_barrier_all();

    HGGC_CHECK(hggcEventRecord(start_event, stream));
    for (iters = 0; iters < coll_max_iters; iters++) {
        nvshmemx_barrier_all_on_stream(stream);
    }
    HGGC_CHECK(hggcEventRecord(stop_event, stream));
    HGGC_CHECK(hggcStreamSynchronize(stream));
    HGGC_CHECK(hggcEventElapsedTime(&ms, start_event, stop_event));

    if (!mype) {
        latency_value = (ms / coll_max_iters) * 1000;
        print_table_basic("barrier_all_on_stream", "None", "size (Bytes)", "latency", "us", '-',
                          &size, &latency_value, 1);
    }

    nvshmem_barrier_all();

    HGGC_CHECK(hggcStreamDestroy(stream));
    HGGC_CHECK(hggcEventDestroy(start_event));
    HGGC_CHECK(hggcEventDestroy(stop_event));

    finalize_wrapper();

    return status;
}
