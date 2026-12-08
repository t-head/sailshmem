/*
 * Copyright (c) 2018-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include <assert.h>
#include <hggc.h>
#include <hggc_runtime.h>
#include <getopt.h>
#include "utils.h"

#define UNROLL 2

template <typename T>
__device__ inline T call_nvshmem_g(T *rptr, int peer) {
    switch (sizeof(T)) {
        case 1:
            return nvshmem_uint8_g((uint8_t *)rptr, peer);
            break;
        case 2:
            return nvshmem_uint16_g((uint16_t *)rptr, peer);
            break;
        case 4:
            return nvshmem_uint32_g((uint32_t *)rptr, peer);
            break;
        case 8:
            return nvshmem_double_g((double *)rptr, peer);
            break;
        default:
            assert(0);
    }
    return (T)0;
}

template <typename T>
__global__ void bw(T *data_d, volatile unsigned int *counter_d, int len, int pe, int iter,
                   int stride, unsigned int logical_blocks) {
    int u, i, j, peer, tid, slice;
    unsigned int counter;
    int threads = logical_blocks * blockDim.x;
    tid = blockIdx.x * blockDim.x + threadIdx.x;

    peer = !pe;
    slice = UNROLL * threads * stride;

    // When stride > 1, each iteration requests less than len elements.
    // We increase the number of iterations to make up for that.
    for (i = 0; i < iter * stride; i++) {
        for (j = 0; j < len - slice; j += slice) {
            for (u = 0; u < UNROLL; ++u) {
                int idx = j + u * threads + tid * stride;
                *(data_d + idx) = call_nvshmem_g<T>(data_d + idx, peer);
            }
            __syncthreads(); /* This is required for performance over PCIe. PCIe has a P2P mailbox
                                protocol that has a window of 64KB for device BAR addresses. Not
                                synchronizing
                                across threads will lead to jumping in and out of the 64K window */
        }

        for (u = 0; u < UNROLL; ++u) {
            int idx = j + u * threads + tid * stride;
            if (idx < len) *(data_d + idx) = call_nvshmem_g<T>(data_d + idx, peer);
        }

        // synchronizing across blocks
        __syncthreads();

        if (!threadIdx.x) {
            __threadfence(); /* To ensure that the data received through shmem_g is
                                visible across the gpu */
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

    if (!threadIdx.x) {
        __threadfence();
        counter = atomicInc((unsigned int *)counter_d, UINT_MAX);
        if (counter == (logical_blocks * (i + 1) - 1)) {
            *(counter_d + 1) += 1;
        }
        while (*(counter_d + 1) != i + 1)
            ;
    }
}

void call_bw(int blocks, int threads, void *data_d, unsigned int *counter_d, size_t size,
             NVSHMEM_DATATYPE_T dt, int mype, int iter, int stride) {
    switch (dt) {
        case NVSHMEM_INT:
            perftest_launch_grid_sync(bw<int>, blocks, threads, 0, 0, (int *)data_d, counter_d,
                size / sizeof(int), mype, iter, stride);
            break;
        case NVSHMEM_LONG:
            perftest_launch_grid_sync(bw<long>, blocks, threads, 0, 0, (long *)data_d, counter_d,
                size / sizeof(long), mype, iter, stride);
            break;
        case NVSHMEM_LONGLONG:
            perftest_launch_grid_sync(bw<long long>, blocks, threads, 0, 0, (long long *)data_d, counter_d,
                size / sizeof(long long), mype, iter, stride);
            break;
        case NVSHMEM_ULONGLONG:
            perftest_launch_grid_sync(bw<unsigned long long>, blocks, threads, 0, 0,
                (unsigned long long *)data_d, counter_d, size / sizeof(unsigned long long), mype,
                iter, stride);
            break;
        case NVSHMEM_FLOAT:
            perftest_launch_grid_sync(bw<float>, blocks, threads, 0, 0, (float *)data_d, counter_d,
                size / sizeof(float), mype, iter, stride);
            break;
        case NVSHMEM_DOUBLE:
            perftest_launch_grid_sync(bw<double>, blocks, threads, 0, 0, (double *)data_d, counter_d,
                size / sizeof(double), mype, iter, stride);
            break;
        case NVSHMEM_UINT:
            perftest_launch_grid_sync(bw<unsigned int>, blocks, threads, 0, 0, (unsigned int *)data_d,
                counter_d, size / sizeof(unsigned int), mype, iter, stride);
            break;
        case NVSHMEM_INT32:
            perftest_launch_grid_sync(bw<int32_t>, blocks, threads, 0, 0, (int32_t *)data_d, counter_d,
                size / sizeof(int32_t), mype, iter, stride);
            break;
        case NVSHMEM_UINT32:
            perftest_launch_grid_sync(bw<uint32_t>, blocks, threads, 0, 0, (uint32_t *)data_d, counter_d,
                size / sizeof(uint32_t), mype, iter, stride);
            break;
        case NVSHMEM_INT64:
            perftest_launch_grid_sync(bw<int64_t>, blocks, threads, 0, 0, (int64_t *)data_d, counter_d,
                size / sizeof(int64_t), mype, iter, stride);
            break;
        case NVSHMEM_UINT64:
            perftest_launch_grid_sync(bw<uint64_t>, blocks, threads, 0, 0, (uint64_t *)data_d, counter_d,
                size / sizeof(uint64_t), mype, iter, stride);
            break;
        case NVSHMEM_FP16:
            perftest_launch_grid_sync(bw<half>, blocks, threads, 0, 0, (half *)data_d, counter_d,
                size / sizeof(half), mype, iter, stride);
            break;
#if HGGC_VERSION >= 12020
        case NVSHMEM_BF16:
            perftest_launch_grid_sync(bw<__ppu_bfloat16>, blocks, threads, 0, 0, (__ppu_bfloat16 *)data_d,
                counter_d, size / sizeof(__ppu_bfloat16), mype, iter, stride);
            break;
#endif
        default:
            fprintf(stderr, "element=%d is not supported \n", dt);
            exit(-EINVAL);
    }
}

