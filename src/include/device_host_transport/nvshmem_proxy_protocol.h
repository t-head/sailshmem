/*
 * Copyright (c) 2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef NVSHMEM_PROXY_PROTOCOL_H
#define NVSHMEM_PROXY_PROTOCOL_H

/* Version 3 adds EIC endpoint hints to proxy requests and publishes 64-bit words atomically. */
#define NVSHMEMI_PROXY_CHANNEL_VERSION 3

/* Host/device layout epoch: common state is 824 bytes and IBGDA QPs are 288 bytes. */
#define NVSHMEMI_DEVICE_LAYOUT_ABI_VERSION 1

#ifdef __cplusplus
extern "C" {
#endif
int nvshmemid_proxy_channel_version(void);
#ifdef __cplusplus
}
#endif

#endif
