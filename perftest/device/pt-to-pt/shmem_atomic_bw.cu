/*
 * Copyright (c) 2021, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#define CUMODULE_NAME "shmem_atomic_bw.hgbin"

#include "atomic_bw_common.h"

#if defined __cplusplus || defined NVSHMEM_HOSTLIB_ONLY
extern "C" {
#endif

DEFINE_ATOMIC_BW_FN_NO_ARG(inc);
DEFINE_ATOMIC_BW_FN_NO_ARG(fetch_inc);

DEFINE_ATOMIC_BW_FN_ONE_ARG(add, 1);
DEFINE_ATOMIC_BW_FN_ONE_ARG(fetch_add, 1);

DEFINE_ATOMIC_BW_FN_ONE_ARG(and, (*(data_d + idx) << (i + 1)));
DEFINE_ATOMIC_BW_FN_ONE_ARG(fetch_and, (*(data_d + idx) << (i + 1)));

DEFINE_ATOMIC_BW_FN_ONE_ARG(or, (*(data_d + idx) << i));
DEFINE_ATOMIC_BW_FN_ONE_ARG(fetch_or, (*(data_d + idx) << i));

DEFINE_ATOMIC_BW_FN_ONE_ARG(xor, 1);
DEFINE_ATOMIC_BW_FN_ONE_ARG(fetch_xor, 1);

DEFINE_ATOMIC_BW_FN_ONE_ARG(swap, i + 1);
DEFINE_ATOMIC_BW_FN_ONE_ARG(set, i + 1);

DEFINE_ATOMIC_BW_FN_TWO_ARG(compare_swap, i, i + 1);

#if defined __cplusplus || defined NVSHMEM_HOSTLIB_ONLY
}
#endif

int main(int argc, char *argv[]) {
    int mype, npes;
    int size;
    int nelems;
    uint64_t *data_d = NULL;
    uint64_t set_value;
    unsigned int *counter_d = nullptr;
    read_args(argc, argv, max_grid_sync_ctas);

    int max_blocks = num_blocks, max_threads = threads_per_block;
    int array_size, i;
    void **h_tables;
    uint64_t *h_size_arr;
    double *h_bw;
    char perf_table_name[30];

    int iter = iters;
    int skip = warmup_iters;

    float milliseconds;
    hggcEvent_t start, stop;

    init_wrapper(&argc, &argv);

    if (use_cubin) {
        init_cumodule(CUMODULE_NAME);
    }

    HGGC_CHECK(hggcEventCreate(&start));
    HGGC_CHECK(hggcEventCreate(&stop));

    mype = nvshmem_my_pe();
    npes = nvshmem_n_pes();

    if (npes != 2) {
        fprintf(stderr, "This test requires exactly two processes   \n");
        goto finalize;
    }

    array_size = max_size_log;
    alloc_tables(&h_tables, 2, array_size);
    h_size_arr = (uint64_t *)h_tables[0];
    h_bw = (double *)h_tables[1];

    if (use_mmap) {
        data_d = (uint64_t *)allocate_mmap_buffer(max_size, mem_handle_type, use_egm, true);
        DEBUG_PRINT("Allocated mmap buffer\n");
    } else {
        data_d = (uint64_t *)nvshmem_malloc(max_size);
        DEBUG_PRINT("Allocated nvshmem malloc buffer\n");
        HGGC_CHECK(hggcMemset(data_d, 0, max_size));
    }

    HGGC_CHECK(hggcMalloc((void **)&counter_d, sizeof(unsigned int) * 2));
    HGGC_CHECK(hggcMemset(counter_d, 0, sizeof(unsigned int) * 2));

    HGGC_CHECK(hggcDeviceSynchronize());

    strncpy(perf_table_name, ("shmem_atomic_" + test_amo.name).c_str(), 30);

    i = 0;
    if (mype == 0) {
        for (size = min_size; size <= max_size; size *= step_factor) {
            int blocks = max_blocks, threads = max_threads;
            nelems = size / sizeof(uint64_t);
            h_size_arr[i] = size;
            HGGC_CHECK(hggcMemset(counter_d, 0, sizeof(unsigned int) * 2));

            /* Do warmup round for NIC cache. */
            switch (test_amo.type) {
                case AMO_INC: {
                    launch_atomic_inc_bw(blocks, threads, data_d, counter_d, nelems, mype, skip);
                    break;
                }
                case AMO_SET: {
                    launch_atomic_set_bw(blocks, threads, data_d, counter_d, nelems, mype, skip);
                    break;
                }
                case AMO_ADD: {
                    launch_atomic_add_bw(blocks, threads, data_d, counter_d, nelems, mype, skip);
                    break;
                }
                case AMO_AND: {
                    if (use_egm) {
                        memset(data_d, 0xFF, size);
                    } else {
                        HGGC_CHECK(hggcMemset(data_d, 0xFF, size));
                    }
                    launch_atomic_and_bw(blocks, threads, data_d, counter_d, nelems, mype, skip);
                    break;
                }
                case AMO_OR: {
                    if (use_egm) {
                        memset(data_d, 0xFF, size);
                    } else {
                        HGGC_CHECK(hggcMemset(data_d, 0xFF, size));
                    }
                    launch_atomic_or_bw(blocks, threads, data_d, counter_d, nelems, mype, skip);
                    break;
                }
                case AMO_XOR: {
                    set_value = 1;
                    for (size_t j = 0; j < size / sizeof(uint64_t); j++) {
                        HGGC_CHECK(hggcMemcpy((data_d + j), &set_value, sizeof(uint64_t), hggcMemcpyHostToDevice));
                    }
                    launch_atomic_xor_bw(blocks, threads, data_d, counter_d, nelems, mype, skip);
                    break;
                }
                case AMO_FETCH_INC: {
                    launch_atomic_fetch_inc_bw(blocks, threads, data_d, counter_d, nelems,
                                               mype, skip);
                    break;
                }
                case AMO_FETCH_ADD: {
                    launch_atomic_fetch_add_bw(blocks, threads, data_d, counter_d, nelems,
                                               mype, skip);
                    break;
                }
                case AMO_FETCH_AND: {
                    if (use_egm) {
                        memset(data_d, 0xFF, size);
                    } else {
                        HGGC_CHECK(hggcMemset(data_d, 0xFF, size));
                    }
                    launch_atomic_fetch_and_bw(blocks, threads, data_d, counter_d, nelems,
                                               mype, skip);
                    break;
                }
                case AMO_FETCH_OR: {
                    if (use_egm) {
                        memset(data_d, 0xFF, size);
                    } else {
                        HGGC_CHECK(hggcMemset(data_d, 0xFF, size));
                    }
                    launch_atomic_fetch_or_bw(blocks, threads, data_d, counter_d, nelems,
                                              mype, skip);
                    break;
                }
                case AMO_FETCH_XOR: {
                    for (size_t j = 0; j < nelems; j++) {
                        HGGC_CHECK(hggcMemcpy((data_d + j), &set_value, sizeof(uint64_t), hggcMemcpyHostToDevice));
                    }
                    launch_atomic_fetch_xor_bw(blocks, threads, data_d, counter_d, nelems,
                                               mype, skip);
                    break;
                }
                case AMO_SWAP: {
                    launch_atomic_swap_bw(blocks, threads, data_d, counter_d, nelems, mype, skip);
                    break;
                }
                case AMO_COMPARE_SWAP: {
                    launch_atomic_compare_swap_bw(blocks, threads, data_d, counter_d, nelems,
                                                  mype, skip);
                    break;
                }
                default: {
                    /* Should be unreachable */
                    fprintf(stderr, "Error, unsupported Atomic op %d.\n", test_amo.type);
                    goto finalize;
                }
            }
            HGGC_CHECK(hggcGetLastError());
            HGGC_CHECK(hggcDeviceSynchronize());
            nvshmem_barrier_all();

            /* reset values in code. */
            HGGC_CHECK(hggcMemset(counter_d, 0, sizeof(unsigned int) * 2));
            switch (test_amo.type) {
                case AMO_AND: {
                    if (use_egm) {
                        memset(data_d, 0xFF, size);
                    } else {
                        HGGC_CHECK(hggcMemset(data_d, 0xFF, size));
                    }
                    break;
                }
                case AMO_OR: {
                    if (use_egm) {
                        memset(data_d, 0xFF, size);
                    } else {
                        HGGC_CHECK(hggcMemset(data_d, 0xFF, size));
                    }
                    break;
                }
                case AMO_XOR: {
                    set_value = 1;
                    for (size_t j = 0; j < size / sizeof(uint64_t); j++) {
                        HGGC_CHECK(hggcMemcpy((data_d + j), &set_value, sizeof(uint64_t), hggcMemcpyHostToDevice));
                    }
                    break;
                }
                case AMO_FETCH_AND: {
                    if (use_egm) {
                        memset(data_d, 0xFF, size);
                    } else {
                        HGGC_CHECK(hggcMemset(data_d, 0xFF, size));
                    }
                    break;
                }
                case AMO_FETCH_OR: {
                    if (use_egm) {
                        memset(data_d, 0xFF, size);
                    } else {
                        HGGC_CHECK(hggcMemset(data_d, 0xFF, size));
                    }
                    break;
                }
                case AMO_FETCH_XOR: {
                    for (size_t j = 0; j < size / sizeof(uint64_t); j++) {
                        hggcMemcpy((data_d + j), &set_value, sizeof(uint64_t),
                                   hggcMemcpyHostToDevice);
                    }
                    break;
                }
                default: { break; }
            }
            HGGC_CHECK(hggcGetLastError());
            HGGC_CHECK(hggcDeviceSynchronize());
            nvshmem_barrier_all();

            HGGC_CHECK(hggcEventRecord(start));
            switch (test_amo.type) {
                case AMO_INC: {
                    launch_atomic_inc_bw(blocks, threads, data_d, counter_d, nelems, mype, iter);
                    break;
                }
                case AMO_SET: {
                    launch_atomic_set_bw(blocks, threads, data_d, counter_d, nelems, mype, iter);
                    break;
                }
                case AMO_ADD: {
                    launch_atomic_add_bw(blocks, threads, data_d, counter_d, nelems, mype, iter);
                    break;
                }
                case AMO_AND: {
                    launch_atomic_and_bw(blocks, threads, data_d, counter_d, nelems, mype, iter);
                    break;
                }
                case AMO_OR: {
                    launch_atomic_or_bw(blocks, threads, data_d, counter_d, nelems, mype, iter);
                    break;
                }
                case AMO_XOR: {
                    launch_atomic_xor_bw(blocks, threads, data_d, counter_d, nelems, mype, iter);
                    break;
                }
                case AMO_FETCH_INC: {
                    launch_atomic_fetch_inc_bw(blocks, threads, data_d, counter_d, nelems,
                                               mype, iter);
                    break;
                }
                case AMO_FETCH_ADD: {
                    launch_atomic_fetch_add_bw(blocks, threads, data_d, counter_d, nelems,
                                               mype, iter);
                    break;
                }
                case AMO_FETCH_AND: {
                    launch_atomic_fetch_and_bw(blocks, threads, data_d, counter_d, nelems,
                                               mype, iter);
                    break;
                }
                case AMO_FETCH_OR: {
                    launch_atomic_fetch_or_bw(blocks, threads, data_d, counter_d, nelems,
                                              mype, iter);
                    break;
                }
                case AMO_FETCH_XOR: {
                    launch_atomic_fetch_xor_bw(blocks, threads, data_d, counter_d, nelems,
                                               mype, iter);
                    break;
                }
                case AMO_SWAP: {
                    launch_atomic_swap_bw(blocks, threads, data_d, counter_d, nelems, mype, iter);
                    break;
                }
                case AMO_COMPARE_SWAP: {
                    launch_atomic_compare_swap_bw(blocks, threads, data_d, counter_d, nelems,
                                                  mype, iter);
                    break;
                }
                default: {
                    /* Should be unreachable */
                    fprintf(stderr, "Error, unsupported Atomic op %d.\n", test_amo.type);
                    goto finalize;
                }
            }
            HGGC_CHECK(hggcEventRecord(stop));
            HGGC_CHECK(hggcGetLastError());
            HGGC_CHECK(hggcEventSynchronize(stop));
            HGGC_CHECK(hggcEventElapsedTime(&milliseconds, start, stop));

            h_bw[i] = size / (milliseconds * (B_TO_GB / (iter * MS_TO_S)));
            nvshmem_barrier_all();
            i++;
        }
    } else {
        for (size = min_size; size <= max_size; size *= step_factor) {
            nvshmem_barrier_all();
            nvshmem_barrier_all();
            nvshmem_barrier_all();
        }
    }

    if (mype == 0) {
        print_table_basic(perf_table_name, "None", "size (Bytes)", "BW", "GB/sec", '+', h_size_arr,
                          h_bw, i);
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
    if (h_tables) free_tables(h_tables, 2);
    finalize_wrapper();

    return 0;
}
