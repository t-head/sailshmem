/*
 * Copyright (c) 2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 */

#include "nic_detect.h"

#include <string.h>
#include "transport_ib_common.h"

nic_provider_type_t nic_provider_from_name(const char *dev_name) {
    if (!dev_name) return NIC_PROVIDER_UNKNOWN;
    if (strstr(dev_name, "mlx5") || strstr(dev_name, "ibp")) return NIC_PROVIDER_MLX5;
    if (strstr(dev_name, "fic2") || strstr(dev_name, "vsolar")) return NIC_PROVIDER_EIC;
    if (strstr(dev_name, "troce")) return NIC_PROVIDER_TROCE;
    return NIC_PROVIDER_UNKNOWN;
}

nic_provider_type_t nic_provider_from_ibv_device(
    struct ibv_device *dev, const struct nvshmemt_ibv_function_table *ftable) {
    if (!dev || !ftable || !ftable->get_device_name) return NIC_PROVIDER_UNKNOWN;
    return nic_provider_from_name(ftable->get_device_name(dev));
}
