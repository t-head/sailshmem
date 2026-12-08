/*
 * Copyright (c) 2022, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef NVSHMEM_HGGCWRAP_H
#define NVSHMEM_HGGCWRAP_H

#include <hggc.h>
#include <hggc_runtime.h>
#include <string.h>

#ifndef __FILENAME__
#define NVSHMEM_MARKER "/nvshmem/"
#define __FILENAME__ (strstr(__FILE__, NVSHMEM_MARKER) ? strstr(__FILE__, NVSHMEM_MARKER) + strlen(NVSHMEM_MARKER) : __FILE__)
#endif

#if HGGCRT_VERSION < 12040
#define HG_DEVICE_ATTRIBUTE_HANDLE_TYPE_FABRIC_SUPPORTED 128
#define HG_MEM_HANDLE_TYPE_FABRIC (HGmemAllocationHandleType)0x8
#define HG_CTX_SYNC_MEMOPS 0x80
#endif

#if HGGCRT_VERSION < 12020
#define HG_MEM_LOCATION_TYPE_HOST_NUMA (HGmemLocationType)0x3
#define HG_DEVICE_ATTRIBUTE_HOST_NUMA_ID (HGdevice_attribute)134
#endif

#if HGGCRT_VERSION < 11020
#define HG_MEM_HANDLE_TYPE_NONE (HGmemAllocationHandleType)0x0
#define HG_MEM_HANDLE_TYPE_POSIX_FILE_DESCRIPTOR (HGmemAllocationHandleType)0x1
#endif

#if HGGCRT_VERSION < 12080
#define HG_MEM_RANGE_FLAG_DMA_BUF_MAPPING_TYPE_PCIE 0x1
#endif

#if HGGCRT_VERSION < 11070
#define HG_DEVICE_ATTRIBUTE_DMA_BUF_SUPPORTED 124
typedef enum HGmemRangeHandleType_enum {
    HG_MEM_RANGE_HANDLE_TYPE_DMA_BUF_FD = 0x1,
    HG_MEM_RANGE_HANDLE_TYPE_MAX = 0x7FFFFFFF
} HGmemRangeHandleType;
typedef HGresult(HGGCAPI *PFN_hgMemGetHandleForAddressRange_v11070)(void *handle, HGdeviceptr dptr,
                                                                    size_t size,
                                                                    HGmemRangeHandleType handleType,
                                                                    unsigned long long flags);
#endif

#if HGGCRT_VERSION < 12000
typedef void *HGlibrary;
typedef HGresult(HGGCAPI *PFN_hgLibraryGetGlobal_v12000)(HGdeviceptr *dptr, size_t *bytes,
                                                         HGlibrary library, const char *name);
#endif

#if HGGCRT_VERSION < 12010
#define HG_DEVICE_ATTRIBUTE_MULTICAST_SUPPORTED 132
typedef enum HGmulticastGranularity_flags_enum {
    HG_MULTICAST_GRANULARITY_MINIMUM = 0x0,
    HG_MULTICAST_GRANULARITY_RECOMMENDED = 0x1
} HGmulticastGranularity_flags;
typedef struct HGmulticastObjectProp_st {
    unsigned int numDevices;
    size_t size;
    unsigned long long handleTypes;
    unsigned long long flags;
} HGmulticastObjectProp_v1;
typedef HGmulticastObjectProp_v1 HGmulticastObjectProp;
typedef HGresult(HGGCAPI *PFN_hgMulticastCreate_v12010)(HGmemGenericAllocationHandle *mcHandle,
                                                        const HGmulticastObjectProp *prop);
typedef HGresult(HGGCAPI *PFN_hgMulticastBindMem_v12010)(HGmemGenericAllocationHandle mcHandle,
                                                         size_t mcOffset,
                                                         HGmemGenericAllocationHandle memHandle,
                                                         size_t memOffset, size_t size,
                                                         unsigned long long flags);
typedef HGresult(HGGCAPI *PFN_hgMulticastAddDevice_v12010)(HGmemGenericAllocationHandle mcHandle,
                                                           HGdevice dev);
typedef HGresult(HGGCAPI *PFN_hgMulticastUnbind_v12010)(HGmemGenericAllocationHandle mcHandle,
                                                        HGdevice dev, size_t mcOffset, size_t size);
typedef HGresult(HGGCAPI *PFN_hgMulticastGetGranularity_v12010)(
    size_t *granularity, const HGmulticastObjectProp *prop, HGmulticastGranularity_flags option);
#endif

#if HGGCRT_VERSION < 13030

/** An ID that represents a logical endpoint */
typedef uint32_t HGlogicalEndpointId;

