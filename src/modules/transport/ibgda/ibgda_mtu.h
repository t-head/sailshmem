/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 * See LICENSE.txt for more license information
 */

#ifndef SAILSHMEM_IBGDA_MTU_H
#define SAILSHMEM_IBGDA_MTU_H

#include <cstddef>
#include <cstdint>

// Extended verbs MTU encodings are not ordered by their size.
static constexpr uint32_t ibgda_mtu_sizes[] = {0, 256, 512, 1024, 2048,
                                                4096, 8192, 4480, 8576};

static inline uint32_t ibgda_mtu_to_bytes(int mtu) {
    return mtu > 0 && static_cast<size_t>(mtu) < sizeof(ibgda_mtu_sizes) /
                                                    sizeof(ibgda_mtu_sizes[0])
               ? ibgda_mtu_sizes[mtu]
               : 0;
}

static inline int ibgda_mtu_from_bytes(uint32_t bytes) {
    for (size_t i = 1; i < sizeof(ibgda_mtu_sizes) / sizeof(ibgda_mtu_sizes[0]); ++i) {
        if (ibgda_mtu_sizes[i] == bytes) return static_cast<int>(i);
    }
    return 0;
}

static inline uint32_t ibgda_common_mtu_bytes(int local_mtu, int peer_mtu) {
    uint32_t local = ibgda_mtu_to_bytes(local_mtu);
    uint32_t peer = ibgda_mtu_to_bytes(peer_mtu);
    return local < peer ? local : peer;
}

#endif
