/*
 * Copyright (c) 2016-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 *
 * Copyright 2011 Sandia Corporation. Under the terms of Contract
 * DE-AC04-94AL85000 with Sandia Corporation, the U.S.  Government
 * retains certain rights in this software.
 *
 * Copyright (c) 2017 Intel Corporation. All rights reserved.
 * This software is available to you under the BSD license.
 *
 * Portions of this file are derived from Sandia OpenSHMEM.
 */

#ifndef _UTIL_H
#define _UTIL_H

#include <stdio.h>
#include <stdint.h>
#include <cassert>
#include <cstring>
#include <hggc.h>
#include <hggc_runtime.h>
#include <string.h>
#include <errno.h>
#include <sys/types.h>
#include <unistd.h>
#include <stdbool.h>
#include <stddef.h>
#include <sstream>
#include <tuple>
#include <vector>
#include <inttypes.h>
#include "device_host/nvshmem_types.h"
#include "non_abi/nvshmemx_error.h"
#include "internal/common/error_codes_internal.h"
#include "internal/host/debug.h"
#include "internal/host/nvshmemi_types.h"
#include "bootstrap_host_transport/env_defs_internal.h"
#include "non_abi/nvshmem_build_options.h"

#ifndef likely
#define likely(x) (__builtin_expect(!!(x), 1))
#endif

#ifndef unlikely
#define unlikely(x) (__builtin_expect(!!(x), 0))
#endif

#define NVSHMEMI_DEBUG_PRINT(...)                           \
    do {                                                    \
        if (nvshmem_debug_level >= NVSHMEM_LOG_TRACE) {     \
            fprintf(stderr, "%s:%d: ", __FILENAME__, __LINE__); \
            fprintf(stderr, __VA_ARGS__);                   \
            fprintf(stderr, "\n");                          \
        }                                                   \
    } while (0)

#define NZ_DEBUG_JMP(status, err, label, ...)                                               \
    do {                                                                                    \
        if (unlikely(status != 0)) {                                                        \
            if (nvshmem_debug_level >= NVSHMEM_LOG_TRACE) {                                 \
                fprintf(stderr, "%s:%d: non-zero status: %d ", __FILENAME__, __LINE__, status); \
                fprintf(stderr, __VA_ARGS__);                                               \
            }                                                                               \
            status = err;                                                                   \
            goto label;                                                                     \
        }                                                                                   \
    } while (0)

#define HGGC_DRIVER_CHECK(cmd)                                                          \
    do {                                                                                \
        HGresult r = cmd;                                                               \
        if (unlikely(HGGC_SUCCESS != r)) {                                              \
            const char *err_str = NULL;                                                 \
            hgGetErrorString(r, &err_str);                                              \
            WARN("Hggc driver failure '%s'", err_str);                                  \
            return NVSHMEMI_UNHANDLED_HGGC_ERROR;                                       \
        }                                                                               \
    } while (false)

#define HGGC_CHECK(stmt)                                                                      \
    do {                                                                                      \
        HGresult result = (stmt);                                                             \
        hgGetErrorString(result, &p_err_str);                                                 \
        if (unlikely(HGGC_SUCCESS != result)) {                                               \
            fprintf(stderr, "[%s:%d] hggc failed with %s \n", __FILENAME__, __LINE__, p_err_str); \
            exit(-1);                                                                         \
        }                                                                                     \
        assert(HGGC_SUCCESS == result);                                                       \
    } while (0)

#define HGGC_RUNTIME_CHECK(stmt)                                                  \
    do {                                                                          \
        hggcError_t result = (stmt);                                              \
        if (unlikely(hggcSuccess != result)) {                                    \
            fprintf(stderr, "[%s:%d] hggc failed with %s \n", __FILENAME__, __LINE__, \
                    hggcGetErrorString(result));                                  \
            exit(-1);                                                             \
        }                                                                         \
        assert(hggcSuccess == result);                                            \
    } while (0)

#define HGGC_RUNTIME_CHECK_GOTO(stmt, res, label)                                 \
    do {                                                                          \
        hggcError_t result = (stmt);                                              \
        if (unlikely(hggcSuccess != result)) {                                    \
            fprintf(stderr, "[%s:%d] hggc failed with %s \n", __FILENAME__, __LINE__, \
                    hggcGetErrorString(result));                                  \
            res = NVSHMEMI_UNHANDLED_HGGC_ERROR;                                  \
            goto label;                                                           \
        }                                                                         \
    } while (0)

#define PCCL_CHECK(cmd)                                                   \
    do {                                                                  \
        pcclResult_t r = cmd;                                             \
        if (r != pcclSuccess) {                                           \
            printf("Failed, PCCL error %s:%d '%s'\n", __FILENAME__, __LINE__, \
                   pccl_ftable.GetErrorString(r));                        \
            exit(EXIT_FAILURE);                                           \
        }                                                                 \
    } while (0)

#define HGGC_RUNTIME_ERROR_STRING(result)                                         \
    do {                                                                          \
        if (unlikely(hggcSuccess != result)) {                                    \
            fprintf(stderr, "[%s:%d] hggc failed with %s \n", __FILENAME__, __LINE__, \
                    hggcGetErrorString(result));                                  \
        }                                                                         \
    } while (0)

#define HGGC_DRIVER_ERROR_STRING(result)                                                      \
    do {                                                                                      \
        if (unlikely(HGGC_SUCCESS != result)) {                                               \
            hgGetErrorString(result, &p_err_str);                                             \
            fprintf(stderr, "[%s:%d] hggc failed with %s \n", __FILENAME__, __LINE__, p_err_str); \
        }                                                                                     \
    } while (0)

