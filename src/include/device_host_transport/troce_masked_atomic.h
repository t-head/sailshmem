/*
 * Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include "device_host_transport/nvshmem_common_transport.h"

#if defined(__HGGCCC__) || defined(__HGGCCC_RTC__) || defined(__CUDACC__) || defined(__clang_llvm_bitcode_lib__)
#define TROCE_HD __host__ __device__
#else
#define TROCE_HD
#endif

TROCE_HD static inline bool troce_amo_aligned(uint64_t addr, unsigned bytes) {
    return (bytes == 4 || bytes == 8) && addr % bytes == 0;
}

// Host-order operands shared by verbs and direct posting. For FA, the
// second operand prevents carry out of each selected bit (all bits => XOR).
struct troce_masked_atomic {
    uint64_t swap_add;
    uint64_t compare_limit;
    uint64_t swap_mask;
    uint64_t compare_mask;
    bool cs;
};

TROCE_HD static inline bool troce_masked_operands(troce_masked_atomic &a, nvshmemi_amo_t op,
                                                  unsigned bytes, bool fp, uint64_t val,
                                                  uint64_t cmp) {
    if (bytes != 4 && bytes != 8) return false;
    if (fp && op != NVSHMEMI_AMO_SET && op != NVSHMEMI_AMO_SWAP && op != NVSHMEMI_AMO_FETCH)
        return false;
    const uint64_t full = bytes == 4 ? UINT32_MAX : UINT64_MAX;
    val &= full;
    a = {val, 0, 0, 0, false};
    switch (op) {
        case NVSHMEMI_AMO_FETCH: a.swap_add = 0; break;
        case NVSHMEMI_AMO_ADD:
        case NVSHMEMI_AMO_FETCH_ADD: break;
        case NVSHMEMI_AMO_INC:
        case NVSHMEMI_AMO_FETCH_INC: a.swap_add = 1; break;
        case NVSHMEMI_AMO_XOR:
        case NVSHMEMI_AMO_FETCH_XOR: a.compare_limit = full; break;
        case NVSHMEMI_AMO_SET:
        case NVSHMEMI_AMO_SWAP: a = {val, 0, full, 0, true}; break;
        case NVSHMEMI_AMO_AND:
        case NVSHMEMI_AMO_FETCH_AND: a = {0, 0, full ^ val, 0, true}; break;
        case NVSHMEMI_AMO_OR:
        case NVSHMEMI_AMO_FETCH_OR: a = {val, 0, val, 0, true}; break;
        case NVSHMEMI_AMO_COMPARE_SWAP: a = {val, cmp & full, full, full, true}; break;
        default: return false;  // Includes flush-write and put-with-signal operations.
    }
    return true;
}

#undef TROCE_HD
