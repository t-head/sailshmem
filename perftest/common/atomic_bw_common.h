/*
 * Copyright (c) 2021, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef _ATOMIC_BW_COMMON_H_
#define _ATOMIC_BW_COMMON_H_

#include <stdio.h>
#include <assert.h>
#include <hggc.h>
#include <hggc_runtime.h>
#include <getopt.h>
#include "utils.h"

#define MAX_ITERS 10
#define MAX_SKIP 10
#define THREADS 1024
#define BLOCKS 4
#define MAX_MSG_SIZE 64 * 1024

static inline void launch_atomic_bw_cubin(const char *symbol, const char *grid_symbol, int blocks,
                                          int threads, uint64_t *data, volatile unsigned int *counter,
                                          int len, int pe, int iter) {
    HGfunction function;
    bool grid_aware = init_test_case_kernel(&function, symbol, grid_symbol);
    perftest_launch_module_grid_abi(function, blocks, threads, 0, 0, grid_aware, data, counter,
                                    len, pe, iter);
}

// The original symbol uses the five-argument ABI. The grid variant receives the logical block count.
#define DEFINE_ATOMIC_BW_ENTRY_POINTS(AMO)                                                         \
    __global__ void atomic_##AMO##_bw(uint64_t *data, volatile unsigned int *counter,              \
                                      int len, int pe, int iter) {                                 \
        atomic_##AMO##_bw_impl(data, counter, len, pe, iter, gridDim.x);                           \
    }                                                                                              \
    __global__ void atomic_##AMO##_bw_grid(uint64_t *data, volatile unsigned int *counter,         \
                                           int len, int pe, int iter, unsigned int blocks) {       \
        atomic_##AMO##_bw_impl(data, counter, len, pe, iter, blocks);                              \
    }                                                                                              \
    static inline void launch_atomic_##AMO##_bw(int blocks, int threads, uint64_t *data,           \
                                                volatile unsigned int *counter, int len,           \
                                                int pe, int iter) {                                \
        const bool distributed = len > threads;                                                    \
        if (use_cubin) {                                                                           \
            const char *grid_symbol = distributed ? "atomic_" #AMO "_bw_grid" : nullptr;           \
            launch_atomic_bw_cubin("atomic_" #AMO "_bw", grid_symbol, blocks, threads,             \
                                   data, counter, len, pe, iter);                                  \
        } else if (distributed) {                                                                  \
            perftest_launch_grid_sync(atomic_##AMO##_bw_grid, blocks, threads, 0, 0,               \
                                      data, counter, len, pe, iter);                               \
        } else {                                                                                   \
            perftest_launch_cooperative(atomic_##AMO##_bw, blocks, threads, 0, 0, false,           \
                                   data, counter, len, pe, iter);                                  \
        }                                                                                          \
    }

#define DEFINE_ATOMIC_BW_FN_NO_ARG(AMO)                                                            \
    static __device__ __forceinline__ void atomic_##AMO##_bw_impl(                                 \
        uint64_t *data_d, volatile unsigned int *counter_d, int len, int pe, int iter,             \
        unsigned int logical_blocks) {                                                             \
        int i, j, peer, tid, slice;                                                                \
        unsigned int counter;                                                                      \
        int threads = logical_blocks * blockDim.x;                                                 \
        tid = blockIdx.x * blockDim.x + threadIdx.x;                                               \
                                                                                                   \
        peer = !pe;                                                                                \
        slice = threads;                                                                           \
                                                                                                   \
        for (i = 0; i < iter; i++) {                                                               \
            for (j = 0; j < len - slice; j += slice) {                                             \
                int idx = j + tid;                                                                 \
                nvshmem_uint64_atomic_##AMO(data_d + idx, peer);                                   \
                __syncthreads();                                                                   \
            }                                                                                      \
                                                                                                   \
            int idx = j + tid;                                                                     \
            if (idx < len) nvshmem_uint64_atomic_##AMO(data_d + idx, peer);                        \
                                                                                                   \
            /* synchronizing across blocks */                                                      \
            __syncthreads();                                                                       \
                                                                                                   \
            if (!threadIdx.x) {                                                                    \
                __threadfence();                                                                   \
                counter = atomicInc((unsigned int *)counter_d, UINT_MAX);                          \
                if (counter == (logical_blocks * (i + 1) - 1)) {                                   \
                    *(counter_d + 1) += 1;                                                         \
                }                                                                                  \
                while (*(counter_d + 1) != i + 1)                                                  \
                    ;                                                                              \
            }                                                                                      \
                                                                                                   \
            __syncthreads();                                                                       \
        }                                                                                          \
                                                                                                   \
        /* synchronizing across blocks */                                                          \
        __syncthreads();                                                                           \
                                                                                                   \
        if (!threadIdx.x) {                                                                        \
            __threadfence();                                                                       \
            counter = atomicInc((unsigned int *)counter_d, UINT_MAX);                              \
            if (counter == (logical_blocks * (i + 1) - 1)) {                                       \
                nvshmem_quiet();                                                                   \
                *(counter_d + 1) += 1;                                                             \
            }                                                                                      \
            while (*(counter_d + 1) != i + 1)                                                      \
                ;                                                                                  \
        }                                                                                          \
    }                                                                                              \
    DEFINE_ATOMIC_BW_ENTRY_POINTS(AMO)