#define NVSHMEM_API_NOT_SUPPORTED_WITH_LIMITED_MPG_RUNS()                                        \
    if (nvshmemi_is_limited_mpg_run) {                                                           \
        fprintf(stderr,                                                                          \
                "[%s:%d] Called NVSHMEM API not supported with limited MPG (Multiple Processes " \
                "Per GPU) runs\n",                                                               \
                __FILENAME__, __LINE__);                                                             \
        exit(-1);                                                                                \
    }


#define NVSHMEMU_MAPPED_PTR_TRANSLATE(toPtr, fromPtr, peer)                          \
    toPtr = (void *)((char *)(nvshmemi_state->heap_obj->get_local_pe_base()[peer]) + \
                     ((char *)fromPtr - (char *)(nvshmemi_device_state.heap_base)));

#define NVSHMEMU_UNMAPPED_PTR_PE_TRANSLATE(toPtr, fromPtr, peer)                                  \
    if (nvshmemi_device_state.enable_rail_opt) {                                                  \
        int proxy_pe = (peer / nvshmemi_state->npes_node) * nvshmemi_state->npes_node +           \
                       nvshmemi_state->mype_node;                                                 \
        toPtr = (void *)((char *)(nvshmemi_state->heap_obj->get_remote_pe_base()[proxy_pe]) +     \
                         +((int)(peer % nvshmemi_state->npes_node) - nvshmemi_state->mype_node) * \
                             nvshmemi_device_state.heap_size +                                    \
                         ((char *)fromPtr - (char *)(nvshmemi_device_state.heap_base)));          \
        peer = proxy_pe;                                                                          \
    } else {                                                                                      \
        toPtr = (void *)((char *)(nvshmemi_state->heap_obj->get_remote_pe_base()[peer]) +         \
                         ((char *)fromPtr - (char *)(nvshmemi_device_state.heap_base)));          \
    }

#define NVSHMEMU_UNMAPPED_PTR_TRANSLATE(toPtr, fromPtr, peer)                      \
    toPtr = (void *)((char *)(nvshmemi_device_state.peer_heap_base_remote[peer]) + \
                     ((char *)fromPtr - (char *)(nvshmemi_device_state.heap_base)));

#define NVSHMEMU_PE_TRANSLATE(peer)                                                 \
    do {                                                                            \
        if (nvshmemi_device_state.enable_rail_opt) {                                \
            peer = (peer / nvshmemi_state->npes_node) * nvshmemi_state->npes_node + \
                   nvshmemi_state->mype_node;                                       \
        }                                                                           \
    } while (0)

int nvshmemu_get_num_gpus_per_node();

uint64_t nvshmemu_getHostHash();
nvshmemResult_t nvshmemu_gethostname(char *hostname, int maxlen);
void setup_sig_handler();
char *nvshmemu_hexdump(void *ptr, size_t len);
void nvshmemu_debug_log_cpuset(int category, const char *thread_name);

#define NVSHMEMI_WRAPLEN 80
char *nvshmemu_wrap(const char *str, const size_t wraplen, const char *indent,
                    const int strip_backticks);

inline size_t nvshmemu_compute_log2(size_t x) {
    size_t tmp = x;
    size_t y = 0;
    while (tmp >> 1) {
        tmp >>= 1;
        y++;
    }

    return y;
}

extern const char *p_err_str;

extern struct nvshmemi_options_s nvshmemi_options;
extern int nvshmemi_job_connectivity;

enum { NVSHMEMI_OPTIONS_STYLE_INFO = 0, NVSHMEMI_OPTIONS_STYLE_RST };

int nvshmemi_options_init(void);
void nvshmemi_options_print(int style);
int nvshmemi_check_state_and_init();
void nvshmemi_ibgda_get_device_state(void **state);
void nvshmemi_gpunetio_get_device_state(void **state);

// Get current Compute Capability
inline int get_hggc_comp_cap() {
    int hggcDev;
    if (hggcGetDevice(&hggcDev) != hggcSuccess) return 0;
    int ccMajor, ccMinor;
    if (hggcDeviceGetAttribute(&ccMajor, hggcDevAttrComputeCapabilityMajor, hggcDev) != hggcSuccess) return 0;
    if (hggcDeviceGetAttribute(&ccMinor, hggcDevAttrComputeCapabilityMinor, hggcDev) != hggcSuccess) return 0;
    return ccMajor * 10 + ccMinor;
}


#define NVSHMEMU_FOR_EACH(__index, count) \
    for (uint64_t __index = 0; __index < (uint64_t)(count); __index++)
#define NVSHMEMU_FOR_EACH_IF(x, count, condition, code) \
    do {                                                \
        NVSHMEMU_FOR_EACH(x, count) {                   \
            if ((condition)) {                          \
                do {                                    \
                    code                                \
                } while (0);                            \
            }                                           \
        }                                               \
    } while (0)
#define NVSHMEMU_ROUND_UP(x, y) (((x) + (y)-1) / (y)) * (y)
#define NVSHMEMU_HOST_PTR_FREE(ptr) \
    do {                            \
        if ((ptr)) {                \
            free(ptr);              \
            ptr = NULL;             \
        }                           \
    } while (0)

#define NVSHMEMU_HOST_PTR_DELETE(ptr) \
    do {                              \
        if ((ptr) != nullptr) {       \
            delete (ptr);             \
            (ptr) = nullptr;          \
        }                             \
    } while (0)

/* Inspired from C++ bitset */
#define NVSHMEMU_IS_BIT_SET(bmp, bitpos) ((bmp) & (1 << (bitpos)))
#define NVSHMEMU_SET_BIT(bmp, bitpos) ((bmp) | (1 << (bitpos)))
#define NVSHMEMU_CLEAR_BIT(bmp, bitpos) ((bmp) & ~(1 << (bitpos)))

#endif
