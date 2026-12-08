/*
 * Copyright (c) 2019-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include <assert.h>
#include <hggc.h>
#include <hggc_runtime.h>
#include <getopt.h>
#include "utils.h"

enum class SMEMToggle { DISABLE, ENABLE };

template <SMEMToggle SMEM_MODE>
class smem_registration_guard {
   public:
    __device__ smem_registration_guard(void *smem, int smem_size) {
        if constexpr (SMEM_MODE == SMEMToggle::ENABLE) {
            nvshmemx_give_smem(smem, smem_size);
            __syncthreads();
        } else {
            (void)smem;
            (void)smem_size;
        }
    }

    __device__ ~smem_registration_guard() {
        if constexpr (SMEM_MODE == SMEMToggle::ENABLE) {
            __syncthreads();
            nvshmemx_release_smem();
        }
    }
};

template <SMEMToggle SMEM_MODE, bool USE_BULK>
__global__ void bw(double *data_d, volatile unsigned int *counter_d, int len, int pe,
                  int iter, unsigned int logical_blocks) {
    extern __shared__ char nvshmem_smem[];
    int smem_size =
        (SMEM_MODE == SMEMToggle::ENABLE) ? nvshmemx_ask_smem(NVSHMEMX_SMEM_RECOMMENDED) : 0;
    smem_registration_guard<SMEM_MODE> smem_guard(nvshmem_smem, smem_size);
    int i, peer;
    unsigned int counter;
    int tid = (threadIdx.x * blockDim.y * blockDim.z + threadIdx.y * blockDim.z + threadIdx.z);
    int bid = blockIdx.x;
    int nblocks = logical_blocks;

    peer = !pe;
    for (i = 0; i < iter; i++) {
        if (USE_BULK) {
            nvshmemx_double_get_nbi_block_bulk(data_d + (bid * (len / nblocks)),
                                               data_d + (bid * (len / nblocks)), len / nblocks, peer);
        } else {
            nvshmemx_double_get_nbi_block(data_d + (bid * (len / nblocks)),
                                          data_d + (bid * (len / nblocks)), len / nblocks, peer);
        }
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

    // synchronizing across blocks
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
}

typedef void (*bw_fn_t)(double *data_d, volatile unsigned int *counter_d, int len, int pe,
                        int iter, unsigned int logical_blocks);

int main(int argc, char *argv[]) {
    int mype, npes;
    double *data_d = NULL;
    unsigned int *counter_d = nullptr;

    read_args(argc, argv, max_grid_sync_ctas);
    int max_blocks = num_blocks, max_threads = threads_per_block;
    int array_size, i;
    void **h_tables;
    uint64_t *h_size_arr;
    double *h_bw = NULL, *h_bw_total = NULL;
    double *d_bw = NULL, *d_bw_sum = NULL;

    bw_fn_t bw_fn;
    if (use_smem && use_bulk) {
        bw_fn = bw<SMEMToggle::ENABLE, true>;
    } else if (use_smem && !use_bulk) {
        bw_fn = bw<SMEMToggle::ENABLE, false>;
    } else if (!use_smem && use_bulk) {
        bw_fn = bw<SMEMToggle::DISABLE, true>;
    } else {
        bw_fn = bw<SMEMToggle::DISABLE, false>;
    }
    int smem_size = use_smem ? nvshmemx_ask_smem(NVSHMEMX_SMEM_RECOMMENDED) : 0;
    int iter = iters;
    int skip = warmup_iters;

    float milliseconds;
    hggcEvent_t start, stop;

    init_wrapper(&argc, &argv);

    HGGC_CHECK(hggcEventCreate(&start));
    HGGC_CHECK(hggcEventCreate(&stop));

    mype = nvshmem_my_pe();
    npes = nvshmem_n_pes();

    if (npes != 2) {
        fprintf(stderr, "This test requires exactly two processes \n");
        goto finalize;
    }
    if (use_smem) {
        if (use_bulk) {
            HGGC_CHECK(hggcFuncSetAttribute(bw<SMEMToggle::ENABLE, true>,
                                            hggcFuncAttributeMaxDynamicSharedMemorySize, smem_size));
        } else {
            HGGC_CHECK(hggcFuncSetAttribute(bw<SMEMToggle::ENABLE, false>,
                                            hggcFuncAttributeMaxDynamicSharedMemorySize, smem_size));
        }
    }
    if (use_mmap) {
        data_d = (double *)allocate_mmap_buffer(max_size, mem_handle_type, use_egm, true);
        DEBUG_PRINT("Allocated mmap buffer\n");
    } else {
        data_d = (double *)nvshmem_malloc(max_size);
        DEBUG_PRINT("Allocated nvshmem malloc buffer\n");
        HGGC_CHECK(hggcMemset(data_d, 0, max_size));
    }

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
        d_bw = (double *)nvshmem_malloc(sizeof(double));
        d_bw_sum = (double *)nvshmem_malloc(sizeof(double));
    }

    HGGC_CHECK(hggcMalloc((void **)&counter_d, sizeof(unsigned int) * 2));
    HGGC_CHECK(hggcMemset(counter_d, 0, sizeof(unsigned int) * 2));

    HGGC_CHECK(hggcDeviceSynchronize());

    if (bidirectional || mype == 0) {
        i = 0;
        for (int size = min_size; size <= max_size; size *= step_factor) {
            h_size_arr[i] = size;
            int count = size / sizeof(double);

            HGGC_CHECK(hggcMemset(counter_d, 0, sizeof(unsigned int) * 2));
            perftest_launch_grid_sync(bw_fn, max_blocks, max_threads, smem_size, 0, data_d,
                                      counter_d, count, mype, skip);
            HGGC_CHECK(hggcDeviceSynchronize());
            HGGC_CHECK(hggcMemset(counter_d, 0, sizeof(unsigned int) * 2));

            hggcEventRecord(start);
            perftest_launch_grid_sync(bw_fn, max_blocks, max_threads, smem_size, 0, data_d,
                                      counter_d, count, mype, iter);
            hggcEventRecord(stop);

            HGGC_CHECK(hggcGetLastError());
            HGGC_CHECK(hggcEventSynchronize(stop));

            hggcEventElapsedTime(&milliseconds, start, stop);
            h_bw[i] = size / (milliseconds * (B_TO_GB / (iter * MS_TO_S)));
            nvshmem_barrier_all();

            /* Sum all h_bw of each PE for bidirectional mode. */
            if (bidirectional) {
                HGGC_CHECK(hggcMemcpy(d_bw, &h_bw[i], sizeof(double), hggcMemcpyDefault));
                nvshmem_double_sum_reduce(NVSHMEM_TEAM_WORLD, d_bw_sum, d_bw, 1);
                HGGC_CHECK(hggcMemcpy(&h_bw_total[i], d_bw_sum, sizeof(double), hggcMemcpyDefault));
            }

            i++;
        }
    } else {
        for (int size = min_size; size <= max_size; size *= step_factor) {
            nvshmem_barrier_all();
        }
    }

    if (mype == 0) {
        double *p_h_bw_tmp = bidirectional ? h_bw_total : h_bw;
        const char *const test_name = bidirectional ? "shmem_get_bw_bidi" : "shmem_get_bw_uni";
        print_table_basic(test_name, "None", "size (Bytes)", "BW", "GB/sec", '+', h_size_arr,
                          p_h_bw_tmp, i);
    }

finalize:

    if (data_d) {
        if (use_mmap) {
            free_mmap_buffer(data_d);
        } else {
            nvshmem_free(data_d);
        }
    }
    if (counter_d) hggcFree(counter_d);
    if (bidirectional) {
        if (h_bw_total) free(h_bw_total);
        if (d_bw) nvshmem_free(d_bw);
        if (d_bw_sum) nvshmem_free(d_bw_sum);
    }
    if (h_tables) free_tables(h_tables, 2);
    finalize_wrapper();

    return 0;
}