/** Logical endpoint type */
typedef enum HGlogicalEndpointType_enum {
    HG_LOGICAL_ENDPOINT_TYPE_INVALID,
    HG_LOGICAL_ENDPOINT_TYPE_UNICAST,
    HG_LOGICAL_ENDPOINT_TYPE_MULTICAST
} HGlogicalEndpointType;

/** IPC handle types that can be requested/queried for a given logical endpoint */
typedef enum HGlogicalEndpointIpcHandleType_enum {
    HG_LOGICAL_ENDPOINT_IPC_HANDLE_TYPE_NONE,
    HG_LOGICAL_ENDPOINT_IPC_HANDLE_TYPE_FABRIC
} HGlogicalEndpointIpcHandleType;

/** Fabric handle for a logical endpoint */
typedef struct HGlogicalEndpointFabricHandle_st {
    unsigned char data[HG_IPC_HANDLE_SIZE];
} HGlogicalEndpointFabricHandle;

/** Properties of a logical endpoint */
typedef struct HGlogicalEndpointProp_struct {
    HGlogicalEndpointType type;
    union {
        struct {
            HGdevice device;
        } unicast;
        struct {
            unsigned int numDevices;
        } multicast;
    };
    unsigned long long size;
    HGlogicalEndpointIpcHandleType ipcHandleTypes;
    unsigned int flags;  // Must be zero
} HGlogicalEndpointProp;

#define HG_DEVICE_ATTRIBUTE_LOGICAL_ENDPOINT_UNICAST_SUPPORTED (HGdevice_attribute)153
#define HG_DEVICE_ATTRIBUTE_LOGICAL_ENDPOINT_MULTICAST_SUPPORTED (HGdevice_attribute)154
#endif

typedef HGresult(HGGCAPI *PFN_hgLogicalEndpointIdReserve_v13030)(HGlogicalEndpointId *leId,
                                                                 hguint32_t count);
typedef HGresult(HGGCAPI *PFN_hgLogicalEndpointIdRelease_v13030)(HGlogicalEndpointId leId,
                                                                 hguint32_t count);
typedef HGresult(HGGCAPI *PFN_hgLogicalEndpointCreate_v13030)(HGlogicalEndpointId leId,
                                                              const HGlogicalEndpointProp *prop);
typedef HGresult(HGGCAPI *PFN_hgLogicalEndpointAddDevice_v13030)(HGlogicalEndpointId leId,
                                                                 HGdevice dev);
typedef HGresult(HGGCAPI *PFN_hgLogicalEndpointDestroy_v13030)(HGlogicalEndpointId leId);
typedef HGresult(HGGCAPI *PFN_hgLogicalEndpointBindAddr_v13030)(HGlogicalEndpointId leId,
                                                                HGdevice dev, hguint64_t offset,
                                                                void *ptr, hguint64_t size,
                                                                unsigned long long flags);
typedef HGresult(HGGCAPI *PFN_hgLogicalEndpointBindMem_v13030)(HGlogicalEndpointId leId,
                                                            HGdevice dev, hguint64_t offset,
                                                            HGmemGenericAllocationHandle memHandle,
                                                            hguint64_t memOffset, hguint64_t size,
                                                            unsigned long long flags);
typedef HGresult(HGGCAPI *PFN_hgLogicalEndpointUnbind_v13030)(HGlogicalEndpointId leId,
                                                              HGdevice dev, hguint64_t offset,
                                                              hguint64_t size);
typedef HGresult(HGGCAPI *PFN_hgLogicalEndpointExport_v13030)(void *handle,
                                                            const HGlogicalEndpointId leId,
                                                            HGlogicalEndpointIpcHandleType handleType);
typedef HGresult(HGGCAPI *PFN_hgLogicalEndpointImport_v13030)(HGlogicalEndpointId leId,
                                                            const void *handle,
                                                            HGlogicalEndpointIpcHandleType handleType);
typedef HGresult(HGGCAPI *PFN_hgLogicalEndpointQuery_v13030)(HGlogicalEndpointId leId, hguint32_t count,
                                                             int *queryStatus);
typedef HGresult(HGGCAPI *PFN_hgLogicalEndpointGetLimits_v13030)(hguint64_t *bindAlignment,
                                                                 hguint64_t *maxSize,
                                                                 const HGlogicalEndpointProp *prop);

