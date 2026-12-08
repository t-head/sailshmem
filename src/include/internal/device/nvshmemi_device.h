/*
 * Copyright (c) 2024, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef _NVSHMEMI_DEVICE_STATE_H_
#define _NVSHMEMI_DEVICE_STATE_H_

#include <hggc_runtime.h>
#if !defined __HGGCCC_RTC__
#include <stdio.h>
#endif

int nvshmemi_setup_collective_launch();
int nvshmemi_teardown_collective_launch();

int nvshmemi_check_state_and_init_d();
typedef struct {
    hggcStream_t stream;
    hggcEvent_t begin_event;
    hggcEvent_t end_event;
} collective_launch_params_t;

typedef struct {
    int multi_processor_count;
    int cooperative_launch;
} hggc_device_attributes_t;

typedef struct nvshmemi_device_state {
    bool is_initialized;
    int hggc_device_id;
    hggc_device_attributes_t cu_dev_attrib;
    collective_launch_params_t claunch_params;
} nvshmemi_device_state_t;

extern nvshmemi_device_state_t nvshmemi_device_only_state;

#endif
