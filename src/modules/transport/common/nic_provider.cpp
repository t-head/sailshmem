/*
 * Copyright (c) 2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 */

#include "nic_provider.h"
#include "nic_detect.h"

nic_provider_type_t nic_detect_provider(const char *dev_name, struct ibv_context *context) {
    (void)context;
    return nic_provider_from_name(dev_name);
}
