/*
 * Copyright (c) 2018-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */


#define CUMODULE_NAME "shmem_get_latency.hgbin"

#include <stdio.h>
#include <assert.h>
#include <hggc.h>
#include <hggc_runtime.h>
#include <unistd.h>
#include "utils.h"

#define THREADS_PER_WARP 32

#if defined __cplusplus || defined NVSHMEM_HOSTLIB_ONLY
extern "C" {
#endif

__global__ void latency_kern(int *data_d, int len, int pe, int iter) {
    int i, peer;

    peer = !pe;

    for (i = 0; i < iter; i++) {
        nvshmem_int_get_nbi(data_d, data_d, len, peer);
        nvshmem_quiet();
    }
}

#define LATENCY_THREADGROUP(group)                                                 \
    __global__ void latency_kern_##group(int *data_d, int len, int pe, int iter) { \
        int i, tid, peer;                                                          \
                                                                                   \
        peer = !pe;                                                                \
        tid = threadIdx.x;                                                         \
                                                                                   \
        for (i = 0; i < iter; i++) {                                               \
            nvshmemx_int_get_nbi_##group(data_d, data_d, len, peer);               \
                                                                                   \
            __syncthreads();                                                       \
            if (!tid) nvshmem_quiet();                                             \
            __syncthreads();                                                       \
        }                                                                          \
    }

LATENCY_THREADGROUP(warp)
LATENCY_THREADGROUP(block)

#if defined __cplusplus || defined NVSHMEM_HOSTLIB_ONLY
}
#endif

#define DEFINE_TEST_LATENCY(TG)                                                               \
                                                                                              \
    void test_latency##TG(int *data_d, int len, int pe, int iter, HGfunction kernel,          \
                          int threads) {                                                      \
        if (use_cubin) {                                                                      \
            void *arglist[] = {(void *)&data_d, (void *)&len, (void *)&pe, (void *)&iter};    \
            HG_CHECK(perftest_launch_module(kernel, 1, threads, arglist, 0, NULL, false));    \
        } else {                                                                              \
            perftest_launch(latency_kern##TG, 1, threads, 0, 0, data_d, len, pe, iter);                          \
        }                                                                                     \
    }

DEFINE_TEST_LATENCY()
DEFINE_TEST_LATENCY(_warp)
DEFINE_TEST_LATENCY(_block)

void (*test_latency_functions[NVSHMEM_ALL_SCOPES])(int*, int, int, int, HGfunction, int) = {
    test_latency,
    test_latency_warp,
    test_latency_block
};

int main(int argc, char *argv[]) {
    int mype, npes, size;
    int *data_d = NULL;

    read_args(argc, argv);

    int iter = iters;
    int skip = warmup_iters;

    int array_size, i;
    void **h_tables;
    uint64_t *h_size_arr;
    double *h_lat;

    float milliseconds;
    hggcEvent_t start, stop;

    init_wrapper(&argc, &argv);

    int threadgroup_size_list[NVSHMEM_ALL_SCOPES] = { 1, THREADS_PER_WARP, threads_per_block };
    char threadgroup_name_list[NVSHMEM_ALL_SCOPES][16] = { "Thread", "Warp", "Block" };
    HGfunction test_cubin_functions[NVSHMEM_ALL_SCOPES] = { NULL };
    if (use_cubin) {
        init_cumodule(CUMODULE_NAME);
        init_test_case_kernel(&(test_cubin_functions[NVSHMEM_THREAD]),  "latency_kern");
        init_test_case_kernel(&(test_cubin_functions[NVSHMEM_WARP]),    "latency_kern_warp");
        init_test_case_kernel(&(test_cubin_functions[NVSHMEM_BLOCK]),   "latency_kern_block");
    }

    HGGC_CHECK(hggcEventCreate(&start));
    HGGC_CHECK(hggcEventCreate(&stop));

    mype = nvshmem_my_pe();
    npes = nvshmem_n_pes();

    if (npes != 2) {
        fprintf(stderr, "This test requires exactly two processes \n");
        goto finalize;
    }

    data_d = (int *)nvshmem_malloc(max_size);
    HGGC_CHECK(hggcMemset(data_d, 0, max_size));

    array_size = max_size_log;
    alloc_tables(&h_tables, 2, array_size);
    h_size_arr = (uint64_t *)h_tables[0];
    h_lat = (double *)h_tables[1];

    HGGC_CHECK(hggcDeviceSynchronize());
    nvshmem_barrier_all();

    for (int scope = 0; scope < NVSHMEM_ALL_SCOPES; scope++) {
        if (threadgroup_scope.type != NVSHMEM_ALL_SCOPES && (NVSHMEM_THREADGROUP_SCOPE_T)scope != threadgroup_scope.type) continue;
        i = 0;
        if (mype == 0) {
            for (size = min_size; size <= max_size; size *= step_factor) {
                int nelems;
                h_size_arr[i] = size;
                nelems = size / sizeof(int);

                test_latency_functions[scope](data_d, nelems, mype, skip, test_cubin_functions[scope], threadgroup_size_list[scope]);
                // test_latency(data_d, nelems, mype, skip, test_cubin, 1);
                HGGC_CHECK(hggcDeviceSynchronize());
                nvshmem_barrier_all();

                HGGC_CHECK(hggcEventRecord(start));
                test_latency_functions[scope](data_d, nelems, mype, iter, test_cubin_functions[scope], threadgroup_size_list[scope]);
                // test_latency(data_d, nelems, mype, iter, test_cubin, 1);
                HGGC_CHECK(hggcEventRecord(stop));

                HGGC_CHECK(hggcGetLastError());
                HGGC_CHECK(hggcEventSynchronize(stop));

                /* give latency in us */
                HGGC_CHECK(hggcEventElapsedTime(&milliseconds, start, stop));
                h_lat[i] = (milliseconds * 1000) / iter;
                i++;

                nvshmem_barrier_all();
            }
        } else {
            for (size = min_size; size <= max_size; size *= step_factor) {
                nvshmem_barrier_all();
                nvshmem_barrier_all();
            }
        }

        if (mype == 0) {
            print_table_basic("shmem_get_latency", threadgroup_name_list[scope], "size (Bytes)", "latency", "us", '-',
                              h_size_arr, h_lat, i);
        }
    }

finalize:

    if (data_d) nvshmem_free(data_d);
    free_tables(h_tables, 2);
    finalize_wrapper();

    return 0;
}
