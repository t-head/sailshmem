/*
 * Copyright (c) 2022, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#include <hggc.h>  // for HGresult
#include <hggcTypedefs.h>
#include <hggc_runtime.h>                                // for hggcDriverGetVersion
#include <dlfcn.h>                                       // for dlsym, dlopen, RTLD...
#include <stdio.h>                                       // for NULL, snprintf
#include "internal/host/debug.h"                         // for WARN, INFO, NVSHMEM...
#include "internal/common/error_codes_internal.h"          // for NVSHMEMI_SYSTEM_ERROR
#include "internal/host/util.h"                          // for nvshmemi_options
#include "internal/host_transport/hggcwrap.h"            // for nvshmemi_hggc_fn_table
#include "bootstrap_host_transport/env_defs_internal.h"  // for nvshmemi_options_s

static enum {
    hggcUninitialized,
    hggcInitializing,
    hggcInitialized,
    hggcError
} hggcState = hggcUninitialized;

static void *hggcLib;
static int hggcDriverVersion;

static int hggcPfnFuncLoader(struct nvshmemi_hggc_fn_table *table) {
    HGresult res;

#define LOAD_SYM(table, symbol, version, sym_suffix, ignore)                                       \
    do {                                                                                           \
        bool not_found = false;                                                                    \
        if (table->pfn_hgGetProcAddress) {                                                         \
            res =                                                                                  \
                table->pfn_hgGetProcAddress(#symbol, (void **)(&table->pfn_##symbol), version, 0); \
            if (res != 0) not_found = true;                                                        \
        } else {                                                                                   \
            table->pfn_##symbol = (PFN_##symbol##_v##version)dlsym(hggcLib, #symbol #sym_suffix);  \
            if (table->pfn_##symbol == NULL) not_found = true;                                     \
        }                                                                                          \
        if (not_found) {                                                                           \
            if (!ignore) {                                                                         \
                WARN("Retrieve %s version %d failed", #symbol #sym_suffix, hggcDriverVersion);     \
                return NVSHMEMI_SYSTEM_ERROR;                                                      \
            }                                                                                      \
        }                                                                                          \
    } while (0)

    LOAD_SYM(table, hgCtxGetDevice, 2000, , 0);
    LOAD_SYM(table, hgCtxSynchronize, 2000, , 0);
    LOAD_SYM(table, hgDeviceGet, 2000, , 0);
    LOAD_SYM(table, hgDeviceGetAttribute, 2000, , 0);
    LOAD_SYM(table, hgPointerSetAttribute, 6000, , 0);
    LOAD_SYM(table, hgPointerGetAttribute, 4000, , 0);
    LOAD_SYM(table, hgModuleGetGlobal, 3020, _v2, 0);
    LOAD_SYM(table, hgGetErrorString, 6000, , 0);
    LOAD_SYM(table, hgGetErrorName, 6000, , 0);
    LOAD_SYM(table, hgCtxSetCurrent, 4000, , 0);
    LOAD_SYM(table, hgDevicePrimaryCtxRetain, 7000, , 0);
    LOAD_SYM(table, hgCtxGetCurrent, 4000, , 0);
    LOAD_SYM(table, hgCtxGetFlags, 7000, , 0);
    LOAD_SYM(table, hgCtxSetFlags, 12010, , 1);
    LOAD_SYM(table, hgFlushGPUDirectRDMAWrites, 11030, , 1);
    LOAD_SYM(table, hgMemGetHandleForAddressRange, 11070, , 1);  // DMA-BUF support
    LOAD_SYM(table, hgMemCreate, 10020, , 1);
    LOAD_SYM(table, hgMemMap, 10020, , 1);
    LOAD_SYM(table, hgMemAddressReserve, 10020, , 1);
    LOAD_SYM(table, hgMemAddressFree, 10020, , 1);
    LOAD_SYM(table, hgMemGetAllocationGranularity, 10020, , 1);
    LOAD_SYM(table, hgMemGetAllocationPropertiesFromHandle, 10020, , 1);
    LOAD_SYM(table, hgMemImportFromShareableHandle, 10020, , 1);
    LOAD_SYM(table, hgMemExportToShareableHandle, 10020, , 1);
    LOAD_SYM(table, hgMemRelease, 10020, , 1);
    LOAD_SYM(table, hgMemSetAccess, 10020, , 1);
    LOAD_SYM(table, hgMemGetAccess, 10020, , 1);
    LOAD_SYM(table, hgMemUnmap, 10020, , 1);
    LOAD_SYM(table, hgMulticastCreate, 12010, , 1);
    LOAD_SYM(table, hgMulticastAddDevice, 12010, , 1);
    LOAD_SYM(table, hgMulticastBindMem, 12010, , 1);
    LOAD_SYM(table, hgMulticastUnbind, 12010, , 1);
    LOAD_SYM(table, hgMulticastGetGranularity, 12010, , 1);
    LOAD_SYM(table, hgStreamWriteValue64, 11070, _v2, 1);
    LOAD_SYM(table, hgStreamWaitValue64, 11070, _v2, 1);
    LOAD_SYM(table, hgMemRetainAllocationHandle, 11000, , 1);
    LOAD_SYM(table, hgLibraryGetGlobal, 12000, , 1);
    LOAD_SYM(table, hgGetExportTable, 3000, , 1);
    LOAD_SYM(table, hgLogicalEndpointIdReserve, 13030, , 1);
    LOAD_SYM(table, hgLogicalEndpointIdRelease, 13030, , 1);
    LOAD_SYM(table, hgLogicalEndpointCreate, 13030, , 1);
    LOAD_SYM(table, hgLogicalEndpointAddDevice, 13030, , 1);
    LOAD_SYM(table, hgLogicalEndpointDestroy, 13030, , 1);
    LOAD_SYM(table, hgLogicalEndpointBindAddr, 13030, , 1);
    LOAD_SYM(table, hgLogicalEndpointBindMem, 13030, , 1);
    LOAD_SYM(table, hgLogicalEndpointUnbind, 13030, , 1);
    LOAD_SYM(table, hgLogicalEndpointExport, 13030, , 1);
    LOAD_SYM(table, hgLogicalEndpointImport, 13030, , 1);
    LOAD_SYM(table, hgLogicalEndpointQuery, 13030, , 1);
    LOAD_SYM(table, hgLogicalEndpointGetLimits, 13030, , 1);
    return NVSHMEMI_SUCCESS;
}

int nvshmemi_hggc_library_init(struct nvshmemi_hggc_fn_table *table) {
    hggcError_t hggc_err;

    if (hggcState == hggcInitialized) return NVSHMEMI_SUCCESS;
    if (hggcState == hggcError) return NVSHMEMI_SYSTEM_ERROR;

    /*
     * Load HGGC driver library
     */
    char path[1024];
    if (!nvshmemi_options.HGGC_PATH_provided)
        snprintf(path, 1024, "%s", "libhggc.so");
    else
        snprintf(path, 1024, "%s/%s", nvshmemi_options.HGGC_PATH, "libhggc.so");

    hggcLib = dlopen(path, RTLD_LAZY);
    if (hggcLib == NULL) {
        WARN("Failed to find HGGC library in %s (NVSHMEM_HGGC_PATH=%s)", path,
             nvshmemi_options.HGGC_PATH);
        goto error;
    }

    /*
     * Load initial HGGC functions
     */

    table->pfn_hgInit = (PFN_hgInit_v2000)dlsym(hggcLib, "hgInit");
    if (table->pfn_hgInit == NULL) {
        WARN("Failed to load HGGC missing symbol hgInit");
        goto error;
    }

    hggc_err = hggcDriverGetVersion(&hggcDriverVersion);
    if (hggc_err != 0) {
        WARN("hggcDriverGetVersion failed with %d", hggc_err);
        goto error;
    }
    INFO(NVSHMEM_INIT, "hggcDriverVersion %d", hggcDriverVersion);

    table->pfn_hgGetProcAddress = (PFN_hgGetProcAddress_v11030)dlsym(hggcLib, "hgGetProcAddress");

    /*
     * Required to initialize the HGGC Driver.
     * Multiple calls of hgInit() will return immediately
     * without making any relevant change
     */
    table->pfn_hgInit(0);

    if (hggcPfnFuncLoader(table)) {
        WARN("HGGC some PFN functions not found in the library");
        goto error;
    }

    hggcState = hggcInitialized;
    return NVSHMEMI_SUCCESS;

error:
    hggcState = hggcError;
    return NVSHMEMI_SYSTEM_ERROR;
}
