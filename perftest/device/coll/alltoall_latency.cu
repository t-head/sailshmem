/*
 * Copyright (c) 2019-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#define CUMODULE_NAME "alltoall_latency.hgbin"

#include "coll_test.h"
#define DATATYPE int64_t

#if defined __cplusplus || defined NVSHMEM_HOSTLIB_ONLY
extern "C" {
#endif

#define CALL_ALLTOALL(TYPENAME, TYPE, TG_PRE, THREADGROUP, THREAD_COMP, ELEM_COMP)                \
    void test_##TYPENAME##_alltoall_call_kern##THREADGROUP##_cubin(                               \
        int num_blocks, int num_tpb, hggcStream_t stream, void **arglist) {                       \
        HGfunction test_##TYPENAME##_alltoall_call_kern##THREADGROUP_cubin;                       \
                                                                                                  \
        init_test_case_kernel(                                                                    \
            &test_##TYPENAME##_alltoall_call_kern##THREADGROUP_cubin,                             \
            NVSHMEMI_TEST_STRINGIFY(test_##TYPENAME##_alltoall_call_kern##THREADGROUP));          \
        HG_CHECK(                                                                                 \
            perftest_launch_module(test_##TYPENAME##_alltoall_call_kern##THREADGROUP_cubin,       \
                num_blocks, num_tpb, arglist, 0, stream, true));                                  \
    }                                                                                             \
                                                                                                  \
    __global__ void test_##TYPENAME##_alltoall_call_kern##THREADGROUP(                            \
        nvshmem_team_t team, TYPE *dest, const TYPE *source, int nelems, int mype, int iter) {    \
        int i;                                                                                    \
                                                                                                  \
        if (!blockIdx.x && (threadIdx.x < THREAD_COMP) && (nelems < ELEM_COMP)) {                 \
            for (i = 0; i < iter; i++) {                                                          \
                nvshmem##TG_PRE##_##TYPENAME##_alltoall##THREADGROUP(team, dest, source, nelems); \
            }                                                                                     \
        }                                                                                         \
    }

#define CALL_ALLTOALL_KERNEL(TYPENAME, THREADGROUP, BLOCKS, THREADS, ARG_LIST, STREAM)        \
    if (use_cubin) {                                                                          \
        test_##TYPENAME##_alltoall_call_kern##THREADGROUP##_cubin(BLOCKS, THREADS, STREAM,    \
                                                                  ARG_LIST);                  \
    } else {                                                                                  \
        status = SAILSHMEMX_COLL_LAUNCH_WRAPPER(                                                  \
            (const void *)test_##TYPENAME##_alltoall_call_kern##THREADGROUP, BLOCKS, THREADS, \
            ARG_LIST, 0, STREAM);                                                             \
        if (status != NVSHMEMX_SUCCESS) {                                                     \
            fprintf(stderr, "shmemx_collective_launch failed %d \n", status);                 \
            exit(-1);                                                                         \
        }                                                                                     \
    }

CALL_ALLTOALL(int32, int32_t, , , 1, 512);
CALL_ALLTOALL(int64, int64_t, , , 1, 512);
CALL_ALLTOALL(int32, int32_t, x, _warp, warpSize, 4096);
CALL_ALLTOALL(int64, int64_t, x, _warp, warpSize, 4096);
CALL_ALLTOALL(int32, int32_t, x, _block, INT_MAX, INT_MAX);
CALL_ALLTOALL(int64, int64_t, x, _block, INT_MAX, INT_MAX);

#if defined __cplusplus || defined NVSHMEM_HOSTLIB_ONLY
}
#endif

int alltoall_calling_kernel(nvshmem_team_t team, void *dest, void *source, int mype,
                            hggcStream_t stream, void **h_tables) {
    int status = 0;
    int nvshm_test_num_tpb = threads_per_block;
    int num_blocks = 1;
    size_t num_elems, min_elems, max_elems;
    int npes = nvshmem_n_pes();
    int i;
    int skip = warmup_iters;
    int iter = iters;
    uint64_t *h_size_array = (uint64_t *)h_tables[0];
    double *h_thread_lat = (double *)h_tables[1];
    double *h_warp_lat = (double *)h_tables[2];
    double *h_block_lat = (double *)h_tables[3];
    float milliseconds;
    void *args_1[] = {&team, &dest, &source, &num_elems, &mype, &skip};
    void *args_2[] = {&team, &dest, &source, &num_elems, &mype, &iter};
    hggcEvent_t start, stop;
    hggcEventCreate(&start);
    hggcEventCreate(&stop);

    nvshmem_barrier_all();
    i = 0;
    min_elems = max(static_cast<size_t>(1), min_size / (nvshmem_n_pes() * sizeof(int32_t)));
    max_elems = max(static_cast<size_t>(1), max_size / (nvshmem_n_pes() * sizeof(int32_t)));
    for (num_elems = min_elems; num_elems < 512; num_elems *= step_factor) {
        CALL_ALLTOALL_KERNEL(int32, , num_blocks, nvshm_test_num_tpb, args_1, stream);
        HGGC_CHECK(hggcStreamSynchronize(stream));

        nvshmem_barrier_all();

        hggcEventRecord(start, stream);
        CALL_ALLTOALL_KERNEL(int32, , num_blocks, nvshm_test_num_tpb, args_2, stream);
        hggcEventRecord(stop, stream);
        HGGC_CHECK(hggcStreamSynchronize(stream));

        if (!mype) {
            hggcEventElapsedTime(&milliseconds, start, stop);
            h_thread_lat[i] = (milliseconds * 1000.0) / (float)iter;
        }
        i++;
        nvshmem_barrier_all();
    }

    i = 0;
    for (num_elems = min_elems; num_elems < 4096; num_elems *= step_factor) {
        CALL_ALLTOALL_KERNEL(int32, _warp, num_blocks, nvshm_test_num_tpb, args_1, stream);
        HGGC_CHECK(hggcStreamSynchronize(stream));

        nvshmem_barrier_all();

        hggcEventRecord(start, stream);
        CALL_ALLTOALL_KERNEL(int32, _warp, num_blocks, nvshm_test_num_tpb, args_2, stream);
        hggcEventRecord(stop, stream);
        HGGC_CHECK(hggcStreamSynchronize(stream));

        if (!mype) {
            hggcEventElapsedTime(&milliseconds, start, stop);
            h_warp_lat[i] = (milliseconds * 1000.0) / (float)iter;
        }
        i++;
        nvshmem_barrier_all();
    }

    i = 0;
    for (num_elems = min_elems; num_elems <= max_elems; num_elems *= step_factor) {
        h_size_array[i] = calculate_collective_size("alltoall", num_elems, sizeof(int32_t), npes);
        CALL_ALLTOALL_KERNEL(int32, _block, num_blocks, nvshm_test_num_tpb, args_1, stream);
        HGGC_CHECK(hggcStreamSynchronize(stream));

        nvshmem_barrier_all();

        hggcEventRecord(start, stream);
        CALL_ALLTOALL_KERNEL(int32, _block, num_blocks, nvshm_test_num_tpb, args_2, stream);
        hggcEventRecord(stop, stream);
        HGGC_CHECK(hggcStreamSynchronize(stream));

        if (!mype) {
            hggcEventElapsedTime(&milliseconds, start, stop);
            h_block_lat[i] = (milliseconds * 1000.0) / (float)iter;
        }
        i++;
        nvshmem_barrier_all();
    }

    if (!mype) {
        print_table_v1("alltoall_device", "32-bit-thread", "size (Bytes)", "latency", "us", '-',
                       h_size_array, h_thread_lat, i);
        print_table_v1("alltoall_device", "32-bit-warp", "size (Bytes)", "latency", "us", '-',
                       h_size_array, h_warp_lat, i);
        print_table_v1("alltoall_device", "32-bit-block", "size (Bytes)", "latency", "us", '-',
                       h_size_array, h_block_lat, i);
    }

    min_elems = max(static_cast<size_t>(1), min_size / (nvshmem_n_pes() * sizeof(int64_t)));
    max_elems = max(static_cast<size_t>(1), max_size / (nvshmem_n_pes() * sizeof(int64_t)));
    i = 0;
    for (num_elems = min_elems; num_elems < 512; num_elems *= step_factor) {
        CALL_ALLTOALL_KERNEL(int64, , num_blocks, nvshm_test_num_tpb, args_1, stream);
        HGGC_CHECK(hggcStreamSynchronize(stream));

        nvshmem_barrier_all();

        hggcEventRecord(start, stream);
        CALL_ALLTOALL_KERNEL(int64, , num_blocks, nvshm_test_num_tpb, args_2, stream);
        hggcEventRecord(stop, stream);
        HGGC_CHECK(hggcStreamSynchronize(stream));

        if (!mype) {
            hggcEventElapsedTime(&milliseconds, start, stop);
            h_thread_lat[i] = (milliseconds * 1000.0) / (float)iter;
        }
        i++;
        nvshmem_barrier_all();
    }

    i = 0;
    for (num_elems = min_elems; num_elems < 4096; num_elems *= step_factor) {
        CALL_ALLTOALL_KERNEL(int64, _warp, num_blocks, nvshm_test_num_tpb, args_1, stream);
        HGGC_CHECK(hggcStreamSynchronize(stream));

        nvshmem_barrier_all();

        hggcEventRecord(start, stream);
        CALL_ALLTOALL_KERNEL(int64, _warp, num_blocks, nvshm_test_num_tpb, args_2, stream);
        hggcEventRecord(stop, stream);
        HGGC_CHECK(hggcStreamSynchronize(stream));

        if (!mype) {
            hggcEventElapsedTime(&milliseconds, start, stop);
            h_warp_lat[i] = (milliseconds * 1000.0) / (float)iter;
        }
        i++;
        nvshmem_barrier_all();
    }

    i = 0;
    for (num_elems = min_elems; num_elems <= max_elems; num_elems *= step_factor) {
        h_size_array[i] = calculate_collective_size("alltoall", num_elems, sizeof(int64_t), npes);
        CALL_ALLTOALL_KERNEL(int64, _block, num_blocks, nvshm_test_num_tpb, args_1, stream);
        HGGC_CHECK(hggcStreamSynchronize(stream));

        nvshmem_barrier_all();

        hggcEventRecord(start, stream);
        CALL_ALLTOALL_KERNEL(int64, _block, num_blocks, nvshm_test_num_tpb, args_2, stream);
        hggcEventRecord(stop, stream);
        HGGC_CHECK(hggcStreamSynchronize(stream));

        if (!mype) {
            hggcEventElapsedTime(&milliseconds, start, stop);
            h_block_lat[i] = (milliseconds * 1000.0) / (float)iter;
        }
        i++;
        nvshmem_barrier_all();
    }

    if (!mype) {
        print_table_v1("alltoall_device", "64-bit-thread", "size (Bytes)", "latency", "us", '-',
                       h_size_array, h_thread_lat, i);
        print_table_v1("alltoall_device", "64-bit-warp", "size (Bytes)", "latency", "us", '-',
                       h_size_array, h_warp_lat, i);
        print_table_v1("alltoall_device", "64-bit-block", "size (Bytes)", "latency", "us", '-',
                       h_size_array, h_block_lat, i);
    }

    return status;
}

int main(int argc, char **argv) {
    int status = 0;
    int mype, array_size;
    [[maybe_unused]] int npes;

    read_args(argc, argv);

    size_t alloc_size;
    DATATYPE *h_buffer = NULL;
    DATATYPE *d_buffer = NULL;
    DATATYPE *d_source, *d_dest;
    DATATYPE *h_source, *h_dest;
    char size_string[100];
    hggcStream_t cstrm;
    void **h_tables;

    array_size = max_size_log;

    DEBUG_PRINT("symmetric size requested %lu\n", max_size * 2);
    sprintf(size_string, "%lu", max_size * 2);

    status = setenv("NVSHMEM_SYMMETRIC_SIZE", size_string, 1);
    if (status) {
        fprintf(stderr, "setenv failed \n");
        status = -1;
        goto out;
    }

    init_wrapper(&argc, &argv);
    alloc_tables(&h_tables, 4, array_size);

    if (use_cubin) {
        init_cumodule(CUMODULE_NAME);
    }

    mype = nvshmem_my_pe();
    npes = nvshmem_n_pes();
    DEBUG_PRINT("SHMEM: [%d of %d] hello shmem world! \n", mype, npes);
    HGGC_CHECK(hggcStreamCreateWithFlags(&cstrm, hggcStreamNonBlocking));

    alloc_size = max_size * 2;

    HGGC_CHECK(hggcHostAlloc(&h_buffer, alloc_size, hggcHostAllocDefault));
    h_source = (DATATYPE *)h_buffer;
    h_dest = (DATATYPE *)&h_source[max_size / sizeof(DATATYPE)];

    if (use_mmap) {
        d_buffer = (DATATYPE *)allocate_mmap_buffer(alloc_size, mem_handle_type, use_egm);
        DEBUG_PRINT("Allocated mmap buffer\n");
    } else {
        d_buffer = (DATATYPE *)nvshmem_malloc(alloc_size);
        DEBUG_PRINT("Allocated nvshmem malloc buffer\n");
    }
    if (!d_buffer) {
        fprintf(stderr, "buffer allocation failed \n");
        status = -1;
        goto out;
    }

    d_source = (DATATYPE *)d_buffer;
    d_dest = (DATATYPE *)&d_source[max_size / sizeof(DATATYPE)];

    HGGC_CHECK(hggcMemcpyAsync(d_source, h_source, max_size, hggcMemcpyHostToDevice, cstrm));
    HGGC_CHECK(hggcMemcpyAsync(d_dest, h_dest, max_size, hggcMemcpyHostToDevice, cstrm));

    alltoall_calling_kernel(NVSHMEM_TEAM_WORLD, (void *)d_dest, (void *)d_source, mype, cstrm,
                            h_tables);

    HGGC_CHECK(hggcMemcpyAsync(h_source, d_source, max_size, hggcMemcpyDeviceToHost, cstrm));
    HGGC_CHECK(hggcMemcpyAsync(h_dest, d_dest, max_size, hggcMemcpyDeviceToHost, cstrm));

    nvshmem_barrier_all();

    HGGC_CHECK(hggcFreeHost(h_buffer));
    if (use_mmap) {
        free_mmap_buffer(d_buffer);
    } else {
        nvshmem_free(d_buffer);
    }

    HGGC_CHECK(hggcStreamDestroy(cstrm));
    free_tables(h_tables, 4);
    finalize_wrapper();

out:
    return 0;
}
