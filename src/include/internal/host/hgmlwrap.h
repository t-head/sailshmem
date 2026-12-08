/*
 * Copyright (c) 2022-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef HGML_WRAP_H
#define HGML_WRAP_H

#include <hggc.h>
#include <hgml.h>

#ifndef HGML_GPU_FABRIC_STATE_COMPLETED
#define HGML_GPU_FABRIC_STATE_COMPLETED 3
#endif

#ifndef hgmlGpuFabricInfo_v2
#define hgmlGpuFabricInfo_v2 (unsigned int)(sizeof(hgmlGpuFabricInfo_v2_t) | (2 << 24U))
#endif

#ifndef HGML_GPU_FABRIC_UUID_LEN
#define HGML_GPU_FABRIC_UUID_LEN 16
#endif

#define HGML_CHECK(stmt)                                                                      \
    do {                                                                                      \
        hgmlReturn_t result = (stmt);                                                         \
        if (unlikely(HGML_SUCCESS != result)) {                                               \
            fprintf(stderr, "[%s:%d] HGML failed with error code %d \n", __FILE__, __LINE__,  \
                    result);                                                                   \
            exit(-1);                                                                         \
        }                                                                                     \
        assert(HGML_SUCCESS == result);                                                       \
    } while (0)

struct hgml_function_table {
    hgmlReturn_t (*hgmlInit)(void);
    hgmlReturn_t (*hgmlShutdown)(void);
    hgmlReturn_t (*hgmlDeviceGetHandleByPciBusId)(const char *pciBusId, hgmlDevice_t *device);
    hgmlReturn_t (*hgmlDeviceGetP2PStatus)(hgmlDevice_t device1, hgmlDevice_t device2,
                                           hgmlGpuP2PCapsIndex_t caps,
                                           hgmlGpuP2PStatus_t *p2pStatus);
    hgmlReturn_t (*hgmlDeviceGetCount)(unsigned int* deviceCount);
    hgmlReturn_t (*hgmlDeviceGetName)(hgmlDevice_t device, char* name, unsigned int length);
    hgmlReturn_t (*hgmlDeviceGetIndex)(hgmlDevice_t device, unsigned int* index);
    hgmlReturn_t (*hgmlDeviceGetPciInfo)(hgmlDevice_t device, hgmlPciInfo_t* pci);
    hgmlReturn_t (*hgmlDeviceGetHandleByIndex)(unsigned int index, hgmlDevice_t* device);
    hgmlReturn_t (*hgmlDeviceGetGpuFabricInfo)(hgmlDevice_t device, hgmlGpuFabricInfo_t *info);
    hgmlReturn_t (*hgmlDeviceGetFieldValues)(hgmlDevice_t device, unsigned int count,
                                             hgmlFieldValue_t *values);
    hgmlReturn_t (*hgmlDeviceGetPlatformInfo)(hgmlDevice_t device, hgmlPlatformInfo_t *platformInfo);
};

int nvshmemi_hgml_ftable_init(struct hgml_function_table *hgml_ftable, void **hgml_handle);
void nvshmemi_hgml_ftable_fini(struct hgml_function_table *hgml_ftable, void **hgml_handle);

#endif
