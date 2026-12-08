/*
 * Copyright (c) 2016-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef __NVSHMEM_TRANSPORT_COMMON_H
#define __NVSHMEM_TRANSPORT_COMMON_H

#if !defined __HGGCCC_RTC__
#include <stdint.h>
#include <limits.h>
#else
#include <hggc/std/cstdint>
#include <hggc/std/climits>
#endif

/* Provider of the active NIC transport.  Keep the TSOE numeric slot reserved
 * so device and host use the same IDs as the deployed provider interface. */
typedef enum {
    NIC_PROVIDER_UNKNOWN = 0,
    NIC_PROVIDER_MLX5,
    NIC_PROVIDER_TSOE,
    NIC_PROVIDER_EIC,
    NIC_PROVIDER_TROCE,
} nic_provider_type_t;

static inline const char *nic_provider_to_string(nic_provider_type_t provider) {
    switch (provider) {
        case NIC_PROVIDER_MLX5: return "MLX5";
        case NIC_PROVIDER_EIC: return "EIC";
        case NIC_PROVIDER_TROCE: return "TROCE";
        case NIC_PROVIDER_TSOE: return "TSOE";
        default: return "UNKNOWN";
    }
}

typedef enum {
    NVSHMEMI_OP_PUT = 1,
    NVSHMEMI_OP_P = 2,
    NVSHMEMI_OP_PUT_SIGNAL = 3,
    NVSHMEMI_OP_GET = 4,
    NVSHMEMI_OP_G = 5,
    NVSHMEMI_OP_FENCE = 6,
    NVSHMEMI_OP_AMO = 7,
    NVSHMEMI_OP_QUIET = 8,
    /* Proxy AMO v2 has a 40-byte base request (48 with an explicit QP).
     * Legacy AMO opcodes were used with both 40- and 48-byte bases and
     * cannot be safely decoded when host and device builds are mixed. */
    NVSHMEMI_OP_AMO_V2 = 9,
    NVSHMEMI_OP_QP_OP_OFFSET = 100,
    NVSHMEMI_OP_PUT_QP = 101,
    NVSHMEMI_OP_P_QP = 102,
    NVSHMEMI_OP_PUT_SIGNAL_QP = 103,
    NVSHMEMI_OP_GET_QP = 104,
    NVSHMEMI_OP_G_QP = 105,
    NVSHMEMI_OP_FENCE_QP = 106,
    NVSHMEMI_OP_AMO_QP = 107,
    NVSHMEMI_OP_QUIET_QP = 108,
    NVSHMEMI_OP_AMO_V2_QP = 109,
    NVSHMEMI_OP_SENTINEL = INT_MAX,
} nvshmemi_op_t;

typedef enum { NVSHMEM_SIGNAL_SET = 9, NVSHMEM_SIGNAL_ADD = 10 } nvshmemx_signal_op_t;

typedef enum {
    NVSHMEMI_AMO_ACK = 1,
    NVSHMEMI_AMO_INC = 2,
    NVSHMEMI_AMO_SET = 3,
    NVSHMEMI_AMO_ADD = 4,
    NVSHMEMI_AMO_AND = 5,
    NVSHMEMI_AMO_OR = 6,
    NVSHMEMI_AMO_XOR = 7,
    NVSHMEMI_AMO_SIGNAL = 8,
    NVSHMEMI_AMO_SIGNAL_SET = NVSHMEM_SIGNAL_SET,  // Note - NVSHMEM_SIGNAL_SET == 9
    NVSHMEMI_AMO_SIGNAL_ADD = NVSHMEM_SIGNAL_ADD,  // Note - NVSHMEM_SIGNAL_ADD == 10
    NVSHMEMI_AMO_END_OF_NONFETCH = 11,             // end of nonfetch atomics
    NVSHMEMI_AMO_FETCH = 12,
    NVSHMEMI_AMO_FETCH_INC = 13,
    NVSHMEMI_AMO_FETCH_ADD = 14,
    NVSHMEMI_AMO_FETCH_AND = 15,
    NVSHMEMI_AMO_FETCH_OR = 16,
    NVSHMEMI_AMO_FETCH_XOR = 17,
    NVSHMEMI_AMO_SWAP = 18,
    NVSHMEMI_AMO_COMPARE_SWAP = 19,
    NVSHMEMI_AMO_OP_SENTINEL = INT_MAX,
} nvshmemi_amo_t;

/* Flag bit set in the proxy channel amo field to indicate floating-point type.
 * The proxy handler strips this flag before extracting the amo_t op. */
#define NVSHMEMI_AMO_FLOAT_BIT 0x80

typedef struct {
    volatile uint64_t data;
    volatile uint64_t flag;
} g_elem_t;

#endif