#define DEFINE_ATOMIC_BW_FN_ONE_ARG(AMO, SET_EXPR)                                                 \
    static __device__ __forceinline__ void atomic_##AMO##_bw_impl(                                 \
        uint64_t *data_d, volatile unsigned int *counter_d, int len, int pe, int iter,             \
        unsigned int logical_blocks) {                                                             \
        int i, j, peer, tid, slice;                                                                \
        unsigned int counter;                                                                      \
        int threads = logical_blocks * blockDim.x;                                                 \
        tid = blockIdx.x * blockDim.x + threadIdx.x;                                               \
                                                                                                   \
        peer = !pe;                                                                                \
        slice = threads;                                                                           \
                                                                                                   \
        for (i = 0; i < iter; i++) {                                                               \
            for (j = 0; j < len - slice; j += slice) {                                             \
                int idx = j + tid;                                                                 \
                nvshmem_uint64_atomic_##AMO(data_d + idx, SET_EXPR, peer);                         \
                __syncthreads();                                                                   \
            }                                                                                      \
                                                                                                   \
            int idx = j + tid;                                                                     \
            if (idx < len) nvshmem_uint64_atomic_##AMO(data_d + idx, SET_EXPR, peer);              \
                                                                                                   \
            /* synchronizing across blocks */                                                      \
            __syncthreads();                                                                       \
                                                                                                   \
            if (!threadIdx.x) {                                                                    \
                __threadfence();                                                                   \
                counter = atomicInc((unsigned int *)counter_d, UINT_MAX);                          \
                if (counter == (logical_blocks * (i + 1) - 1)) {                                   \
                    *(counter_d + 1) += 1;                                                         \
                }                                                                                  \
                while (*(counter_d + 1) != i + 1)                                                  \
                    ;                                                                              \
            }                                                                                      \
                                                                                                   \
            __syncthreads();                                                                       \
        }                                                                                          \
                                                                                                   \
        /* synchronizing across blocks */                                                          \
        __syncthreads();                                                                           \
                                                                                                   \
        if (!threadIdx.x) {                                                                        \
            __threadfence();                                                                       \
            counter = atomicInc((unsigned int *)counter_d, UINT_MAX);                              \
            if (counter == (logical_blocks * (i + 1) - 1)) {                                       \
                nvshmem_quiet();                                                                   \
                *(counter_d + 1) += 1;                                                             \
            }                                                                                      \
            while (*(counter_d + 1) != i + 1)                                                      \
                ;                                                                                  \
        }                                                                                          \
                                                                                                   \
        __syncthreads();                                                                           \
    }                                                                                              \
    DEFINE_ATOMIC_BW_ENTRY_POINTS(AMO)

#define DEFINE_ATOMIC_BW_FN_TWO_ARG(AMO, COMPARE_EXPR, SET_EXPR)                                   \
    static __device__ __forceinline__ void atomic_##AMO##_bw_impl(                                 \
        uint64_t *data_d, volatile unsigned int *counter_d, int len, int pe, int iter,             \
        unsigned int logical_blocks) {                                                             \
        int i, j, peer, tid, slice;                                                                \
        unsigned int counter;                                                                      \
        int threads = logical_blocks * blockDim.x;                                                 \
        tid = blockIdx.x * blockDim.x + threadIdx.x;                                               \
                                                                                                   \
        peer = !pe;                                                                                \
        slice = threads;                                                                           \
                                                                                                   \
        for (i = 0; i < iter; i++) {                                                               \
            for (j = 0; j < len - slice; j += slice) {                                             \
                int idx = j + tid;                                                                 \
                nvshmem_uint64_atomic_##AMO(data_d + idx, COMPARE_EXPR, SET_EXPR, peer);           \
                __syncthreads();                                                                   \
            }                                                                                      \
                                                                                                   \
            int idx = j + tid;                                                                     \
            if (idx < len) {                                                                       \
                nvshmem_uint64_atomic_##AMO(data_d + idx, COMPARE_EXPR, SET_EXPR, peer);           \
            }                                                                                      \
                                                                                                   \
            /* synchronizing across blocks */                                                      \
            __syncthreads();                                                                       \
                                                                                                   \
            if (!threadIdx.x) {                                                                    \
                __threadfence();                                                                   \
                counter = atomicInc((unsigned int *)counter_d, UINT_MAX);                          \
                if (counter == (logical_blocks * (i + 1) - 1)) {                                   \
                    *(counter_d + 1) += 1;                                                         \
                }                                                                                  \
                while (*(counter_d + 1) != i + 1)                                                  \
                    ;                                                                              \
            }                                                                                      \
                                                                                                   \
            __syncthreads();                                                                       \
        }                                                                                          \
                                                                                                   \
        /* synchronizing across blocks */                                                          \
        __syncthreads();                                                                           \
                                                                                                   \
        if (!threadIdx.x) {                                                                        \
            __threadfence();                                                                       \
            counter = atomicInc((unsigned int *)counter_d, UINT_MAX);                              \
            if (counter == (logical_blocks * (i + 1) - 1)) {                                       \
                nvshmem_quiet();                                                                   \
                *(counter_d + 1) += 1;                                                             \
            }                                                                                      \
            while (*(counter_d + 1) != i + 1)                                                      \
                ;                                                                                  \
        }                                                                                          \
    }                                                                                              \
    DEFINE_ATOMIC_BW_ENTRY_POINTS(AMO)

#endif /* _ATOMIC_BW_COMMON_H_ */
