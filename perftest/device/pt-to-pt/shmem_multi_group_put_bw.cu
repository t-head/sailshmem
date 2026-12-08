/*
 * Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include <assert.h>
#include <hggc.h>
#include <hggc_runtime.h>
#include <getopt.h>
#include "utils.h"
#include <iostream>
#include <string>
#include <map>


__global__ void bw(int8_t *data_d, volatile unsigned int *counter_d, int len, int pe, int peer,
                  int iter, unsigned int logical_blocks) {
    int i;
    unsigned int counter;
    int tid = (threadIdx.x * blockDim.y * blockDim.z + threadIdx.y * blockDim.z + threadIdx.z);
    int bid = blockIdx.x;
    int nblocks = logical_blocks;
    int wid = (bid * blockDim.x * blockDim.y * blockDim.z + tid) / 32;

    for (i = 0; i < iter; i++) {
        nvshmemx_int8_put_nbi_warp(data_d + (wid * (len)),
                                      data_d + (wid * (len)), len, peer);

        // synchronizing across blocks
        __syncthreads();
        if (!tid) {
            __threadfence();
            counter = atomicInc((unsigned int *)counter_d, UINT_MAX);
            if (counter == (logical_blocks * (i + 1) - 1)) {
                *(counter_d + 1) += 1;
            }
            while (*(counter_d + 1) != i + 1)
                ;
        }
        __syncthreads();
    }

    // synchronize and call nvshme_quiet
    __syncthreads();
    if (!tid) {
        __threadfence();
        counter = atomicInc((unsigned int *)counter_d, UINT_MAX);
        if (counter == (logical_blocks * (i + 1) - 1)) {
            nvshmem_quiet();
            *(counter_d + 1) += 1;
        }
        while (*(counter_d + 1) != i + 1)
            ;
    }
    __syncthreads();
}

int test_main(int mype, int peer) {
    int8_t *data_d = NULL;
    unsigned int *counter_d = nullptr;

    int max_blocks = num_blocks, max_threads = threads_per_block;
    int num_warps = (max_threads + 31) / 32 * max_blocks;

    int array_size, i;
    void **h_tables = nullptr;
    uint64_t *h_size_arr;
    double *h_bw = NULL, *h_bw_total = NULL;
    double *d_bw = NULL, *d_bw_sum = NULL;

    int iter = iters;
    int skip = warmup_iters;

    float milliseconds;
    hggcEvent_t start, stop;

    HGGC_CHECK(hggcEventCreate(&start));
    HGGC_CHECK(hggcEventCreate(&stop));

    array_size = max_size_log;
    alloc_tables(&h_tables, 2, array_size);
    h_size_arr = (uint64_t *)h_tables[0];
    h_bw = (double *)h_tables[1];

    if (bidirectional) {
        h_bw_total = (double *)malloc(sizeof(double) * array_size);

        if (!h_bw_total) {
            fprintf(stderr, "Error: Unable to malloc on the host.\n");
            exit(1);
        }

        memset(h_bw_total, 0, sizeof(double) * array_size);

        /* Allocate on GPU. */
        HGGC_CHECK(hggcMalloc((void **)&d_bw, sizeof(double)));
        HGGC_CHECK(hggcMalloc((void **)&d_bw_sum, sizeof(double)));
    }

    data_d = (int8_t *)nvshmem_malloc(max_size);
    HGGC_CHECK(hggcMemset(data_d, 0, max_size));

    HGGC_CHECK(hggcMalloc((void **)&counter_d, sizeof(unsigned int) * 2));
    HGGC_CHECK(hggcMemset(counter_d, 0, sizeof(unsigned int) * 2));

    for (int times = 0; times < 10; times++) {
        HGGC_CHECK(hggcDeviceSynchronize());

        i = 0;
        for (size_t size = min_size; size <= max_size; size *= step_factor) {
            h_size_arr[i] = size;
            int count = size / sizeof(int8_t) / num_warps;
            HGGC_CHECK(hggcMemset(counter_d, 0, sizeof(unsigned int) * 2));

            perftest_launch_grid_sync(bw, max_blocks, max_threads, 0, 0, data_d, counter_d,
                                      count, mype, peer, skip);
            HGGC_CHECK(hggcGetLastError());
            HGGC_CHECK(hggcDeviceSynchronize());
            HGGC_CHECK(hggcMemset(counter_d, 0, sizeof(unsigned int) * 2));
            nvshmem_barrier_all();

            HGGC_CHECK(hggcEventRecord(start));
            perftest_launch_grid_sync(bw, max_blocks, max_threads, 0, 0, data_d, counter_d,
                                      count, mype, peer, iter);
            HGGC_CHECK(hggcEventRecord(stop));

            HGGC_CHECK(hggcGetLastError());
            HGGC_CHECK(hggcEventSynchronize(stop));

            HGGC_CHECK(hggcEventElapsedTime(&milliseconds, start, stop));
            h_bw[i] = size / (milliseconds * (B_TO_GB / (iter * MS_TO_S)));
            nvshmem_barrier_all();

            i++;
        }

        double *p_h_bw_tmp = h_bw;
        const char *const test_name = "shmem_multi_group_put_bw";
        std::string sub_job_name_str = std::to_string(mype);
        const char *const sub_job_name = sub_job_name_str.c_str();
        print_table_basic(test_name, sub_job_name, "size (Bytes)", "BW", "GB/sec", '+', h_size_arr,
                        p_h_bw_tmp, i);
    }

    if (data_d) nvshmem_free(data_d);
    if (counter_d) hggcFree(counter_d);
    if (bidirectional) {
        if (h_bw_total) free(h_bw_total);
        if (d_bw) hggcFree(d_bw);
        if (d_bw_sum) hggcFree(d_bw_sum);
    }
    if (h_tables) free_tables(h_tables, 2);
    finalize_wrapper();

    return 0;
}

int main(int argc, char *argv[]) {
    int mype, npes;
    int local_size = -1;
    int peer;
    read_args(argc, argv, max_grid_sync_ctas);
    init_wrapper(&argc, &argv);
    int cur_dev = -1;
    HGGC_CHECK(hggcGetDevice(&cur_dev));

    get_local_size(&local_size);
    assert(local_size > 0);

    mype = nvshmem_my_pe();
    npes = nvshmem_n_pes();

    peer = (mype + local_size) % (2 * local_size);
    DEBUG_PRINT("npes %d mype %d peer %d cur_dev %d\n", npes, mype, peer, cur_dev);
    test_main(mype, peer);
}