#if HGGCRT_VERSION >= 11030
#include <hggcTypedefs.h>
#else
typedef enum HGflushGPUDirectRDMAWritesTarget_enum {
    HG_FLUSH_GPU_DIRECT_RDMA_WRITES_TARGET_HGRRENT_CTX = 0
} HGflushGPUDirectRDMAWritesTarget;
typedef enum HGflushGPUDirectRDMAWritesScope_enum {
    HG_FLUSH_GPU_DIRECT_RDMA_WRITES_TO_OWNER = 100,
    HG_FLUSH_GPU_DIRECT_RDMA_WRITES_TO_ALL_DEVICES = 200
} HGflushGPUDirectRDMAWritesScope;

#define HG_DEVICE_ATTRIBUTE_GPU_DIRECT_RDMA_FLUSH_WRITES_OPTIONS 117
#define HG_DEVICE_ATTRIBUTE_GPU_DIRECT_RDMA_WRITES_ORDERING 118
#define HG_FLUSH_GPU_DIRECT_RDMA_WRITES_OPTION_HOST (1 << 0)
typedef HGresult(HGGCAPI *PFN_hgInit_v2000)(unsigned int Flags);
typedef HGresult(HGGCAPI *PFN_hgGetProcAddress_v11030)(const char *symbol, void **pfn,
                                                       int driverVersion, hguint64_t flags);
typedef HGresult(HGGCAPI *PFN_hgDeviceGetAttribute_v2000)(int *pi, HGdevice_attribute attrib,
                                                          HGdevice dev);
typedef HGresult(HGGCAPI *PFN_hgPointerGetAttribute_v4000)(void *data,
                                                           HGpointer_attribute attribute,
                                                           HGdeviceptr ptr);
typedef HGresult(HGGCAPI *PFN_hgPointerSetAttribute_v6000)(const void *value,
                                                           HGpointer_attribute attribute,
                                                           HGdeviceptr ptr);
typedef HGresult(HGGCAPI *PFN_hgGetErrorString_v6000)(HGresult error, const char **pStr);
typedef HGresult(HGGCAPI *PFN_hgGetErrorName_v6000)(HGresult error, const char **pStr);
typedef HGresult(HGGCAPI *PFN_hgDeviceGet_v2000)(HGdevice *device, int ordinal);
typedef HGresult(HGGCAPI *PFN_hgCtxSetCurrent_v4000)(HGcontext ctx);
typedef HGresult(HGGCAPI *PFN_hgCtxGetDevice_v2000)(HGdevice *device);
typedef HGresult(HGGCAPI *PFN_hgCtxGetCurrent_v4000)(HGcontext *pctx);
typedef HGresult(HGGCAPI *PFN_hgCtxGetFlags_v7000)(unsigned int *flags);
typedef HGresult(HGGCAPI *PFN_hgCtxSetFlags_v12010)(int flags);
typedef HGresult(HGGCAPI *PFN_hgDevicePrimaryCtxRetain_v7000)(HGcontext *pctx, HGdevice dev);
typedef HGresult(HGGCAPI *PFN_hgCtxSynchronize_v2000)();
typedef HGresult(HGGCAPI *PFN_hgFlushGPUDirectRDMAWrites_v11030)(
    HGflushGPUDirectRDMAWritesTarget target, HGflushGPUDirectRDMAWritesScope scope);
typedef HGresult(HGGCAPI *PFN_hgModuleGetGlobal_v3020)(HGdeviceptr *dptr, size_t *bytes,
                                                       HGmodule hmod, const char *name);
typedef HGresult(HGGCAPI *PFN_hgMemCreate_v10020)(HGmemGenericAllocationHandle *handle, size_t size,
                                                  const HGmemAllocationProp *prop,
                                                  unsigned long long flags);
typedef HGresult(HGGCAPI *PFN_hgMemGetAllocationGranularity_v10020)(
    size_t *granularity, const HGmemAllocationProp *prop, HGmemAllocationGranularity_flags option);
typedef HGresult(HGGCAPI *PFN_hgMemGetAllocationPropertiesFromHandle_v10020)(
    size_t *granularity, const HGmemAllocationProp *prop, HGmemGenericAllocationHandle handle);

typedef HGresult(HGGCAPI *PFN_hgMemAddressReserve_v10020)(HGdeviceptr *ptr, size_t size,
                                                          size_t alignment, HGdeviceptr addr,
                                                          unsigned long long flags);
