/*
 * Copyright (c) 2020, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef COLL_TEST_H
#define COLL_TEST_H
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <unistd.h>
#include "nvshmem.h"
#include "nvshmemx.h"

#ifdef NVSHMEMTEST_MPI_SUPPORT
#include "mpi.h"
#endif
#include "utils.h"
#include <hggc_runtime.h>
#include <algorithm>

#define ELEMS_PER_THREAD 32
#define NVSHM_TEST_NUM_TPB 32
#undef MAX_ELEMS
#define MAX_ELEMS (ELEMS_PER_THREAD * NVSHM_TEST_NUM_TPB)
#define MAX_NPES 576
#define MAX_ITER 32
#define LARGEST_DT uint64_t

#define HGGC_RUNTIME_CHECK(stmt)                                                  \
    do {                                                                          \
        hggcError_t result = (stmt);                                              \
        if (hggcSuccess != result) {                                              \
            fprintf(stderr, "[%s:%d] hggc failed with %s \n", __FILE__, __LINE__, \
                    hggcGetErrorString(result));                                  \
            status = -1;                                                          \
            goto out;                                                             \
        }                                                                         \
        assert(hggcSuccess == result);                                            \
    } while (0)

#endif /*COLL_TEST_H*/