int main(int argc, char *argv[]) {
    int mype, npes;
    void *data_d = NULL;
    unsigned int *counter_d;

    read_args(argc, argv, max_grid_sync_ctas);
    int max_blocks = num_blocks, max_threads = threads_per_block;
    int array_size, i;
    void **h_tables;
    uint64_t *h_size_arr;
    double *h_bw;
    double *h_msgrate;
    bool report_msgrate = false;

    int iter = iters;
    int skip = warmup_iters;
    int element_size = datatype.size;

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

    array_size = max_size_log;
    alloc_tables(&h_tables, 3, array_size);
    h_size_arr = (uint64_t *)h_tables[0];
    h_bw = (double *)h_tables[1];
    h_msgrate = (double *)h_tables[2];

    if (use_mmap) {
        data_d = (void *)allocate_mmap_buffer(max_size, mem_handle_type, use_egm, true);
        DEBUG_PRINT("Allocated mmap buffer\n");
    } else {
        data_d = (void *)nvshmem_malloc(max_size);
        DEBUG_PRINT("Allocated nvshmem malloc buffer\n");
        HGGC_CHECK(hggcMemset(data_d, 0, max_size));
    }

    HGGC_CHECK(hggcMalloc((void **)&counter_d, sizeof(unsigned int) * 2));
    HGGC_CHECK(hggcMemset(counter_d, 0, sizeof(unsigned int) * 2));

    HGGC_CHECK(hggcDeviceSynchronize());

    size_t size;
    i = 0;
    if (mype == 0) {
        for (size = min_size; size <= max_size; size *= step_factor) {
            int blocks = max_blocks, threads = max_threads;
            h_size_arr[i] = size;
            HGGC_CHECK(hggcMemset(counter_d, 0, sizeof(unsigned int) * 2));
            call_bw(blocks, threads, data_d, counter_d, size, datatype.type, mype, skip, stride);
            HGGC_CHECK(hggcGetLastError());
            HGGC_CHECK(hggcDeviceSynchronize());
            HGGC_CHECK(hggcMemset(counter_d, 0, sizeof(unsigned int) * 2));

            HGGC_CHECK(hggcEventRecord(start));
            call_bw(blocks, threads, data_d, counter_d, size, datatype.type, mype, iter, stride);
            HGGC_CHECK(hggcEventRecord(stop));
            HGGC_CHECK(hggcGetLastError());
            HGGC_CHECK(hggcEventSynchronize(stop));
            HGGC_CHECK(hggcEventElapsedTime(&milliseconds, start, stop));
            h_bw[i] = size / (milliseconds * (B_TO_GB / (iter * MS_TO_S)));
            h_msgrate[i] = (double)(size / element_size) * iter / (milliseconds * MS_TO_S);
            nvshmem_barrier_all();
            i++;
        }
    } else {
        for (size = min_size; size <= max_size; size *= step_factor) {
            nvshmem_barrier_all();
        }
    }

    if (mype == 0) {
        print_table_basic("shmem_g_bw", "None", "size (Bytes)", "BW", "GB/sec", '+', h_size_arr,
                          h_bw, i);
        if (report_msgrate)
            print_table_basic("shmem_g_bw", "None", "size (Bytes)", "msgrate", "MMPS", '+',
                              h_size_arr, h_msgrate, i);
    }

finalize:

    if (data_d) {
        if (use_mmap) {
            free_mmap_buffer(data_d);
        } else {
            nvshmem_free(data_d);
        }
    }
    free_tables(h_tables, 3);
    finalize_wrapper();

    return 0;
}