typedef HGresult(HGGCAPI *PFN_hgMemAddressFree_v10020)(HGdeviceptr ptr, size_t size);
typedef HGresult(HGGCAPI *PFN_hgMemExportToShareableHandle_v10020)(
    void *shareableHandle, HGmemGenericAllocationHandle handle,
    HGmemAllocationHandleType handleType, unsigned long long flags);
typedef HGresult(HGGCAPI *PFN_hgMemImportFromShareableHandle_v10020)(
    HGmemGenericAllocationHandle *handle, void *osHandle, HGmemAllocationHandleType shHandleType);
typedef HGresult(HGGCAPI *PFN_hgMemMap_v10020)(HGdeviceptr ptr, size_t size, size_t offset,
                                               HGmemGenericAllocationHandle handle,
                                               unsigned long long flags);
typedef HGresult(HGGCAPI *PFN_hgMemRelease_v10020)(HGmemGenericAllocationHandle handle);
typedef HGresult(HGGCAPI *PFN_hgMemSetAccess_v10020)(HGdeviceptr ptr, size_t size,
                                                     const HGmemAccessDesc *desc, size_t count);
typedef HGresult(HGGCAPI *PFN_hgMemUnmap_v10020)(HGdeviceptr ptr, size_t size);
typedef HGresult(HGGCAPI *PFN_hgMemGetAccess_v10020)(unsigned long long *flags,
                                                     const HGmemLocation *location,
                                                     HGdeviceptr ptr);
typedef HGresult(HGGCAPI *PFN_hgStreamWriteValue64_v11070)(HGstream stream, HGdeviceptr addr,
                                                           hguint64_t value, unsigned int flags);
typedef HGresult(HGGCAPI *PFN_hgStreamWaitValue64_v11070)(HGstream stream, HGdeviceptr addr,
                                                          hguint64_t value, unsigned int flags);
typedef HGresult(HGGCAPI *PFN_hgMemRetainAllocationHandle_v11000)(
    HGmemGenericAllocationHandle *handle, void *addr);

typedef HGresult(HGGCAPI *PFN_hgGetExportTable_v3000)(const void **ppExportTable, const HGuuid *pExportTableId);
#endif

#define DEFINE_SYM(symbol, version) PFN_##symbol##_v##version pfn_##symbol;
struct nvshmemi_hggc_fn_table {
    DEFINE_SYM(hgCtxGetDevice, 2000)
    DEFINE_SYM(hgCtxSynchronize, 2000)
    DEFINE_SYM(hgDeviceGet, 2000)
    DEFINE_SYM(hgDeviceGetAttribute, 2000)
    DEFINE_SYM(hgPointerGetAttribute, 4000)
    DEFINE_SYM(hgPointerSetAttribute, 6000)
    DEFINE_SYM(hgModuleGetGlobal, 3020)
    DEFINE_SYM(hgGetErrorString, 6000)
    DEFINE_SYM(hgGetErrorName, 6000)
    DEFINE_SYM(hgCtxSetCurrent, 4000)
    DEFINE_SYM(hgDevicePrimaryCtxRetain, 7000)
    DEFINE_SYM(hgCtxGetCurrent, 4000)
    DEFINE_SYM(hgCtxGetFlags, 7000)
    DEFINE_SYM(hgCtxSetFlags, 12010)
    DEFINE_SYM(hgFlushGPUDirectRDMAWrites, 11030)     // DMA-BUF support
    DEFINE_SYM(hgMemGetHandleForAddressRange, 11070)  // DMA-BUF support
    DEFINE_SYM(hgMemCreate, 10020)
    DEFINE_SYM(hgMemAddressReserve, 10020)
    DEFINE_SYM(hgMemAddressFree, 10020)
    DEFINE_SYM(hgMemMap, 10020)
    DEFINE_SYM(hgMemGetAllocationGranularity, 10020)
    DEFINE_SYM(hgMemGetAllocationPropertiesFromHandle, 10020)
    DEFINE_SYM(hgMemImportFromShareableHandle, 10020)
    DEFINE_SYM(hgMemExportToShareableHandle, 10020)
    DEFINE_SYM(hgMemRelease, 10020)
    DEFINE_SYM(hgMemSetAccess, 10020)
    DEFINE_SYM(hgMemGetAccess, 10020)
    DEFINE_SYM(hgMemUnmap, 10020)
    DEFINE_SYM(hgMulticastCreate, 12010)
    DEFINE_SYM(hgMulticastAddDevice, 12010)
    DEFINE_SYM(hgMulticastBindMem, 12010)
    DEFINE_SYM(hgMulticastUnbind, 12010)
    DEFINE_SYM(hgMulticastGetGranularity, 12010)
    DEFINE_SYM(hgStreamWriteValue64, 11070)
    DEFINE_SYM(hgStreamWaitValue64, 11070)
    DEFINE_SYM(hgMemRetainAllocationHandle, 11000)
    DEFINE_SYM(hgLibraryGetGlobal, 12000)
    DEFINE_SYM(hgGetExportTable, 3000)
    /* HGGC Driver functions loaded with dlsym() */
    DEFINE_SYM(hgInit, 2000)
    DEFINE_SYM(hgGetProcAddress, 11030)
    DEFINE_SYM(hgLogicalEndpointIdReserve, 13030)
    DEFINE_SYM(hgLogicalEndpointIdRelease, 13030)
    DEFINE_SYM(hgLogicalEndpointCreate, 13030)
    DEFINE_SYM(hgLogicalEndpointAddDevice, 13030)
    DEFINE_SYM(hgLogicalEndpointDestroy, 13030)
    DEFINE_SYM(hgLogicalEndpointBindAddr, 13030)
    DEFINE_SYM(hgLogicalEndpointBindMem, 13030)
    DEFINE_SYM(hgLogicalEndpointUnbind, 13030)
    DEFINE_SYM(hgLogicalEndpointExport, 13030)
    DEFINE_SYM(hgLogicalEndpointImport, 13030)
    DEFINE_SYM(hgLogicalEndpointQuery, 13030)
    DEFINE_SYM(hgLogicalEndpointGetLimits, 13030)
};
#undef DEFINE_SYM

