/*
 * Copyright (c) 2019-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#define CUMODULE_NAME "sync_latency.hgbin"

#include "coll_test.h"

#if defined __cplusplus || defined NVSHMEM_HOSTLIB_ONLY
extern "C" {
#endif

#define SYNC_KERNEL(TG_PRE, THREADGROUP, THREAD_COMP, VARIANT, VARIANT_API, TEAM, TEAM_DELIM)      \
    void test_sync##TEAM_DELIM##TEAM##VARIANT##call_kernel##THREADGROUP##_cubin(                   \
        int num_blocks, int num_tpb, hggcStream_t stream, void **arglist) {                        \
        HGfunction test_cubin;                                                                     \
                                                                                                   \
        init_test_case_kernel(                                                                     \
            &test_cubin, NVSHMEMI_TEST_STRINGIFY(                                                  \
                             test_sync##TEAM_DELIM##TEAM##VARIANT##call_kernel##THREADGROUP));     \
        HG_CHECK(perftest_launch_module(test_cubin, num_blocks, num_tpb, arglist, 0, stream, true)); \
    }                                                                                              \
                                                                                                   \
    __global__ void test_sync##TEAM_DELIM##TEAM##VARIANT##call_kernel##THREADGROUP(                \
        int iter, nvshmem_team_t team) {                                                           \
        int i;                                                                                     \
        if (!blockIdx.x && (threadIdx.x < THREAD_COMP)) {                                          \
            for (i = 0; i < iter; i++) {                                                           \
                nvshmem##TG_PRE##TEAM_DELIM##TEAM##_sync##VARIANT_API##THREADGROUP(TEAM);          \
            }                                                                                      \
        }                                                                                          \
    }

#define CALL_SYNC_KERNEL(THREADGROUP, BLOCKS, THREADS, ARG_LIST, STREAM, VARIANT)                  \
    if (use_cubin) {                                                                               \
        test_sync##VARIANT##call_kernel##THREADGROUP##_cubin(BLOCKS, THREADS, STREAM, ARG_LIST);   \
    } else {                                                                                       \
        status =                                                                                   \
            SAILSHMEMX_COLL_LAUNCH_WRAPPER((const void *)test_sync##VARIANT##call_kernel##THREADGROUP, \
                                       BLOCKS, THREADS, ARG_LIST, 0, STREAM);                      \
        if (status != NVSHMEMX_SUCCESS) {                                                          \
            fprintf(stderr, "shmemx_collective_launch failed %d \n", status);                      \
            exit(-1);                                                                              \
        }                                                                                          \
    }

SYNC_KERNEL(, , 1, _, , team, _);
SYNC_KERNEL(x, _warp, warpSize, _, , team, _);
SYNC_KERNEL(x, _block, INT_MAX, _, , team, _);

SYNC_KERNEL(, , 1, _all_, _all, , );
SYNC_KERNEL(x, _warp, warpSize, _all_, _all, , );
SYNC_KERNEL(x, _block, INT_MAX, _all_, _all, , );

#if defined __cplusplus || defined NVSHMEM_HOSTLIB_ONLY
}
#endif

int sync_calling_kernel(nvshmem_team_t team, hggcStream_t stream, int mype, void **h_tables) {
    int status = 0;
    int nvshm_test_num_tpb = threads_per_block;
    int skip = warmup_iters;
    int iter = iters;
    int num_blocks = 1;
    double *h_thread_lat = (double *)h_tables[0];
    double *h_warp_lat = (double *)h_tables[1];
    double *h_block_lat = (double *)h_tables[2];

    size_t size = (size_t)nvshm_test_num_tpb;

    void *sync_args_1[] = {&skip, &team};
    void *sync_args_2[] = {&iter, &team};
    nvshmem_team_t sync_all_team = NVSHMEM_TEAM_WORLD;
    void *sync_all_args_1[] = {&sync_all_team, &skip};
    void *sync_all_args_2[] = {&sync_all_team, &iter};
    float milliseconds;
    hggcEvent_t start, stop;
    HGGC_CHECK(hggcEventCreate(&start));
    HGGC_CHECK(hggcEventCreate(&stop));

    nvshmem_barrier_all();
    CALL_SYNC_KERNEL(, num_blocks, nvshm_test_num_tpb, sync_args_1, stream, _team_)

    HGGC_CHECK(hggcStreamSynchronize(stream));

    nvshmem_barrier_all();

    hggcEventRecord(start, stream);
    CALL_SYNC_KERNEL(, num_blocks, nvshm_test_num_tpb, sync_args_2, stream, _team_)

    hggcEventRecord(stop, stream);
    HGGC_CHECK(hggcStreamSynchronize(stream));

    if (!mype) {
        hggcEventElapsedTime(&milliseconds, start, stop);
        h_thread_lat[0] = (milliseconds * 1000.0) / (float)iter;
    }

    nvshmem_barrier_all();
    CALL_SYNC_KERNEL(_warp, num_blocks, nvshm_test_num_tpb, sync_args_1, stream, _team_)

    HGGC_CHECK(hggcStreamSynchronize(stream));

    nvshmem_barrier_all();

    hggcEventRecord(start, stream);
    CALL_SYNC_KERNEL(_warp, num_blocks, nvshm_test_num_tpb, sync_args_2, stream, _team_)

    hggcEventRecord(stop, stream);
    HGGC_CHECK(hggcStreamSynchronize(stream));

    if (!mype) {
        hggcEventElapsedTime(&milliseconds, start, stop);
        h_warp_lat[0] = (milliseconds * 1000.0) / (float)iter;
    }

    nvshmem_barrier_all();
    CALL_SYNC_KERNEL(_block, num_blocks, nvshm_test_num_tpb, sync_args_1, stream, _team_)

    HGGC_CHECK(hggcStreamSynchronize(stream));

    nvshmem_barrier_all();

    hggcEventRecord(start, stream);
    CALL_SYNC_KERNEL(_block, num_blocks, nvshm_test_num_tpb, sync_args_2, stream, _team_)

    hggcEventRecord(stop, stream);
    HGGC_CHECK(hggcStreamSynchronize(stream));

    if (!mype) {
        hggcEventElapsedTime(&milliseconds, start, stop);
        h_block_lat[0] = (milliseconds * 1000.0) / (float)iter;
    }

    if (!mype) {
        print_table_basic("sync_device", "thread", "threads per block", "latency", "us", '-',
                          &size, h_thread_lat, 1);
        print_table_basic("sync_device", "warp", "threads per block", "latency", "us", '-',
                          &size, h_warp_lat, 1);
        print_table_basic("sync_device", "block", "threads per block", "latency", "us", '-',
                          &size, h_block_lat, 1);
    }

    nvshmem_barrier_all();
    CALL_SYNC_KERNEL(, num_blocks, nvshm_test_num_tpb, sync_all_args_1, stream, _all_)

    HGGC_CHECK(hggcStreamSynchronize(stream));

    nvshmem_barrier_all();
    hggcEventRecord(start, stream);
    CALL_SYNC_KERNEL(, num_blocks, nvshm_test_num_tpb, sync_all_args_2, stream, _all_)

    hggcEventRecord(stop, stream);
    HGGC_CHECK(hggcStreamSynchronize(stream));

    if (!mype) {
        hggcEventElapsedTime(&milliseconds, start, stop);
        h_thread_lat[0] = (milliseconds * 1000.0) / (float)iter;
    }

    nvshmem_barrier_all();
    CALL_SYNC_KERNEL(_warp, num_blocks, nvshm_test_num_tpb, sync_all_args_1, stream, _all_)

    HGGC_CHECK(hggcStreamSynchronize(stream));

    nvshmem_barrier_all();

    hggcEventRecord(start, stream);
    CALL_SYNC_KERNEL(_warp, num_blocks, nvshm_test_num_tpb, sync_all_args_2, stream, _all_)

    hggcEventRecord(stop, stream);
    HGGC_CHECK(hggcStreamSynchronize(stream));

    if (!mype) {
        hggcEventElapsedTime(&milliseconds, start, stop);
        h_warp_lat[0] = (milliseconds * 1000.0) / (float)iter;
    }

    nvshmem_barrier_all();
    CALL_SYNC_KERNEL(_block, num_blocks, nvshm_test_num_tpb, sync_all_args_1, stream, _all_)

    HGGC_CHECK(hggcStreamSynchronize(stream));

    nvshmem_barrier_all();

    hggcEventRecord(start, stream);
    CALL_SYNC_KERNEL(_block, num_blocks, nvshm_test_num_tpb, sync_all_args_2, stream, _all_)

    hggcEventRecord(stop, stream);
    HGGC_CHECK(hggcStreamSynchronize(stream));

    if (!mype) {
        hggcEventElapsedTime(&milliseconds, start, stop);
        h_block_lat[0] = (milliseconds * 1000.0) / (float)iter;
    }

    if (!mype) {
        print_table_basic("sync_all_device", "thread", "threads per block", "latency", "us", '-',
                          &size, h_thread_lat, 1);
        print_table_basic("sync_all_device", "warp", "threads per block", "latency", "us", '-',
                          &size, h_warp_lat, 1);
        print_table_basic("sync_all_device", "block", "threads per block", "latency", "us", '-',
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

    sync_calling_kernel(NVSHMEM_TEAM_WORLD, cstrm, mype, h_tables);

    nvshmem_barrier_all();

    HGGC_CHECK(hggcStreamDestroy(cstrm));
    free_tables(h_tables, 3);
    finalize_wrapper();

    return 0;
}
