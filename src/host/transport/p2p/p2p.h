/*
 * Copyright (c) 2016-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef _P2P_H
#define _P2P_H

#include <stdint.h>  // IWYU pragma: keep
// IWYU pragma: no_include <bits/stdint-uintn.h>
#include <hggc.h>
#include "internal/host_transport/nvshmemi_transport_defines.h"

typedef struct {
    int ndev;
    HGdevice *hgdev;
    int *devid;
    HGdeviceptr *curetval;
    HGdevice hgdevice;
    int device_id;
    uint64_t hostHash;
    pcie_id_t *pcie_ids;
    char pcie_bdf[NVSHMEM_PCIE_BDF_BUFFER_LEN];
} transport_p2p_state_t;

#endif