#define HGPFN(table, symbol) table->pfn_##symbol

static inline void nvshmemi_hg_get_error_info(struct nvshmemi_hggc_fn_table *table, int err_code,
                                              const char **err_name, const char **err_desc) {
    HGresult err = static_cast<HGresult>(err_code);
    if (err_name) *err_name = "UNKNOWN";
    if (err_desc) *err_desc = "Unknown";
    if (table) {
        if (table->pfn_hgGetErrorName && err_name) {
            (void)table->pfn_hgGetErrorName(err, err_name);
        }
        if (table->pfn_hgGetErrorString && err_desc) {
            (void)table->pfn_hgGetErrorString(err, err_desc);
        }
    }
}

#define NVSHMEMI_HG_ERROR_LOG(table, status)                                \
    do {                                                                    \
        const char *hg_err_name = "UNKNOWN";                                \
        const char *hg_err_desc = "Unknown";                                \
        nvshmemi_hg_get_error_info(table, status, &hg_err_name, &hg_err_desc); \
        fprintf(stderr, "Status = %s. Description = %s", hg_err_name, hg_err_desc); \
    } while (false)

#define NVSHMEMI_HG_NE_ERROR_JMP(table, status, expected, err, label, ...) \
    do {                                                                   \
        if ((status) != (expected)) {                                      \
            fprintf(stderr, "%s:%d: ", __FILENAME__, __LINE__);                \
            fprintf(stderr, __VA_ARGS__);                                  \
            fprintf(stderr, " ");                                          \
            NVSHMEMI_HG_ERROR_LOG(table, status);                          \
            fprintf(stderr, "\n");                                         \
            status = err;                                                  \
            goto label;                                                    \
        }                                                                  \
    } while (false)

#define NVSHMEMI_HG_NZ_ERROR_JMP(table, status, err, label, ...)        \
    do {                                                                \
        if ((status) != HGGC_SUCCESS) {                                 \
            fprintf(stderr, "%s:%d: ", __FILENAME__, __LINE__);             \
            fprintf(stderr, __VA_ARGS__);                               \
            fprintf(stderr, " ");                                       \
            NVSHMEMI_HG_ERROR_LOG(table, status);                       \
            fprintf(stderr, "\n");                                      \
            status = err;                                               \
            goto label;                                                 \
        }                                                               \
    } while (false)

