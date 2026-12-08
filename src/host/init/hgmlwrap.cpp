/*
 * Copyright (c) 2022-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#include "internal/host/hgmlwrap.h"
#include <hggc.h>                                        // for HGGC_VERSION
#include <dlfcn.h>                                       // for dlsym, dlclose, dlopen
#include <stdio.h>                                       // for NULL, snprintf
#include <string.h>                                      // for memset
#include "non_abi/nvshmemx_error.h"                      // for NVSHMEMI_ERROR_PRINT
#include "internal/host/debug.h"                         // for INFO, NVSHMEM_INIT
#include "internal/host/util.h"                          // for nvshmemi_options
#include "bootstrap_host_transport/env_defs_internal.h"  // for nvshmemi_options_s

#define LOAD_SYM(handle, symbol, funcptr, optional, ret)        \
    do {                                                        \
        void **cast = (void **)&funcptr;                        \
        void *tmp = dlsym(handle, symbol);                      \
        *cast = tmp;                                            \
        if (*cast == NULL && !optional) {                       \
            NVSHMEMI_ERROR_PRINT("Retrieve %s failed", symbol); \
            ret = NVSHMEMX_ERROR_INTERNAL;                      \
        }                                                       \
    } while (0)

int nvshmemi_hgml_ftable_init(struct hgml_function_table *hgml_ftable, void **hgml_handle) {
    int status = NVSHMEMX_SUCCESS;
    char path[1024];

    if (!nvshmemi_options.HGGC_PATH_provided)
        snprintf(path, 1024, "%s", "libhgml.so");
    else
        snprintf(path, 1024, "%s/%s", nvshmemi_options.HGGC_PATH, "libhgml.so");

    *hgml_handle = dlopen(path, RTLD_NOW);
    if (!(*hgml_handle)) {
        INFO(NVSHMEM_INIT, "HGML library not found. %s", path);
        status = NVSHMEMX_ERROR_NOT_SUPPORTED;
    } else {
        INFO(NVSHMEM_INIT, "HGML library found. %s", path);
        LOAD_SYM(*hgml_handle, "hgmlInit", hgml_ftable->hgmlInit, 0, status);
        LOAD_SYM(*hgml_handle, "hgmlShutdown", hgml_ftable->hgmlShutdown, 0, status);
        LOAD_SYM(*hgml_handle, "hgmlDeviceGetHandleByPciBusId",
                 hgml_ftable->hgmlDeviceGetHandleByPciBusId, 0, status);
        LOAD_SYM(*hgml_handle, "hgmlDeviceGetP2PStatus", hgml_ftable->hgmlDeviceGetP2PStatus, 0,
                 status);
        LOAD_SYM(*hgml_handle, "hgmlDeviceGetCount", hgml_ftable->hgmlDeviceGetCount, 0, status);
        LOAD_SYM(*hgml_handle, "hgmlDeviceGetName", hgml_ftable->hgmlDeviceGetName, 0, status);
        LOAD_SYM(*hgml_handle, "hgmlDeviceGetIndex", hgml_ftable->hgmlDeviceGetIndex, 0, status);
        LOAD_SYM(*hgml_handle, "hgmlDeviceGetPciInfo", hgml_ftable->hgmlDeviceGetPciInfo, 0, status);
        LOAD_SYM(*hgml_handle, "hgmlDeviceGetHandleByIndex", hgml_ftable->hgmlDeviceGetHandleByIndex, 0, status);
        LOAD_SYM(*hgml_handle, "hgmlDeviceGetGpuFabricInfo",
                 hgml_ftable->hgmlDeviceGetGpuFabricInfo, 1, status);
        LOAD_SYM(*hgml_handle, "hgmlDeviceGetFieldValues", hgml_ftable->hgmlDeviceGetFieldValues, 0,
                 status);
        LOAD_SYM(*hgml_handle, "hgmlDeviceGetPlatformInfo", hgml_ftable->hgmlDeviceGetPlatformInfo, 1,
                 status);
    }

    if (status != NVSHMEMX_SUCCESS) {
        nvshmemi_hgml_ftable_fini(hgml_ftable, hgml_handle);
    }
    return status;
}

void nvshmemi_hgml_ftable_fini(struct hgml_function_table *hgml_ftable, void **hgml_handle) {
    if (*hgml_handle) {
        dlclose(*hgml_handle);
        *hgml_handle = NULL;
        memset(hgml_ftable, 0, sizeof(*hgml_ftable));
    }
}
