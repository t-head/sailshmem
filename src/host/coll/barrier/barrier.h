/*
 * Copyright (c) 2020, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef NVSHMEMI_BARRIER_CPU_H
#define NVSHMEMI_BARRIER_CPU_H
#include <hggc_runtime.h>
#include "device_host/nvshmem_types.h"

int nvshmemi_call_barrier_on_stream_kernel(nvshmem_team_t team, hggcStream_t stream);
int nvshmemi_call_sync_on_stream_kernel(nvshmem_team_t team, hggcStream_t stream);
void nvshmemxi_barrier_all_on_stream(hggcStream_t);
void nvshmemxi_barrier_on_stream(nvshmem_team_t team, hggcStream_t stream);
void nvshmemxi_sync_all_on_stream(hggcStream_t);

#endif /* NVSHMEMI_BARRIER_CPU_H */