#define NVSHMEMI_HG_NZ_EXIT(table, status, ...)                          \
    do {                                                                \
        if ((status) != HGGC_SUCCESS) {                                 \
            fprintf(stderr, "%s:%d: ", __FILENAME__, __LINE__);             \
            fprintf(stderr, __VA_ARGS__);                               \
            fprintf(stderr, " ");                                       \
            NVSHMEMI_HG_ERROR_LOG(table, status);                       \
            fprintf(stderr, "\n");                                      \
            exit(-1);                                                   \
        }                                                               \
    } while (false)

// Check HGGC PFN driver calls
#define HGCHECKNORETURN(table, cmd)                          \
    do {                                                     \
        HGresult err = table->pfn_##cmd;                     \
        if (err != HGGC_SUCCESS) {                           \
            const char *err_name = "UNKNOWN";                \
            const char *err_desc = "Unknown";                \
            nvshmemi_hg_get_error_info(table, err, &err_name, &err_desc); \
            fprintf(stderr, "Hggc failure. Status = %s. Description = %s", \
                    err_name, err_desc);                     \
        }                                                    \
        assert(err == HGGC_SUCCESS);                         \
    } while (false)

#define HGASSERTAPIAVAILABLE(table, cmd) \
    do {                                 \
        if (table->pfn_##cmd == NULL) {  \
            assert(false);               \
        }                                \
    } while (false)

// Check HGGC PFN driver calls
#define HGCHECK(table, cmd)                                                         \
    do {                                                                            \
        HGresult err = table->pfn_##cmd;                                            \
        if (err != HGGC_SUCCESS) {                                                  \
            const char *err_name = "UNKNOWN";                                       \
            const char *err_desc = "Unknown";                                       \
            nvshmemi_hg_get_error_info(table, err, &err_name, &err_desc);           \
            fprintf(stderr, "%s:%d Hggc failure. Status = %s. Description = %s",   \
                    __FILENAME__, __LINE__, err_name, err_desc);                        \
            return NVSHMEMX_ERROR_INTERNAL;                                         \
        }                                                                           \
    } while (false)

#define HGCHECKGOTO(table, cmd, res, label)                                         \
    do {                                                                            \
        HGresult err = table->pfn_##cmd;                                            \
        if (err != HGGC_SUCCESS) {                                                  \
            const char *err_name = "UNKNOWN";                                       \
            const char *err_desc = "Unknown";                                       \
            nvshmemi_hg_get_error_info(table, err, &err_name, &err_desc);           \
            fprintf(stderr, "%s:%d Hggc failure. Status = %s. Description = %s",   \
                    __FILENAME__, __LINE__, err_name, err_desc);                        \
            res = NVSHMEMX_ERROR_INTERNAL;                                          \
            goto label;                                                             \
        }                                                                           \
    } while (false)

// Report failure but clear error and continue
#define HGCHECKIGNORE(table, cmd)                                                   \
    do {                                                                            \
        HGresult err = table->pfn_##cmd;                                            \
        if (err != HGGC_SUCCESS) {                                                  \
            const char *err_name = "UNKNOWN";                                       \
            const char *err_desc = "Unknown";                                       \
            nvshmemi_hg_get_error_info(table, err, &err_name, &err_desc);           \
            fprintf(stderr, "%s:%d Hggc failure. Status = %s. Description = %s",   \
                    __FILENAME__, __LINE__, err_name, err_desc);                        \
        }                                                                           \
    } while (false)

// Report failure but clear error and continue
#define HGCHECKIGNORE_NO_PRINT(table, cmd)                   \
    do {                                                     \
        HGresult err = table->pfn_##cmd;                     \
        if (err != HGGC_SUCCESS) {                           \
            const char *err_name = "UNKNOWN";                \
            const char *err_desc = "Unknown";                \
            nvshmemi_hg_get_error_info(table, err, &err_name, &err_desc); \
        }                                                    \
    } while (false)

#define HGCHECKTHREAD(table, cmd, args)                                             \
    do {                                                                            \
        HGresult err = table->pfn_##cmd;                                            \
        if (err != HGGC_SUCCESS) {                                                  \
            const char *err_name = "UNKNOWN";                                       \
            const char *err_desc = "Unknown";                                       \
            nvshmemi_hg_get_error_info(table, err, &err_name, &err_desc);           \
            fprintf(stderr, "%s:%d -> %s (%s) [Async thread]", __FILENAME__, __LINE__,  \
                    err_name, err_desc);                                            \
            args->ret = NVSHMEMX_ERROR_INTERNAL;                                    \
            return args;                                                            \
        }                                                                           \
    } while (0)

#endif
