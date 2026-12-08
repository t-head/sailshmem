/*
 * Copyright (c) 2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 */

#ifndef SAILSHMEM_NIC_PROVIDER_H
#define SAILSHMEM_NIC_PROVIDER_H

#include "device_host_transport/nvshmem_common_transport.h"

struct ibv_context;

#define NIC_PROVIDER_EIC_MAX_REG_MR_PAGES 16384ULL
#define NIC_PROVIDER_EIC_REG_PAGE_SIZE 4096ULL
#define NIC_PROVIDER_EIC_MAX_REG_MR_LENGTH \
    (NIC_PROVIDER_EIC_MAX_REG_MR_PAGES * NIC_PROVIDER_EIC_REG_PAGE_SIZE)

nic_provider_type_t nic_detect_provider(const char *dev_name, struct ibv_context *context);

#endif
