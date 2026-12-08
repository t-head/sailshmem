/*
 * Copyright (c) 2019-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#define CUMODULE_NAME "barrier_latency.hgbin"

#include "coll_test.h"

#if defined __cplusplus || defined NVSHMEM_HOSTLIB_ONLY
extern "C" {
#endif

#define BARRIER_KERNEL_WRAPPER(TG_PRE, THREADGROUP, THREAD_COMP, VARIANT, VARIANT_API)             \
    void test_barrier##VARIANT##call_kernel##VARIANT_API##THREADGROUP##_cubin(                     \
        int num_blocks, int num_tpb, hggcStream_t stream, void **arglist) {                        \
        HGfunction test_cubin;                                                                     \
                                                                                                   \
        init_test_case_kernel(&test_cubin,                                                         \
                              NVSHMEMI_TEST_STRINGIFY(                                             \
                                  test_barrier##VARIANT##call_kernel##VARIANT_API##THREADGROUP));  \
        HG_CHECK(perftest_launch_module(test_cubin, num_blocks, num_tpb, arglist, 0, stream, true)); \
    }

#define BARRIER_KERNEL(TG_PRE, THREADGROUP, THREAD_COMP)                                   \
    __global__ void test_barrier_call_kernel##THREADGROUP(nvshmem_team_t team, int iter) { \
        int i;                                                                             \
        if (!blockIdx.x && (threadIdx.x < THREAD_COMP)) {                                  \
            for (i = 0; i < iter; i++) {                                                   \
                nvshmem##TG_PRE##_barrier##THREADGROUP(team);                              \
            }                                                                              \
        }                                                                                  \
    }                                                                                      \
                                                                                           \
    __global__ void test_barrier_all_call_kernel##THREADGROUP(int iter) {                  \
        int i;                                                                             \
        if (!blockIdx.x && (threadIdx.x < THREAD_COMP)) {                                  \
            for (i = 0; i < iter; i++) {                                                   \
                nvshmem##TG_PRE##_barrier_all##THREADGROUP();                              \
            }                                                                              \
        }                                                                                  \
    }

#define CALL_BARRIER_KERNEL(THREADGROUP, BLOCKS, THREADS, ARG_LIST, STREAM, VARIANT)        \
    if (use_cubin) {                                                                        \
        test_barrier##VARIANT##call_kernel##THREADGROUP##_cubin(BLOCKS, THREADS, STREAM,    \
                                                                ARG_LIST);                  \
    } else {                                                                                \
        status = SAILSHMEMX_COLL_LAUNCH_WRAPPER(                                                \
            (const void *)test_barrier##VARIANT##call_kernel##THREADGROUP, BLOCKS, THREADS, \
            ARG_LIST, 0, STREAM);                                                           \
        if (status != NVSHMEMX_SUCCESS) {                                                   \
            fprintf(stderr, "shmemx_collective_launch failed %d \n", status);               \
            exit(-1);                                                                       \
        }                                                                                   \
    }

BARRIER_KERNEL(, , 1);
BARRIER_KERNEL(x, _warp, warpSize);
BARRIER_KERNEL(x, _block, INT_MAX);

#if defined __cplusplus || defined NVSHMEM_HOSTLIB_ONLY
}
#endif

BARRIER_KERNEL_WRAPPER(, , 1, _, );
BARRIER_KERNEL_WRAPPER(x, warp, warpSize, _, _);
BARRIER_KERNEL_WRAPPER(x, block, INT_MAX, _, _);
BARRIER_KERNEL_WRAPPER(, , 1, _all_, );
BARRIER_KERNEL_WRAPPER(x, warp, warpSize, _all_, _);
BARRIER_KERNEL_WRAPPER(x, block, INT_MAX, _all_, _);

int barrier_calling_kernel(nvshmem_team_t team, hggcStream_t stream, int mype, void **h_tables) {
    int status = 0;
    int nvshm_test_num_tpb = threads_per_block;
    size_t skip = warmup_iters;
    size_t iter = iters;
    int num_blocks = 1;
    int npes = nvshmem_n_pes();
    double *h_thread_lat = (double *)h_tables[0];
    double *h_warp_lat = (double *)h_tables[1];
    double *h_block_lat = (double *)h_tables[2];
    uint64_t size = nvshm_test_num_tpb;
    void *barrier_args_1[] = {&team, &skip};
    void *barrier_args_2[] = {&team, &iter};
    void *barrier_all_args_1[] = {&skip};
    void *barrier_all_args_2[] = {&iter};
    float milliseconds;
    hggcEvent_t start, stop;
    HGGC_CHECK(hggcEventCreate(&start));
    HGGC_CHECK(hggcEventCreate(&stop));

    nvshmem_barrier_all();
    CALL_BARRIER_KERNEL(, num_blocks, nvshm_test_num_tpb, barrier_args_1, stream, _)
    HGGC_CHECK(hggcStreamSynchronize(stream));
    nvshmem_barrier_all();

    HGGC_CHECK(hggcEventRecord(start, stream));
    CALL_BARRIER_KERNEL(, num_blocks, nvshm_test_num_tpb, barrier_args_2, stream, _)
    HGGC_CHECK(hggcEventRecord(stop, stream));
    HGGC_CHECK(hggcStreamSynchronize(stream));
    if (!mype) {
        HGGC_CHECK(hggcEventElapsedTime(&milliseconds, start, stop));
        h_thread_lat[0] = (milliseconds * 1000.0) / (float)iter;
    }

    nvshmem_barrier_all();
    CALL_BARRIER_KERNEL(_warp, num_blocks, nvshm_test_num_tpb, barrier_args_1, stream, _)
    HGGC_CHECK(hggcStreamSynchronize(stream));
    nvshmem_barrier_all();

    HGGC_CHECK(hggcEventRecord(start, stream));
    CALL_BARRIER_KERNEL(_warp, num_blocks, nvshm_test_num_tpb, barrier_args_2, stream, _)
    HGGC_CHECK(hggcEventRecord(stop, stream));
    HGGC_CHECK(hggcStreamSynchronize(stream));
    if (!mype) {
        HGGC_CHECK(hggcEventElapsedTime(&milliseconds, start, stop));
        h_warp_lat[0] = (milliseconds * 1000.0) / (float)iter;
    }

    nvshmem_barrier_all();
    CALL_BARRIER_KERNEL(_block, num_blocks, nvshm_test_num_tpb, barrier_args_1, stream, _)
    HGGC_CHECK(hggcStreamSynchronize(stream));

    nvshmem_barrier_all();

    HGGC_CHECK(hggcEventRecord(start, stream));
    CALL_BARRIER_KERNEL(_block, num_blocks, nvshm_test_num_tpb, barrier_args_2, stream, _)
    HGGC_CHECK(hggcEventRecord(stop, stream));
    HGGC_CHECK(hggcStreamSynchronize(stream));
    if (!mype) {
        HGGC_CHECK(hggcEventElapsedTime(&milliseconds, start, stop));
        h_block_lat[0] = (milliseconds * 1000.0) / (float)iter;
    }

    if (!mype) {
        print_table_basic("barrier_device", "thread", "threads per block", "latency", "us", '-',
                          &size, h_thread_lat, 1);
        print_table_basic("barrier_device", "warp", "threads per block", "latency", "us", '-',
                          &size, h_warp_lat, 1);
        print_table_basic("barrier_device", "block", "threads per block", "latency", "us", '-',
                          &size, h_block_lat, 1);
    }

    nvshmem_barrier_all();
    CALL_BARRIER_KERNEL(, num_blocks, nvshm_test_num_tpb, barrier_all_args_1, stream, _all_)
    HGGC_CHECK(hggcStreamSynchronize(stream));
    nvshmem_barrier_all();

    HGGC_CHECK(hggcEventRecord(start, stream));
    CALL_BARRIER_KERNEL(, num_blocks, nvshm_test_num_tpb, barrier_all_args_2, stream, _all_)
    HGGC_CHECK(hggcEventRecord(stop, stream));
    HGGC_CHECK(hggcStreamSynchronize(stream));
    if (!mype) {
        HGGC_CHECK(hggcEventElapsedTime(&milliseconds, start, stop));
        h_thread_lat[0] = (milliseconds * 1000.0) / (float)iter;
    }

    nvshmem_barrier_all();
    CALL_BARRIER_KERNEL(_warp, num_blocks, nvshm_test_num_tpb, barrier_all_args_1, stream, _all_)
    HGGC_CHECK(hggcStreamSynchronize(stream));
    nvshmem_barrier_all();

    HGGC_CHECK(hggcEventRecord(start, stream));
    CALL_BARRIER_KERNEL(_warp, num_blocks, nvshm_test_num_tpb, barrier_all_args_2, stream, _all_)
    HGGC_CHECK(hggcEventRecord(stop, stream));
    HGGC_CHECK(hggcStreamSynchronize(stream));
    if (!mype) {
        HGGC_CHECK(hggcEventElapsedTime(&milliseconds, start, stop));
        h_warp_lat[0] = (milliseconds * 1000.0) / (float)iter;
    }

    nvshmem_barrier_all();
    CALL_BARRIER_KERNEL(_block, num_blocks, nvshm_test_num_tpb, barrier_all_args_1, stream, _all_)
    HGGC_CHECK(hggcStreamSynchronize(stream));
    nvshmem_barrier_all();

    HGGC_CHECK(hggcEventRecord(start, stream));
    CALL_BARRIER_KERNEL(_block, num_blocks, nvshm_test_num_tpb, barrier_all_args_2, stream, _all_)
    HGGC_CHECK(hggcEventRecord(stop, stream));
    HGGC_CHECK(hggcStreamSynchronize(stream));
    if (!mype) {
        HGGC_CHECK(hggcEventElapsedTime(&milliseconds, start, stop));
        h_block_lat[0] = (milliseconds * 1000.0) / (float)iter;
    }

    if (!mype) {
        print_table_basic("barrier_all_device", "thread", "threads per block", "latency", "us", '-',
                          &size, h_thread_lat, 1);
        print_table_basic("barrier_all_device", "warp", "threads per block", "latency", "us", '-',
                          &size, h_warp_lat, 1);
        print_table_basic("barrier_all_device", "block", "threads per block", "latency", "us", '-',
                          &size, h_block_lat, 1);
    }

    return status;
}

int main(int argc, char **argv) {
    int mype;
    hggcStream_t cstrm;
    void **h_tables;

    read_args(argc, argv);
    init_wrapper(&argc, &argv);
    alloc_tables(&h_tables, 3, 1);

    if (use_cubin) {
        init_cumodule(CUMODULE_NAME);
    }

    mype = nvshmem_my_pe();
    HGGC_CHECK(hggcStreamCreateWithFlags(&cstrm, hggcStreamNonBlocking));

    barrier_calling_kernel(NVSHMEM_TEAM_WORLD, cstrm, mype, h_tables);

    nvshmem_barrier_all();

    HGGC_CHECK(hggcStreamDestroy(cstrm));
    free_tables(h_tables, 3);
    finalize_wrapper();

    return 0;
}
