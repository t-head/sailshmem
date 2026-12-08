/*
 * Copyright (c) 2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 */

#ifndef SAILSHMEM_NIC_DETECT_H
#define SAILSHMEM_NIC_DETECT_H

#include "device_host_transport/nvshmem_common_transport.h"

struct ibv_device;
struct nvshmemt_ibv_function_table;

nic_provider_type_t nic_provider_from_name(const char *dev_name);
nic_provider_type_t nic_provider_from_ibv_device(
    struct ibv_device *dev, const struct nvshmemt_ibv_function_table *ftable);

#endif
