/*
 * Copyright (c) 2018-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef UTILS
#define UTILS

#include <hggc.h>
#include <hggc_runtime.h>
#include <hgml.h>
#include <libgen.h>
#include <stdio.h>
#include <stdint.h>
#include <cassert>
#include <cstring>
#include <string.h>
#include <errno.h>
#include <sys/types.h>
#include <unistd.h>
#include <stdbool.h>
#include <stddef.h>
#include <sstream>
#include <vector>
#include <inttypes.h>
#include <assert.h>
#include <dlfcn.h>
#include "test-simple-pmi/test_pmi_internal.h"
#ifdef NVSHMEMTEST_MPI_SUPPORT
#include "mpi.h"
#endif
#ifdef NVSHMEMTEST_SHMEM_SUPPORT
#include "shmem.h"
#include "shmemx.h"
#endif
#include "nvshmem.h"
#include "nvshmemx.h"
#include "device_host/nvshmem_common.cuh"
#include "hggc_fp16.h"
#include "hggc_bf16.h"

#define NVSHMEMI_TEST_STRINGIFY(x) #x

#define NVSHPRI_half "%f"
#define NVSHPRI_bfloat16 "%f"
#define NVSHPRI_float "%0.2f"
#define NVSHPRI_double "%0.2f"
#define NVSHPRI_char "%hhd"
#define NVSHPRI_schar "%hhd"
#define NVSHPRI_short "%hd"
#define NVSHPRI_int "%d"
#define NVSHPRI_long "%ld"
#define NVSHPRI_longlong "%lld"
#define NVSHPRI_uchar "%hhu"
#define NVSHPRI_ushort "%hu"
#define NVSHPRI_uint "%u"
#define NVSHPRI_ulong "%lu"
#define NVSHPRI_ulonglong "%llu"
#define NVSHPRI_int8 "%" PRIi8
#define NVSHPRI_int16 "%" PRIi16
#define NVSHPRI_int32 "%" PRIi32
#define NVSHPRI_int64 "%" PRIi64
#define NVSHPRI_uint8 "%" PRIu8
#define NVSHPRI_uint16 "%" PRIu16
#define NVSHPRI_uint32 "%" PRIu32
#define NVSHPRI_uint64 "%" PRIu64
#define NVSHPRI_size "%zu"
#define NVSHPRI_ptrdiff "%zu"
#define NVSHPRI_bool "%s"
#define NVSHPRI_string "\"%s\""

#define MEM_TYPE_AUTO 0
#define MEM_TYPE_POSIX_FD 1
#define MEM_TYPE_FABRIC 2

#define MEM_GRANULARITY 536870912  // 512MB

#define SMEM_SIZE_DISABLE 0
#if defined(NVSHMEM_HOSTLIB_ONLY)
#define SMEM_SIZE_RECOMMENDED ((size_t)0)
#define SMEM_SIZE_MINIMUM ((size_t)0)
#define SMEM_SIZE_BARRIERS_ONLY ((size_t)0)
#else
#define SMEM_SIZE_RECOMMENDED ((size_t)nvshmemx_ask_smem(NVSHMEMX_SMEM_RECOMMENDED))
#define SMEM_SIZE_MINIMUM ((size_t)nvshmemx_ask_smem(NVSHMEMX_SMEM_MINIMUM))
#define SMEM_SIZE_BARRIERS_ONLY ((size_t)nvshmemx_ask_smem(NVSHMEMX_SMEM_BARRIERS_ONLY))
#endif

#ifdef __HGGCCC__
#if HGGC_VERSION < 12020
static __device__ bool printed_error = false;
#define HG_MEM_LOCATION_TYPE_HOST_NUMA (HGmemLocationType)0x3
#define HG_DEVICE_ATTRIBUTE_HOST_NUMA_ID (HGdevice_attribute)134
#endif

#if HGGCRT_VERSION < 12040
#define HG_DEVICE_ATTRIBUTE_HANDLE_TYPE_FABRIC_SUPPORTED (HGdevice_attribute)128
#define HG_MEM_HANDLE_TYPE_FABRIC (HGmemAllocationHandleType)0x8
#define HG_CTX_SYNC_MEMOPS 0x80
#endif

enum NVSHMEM_CUBIN_LIBRARY_T {
    NVSHMEM_CUBIN_NONE = 0,
    NVSHMEM_CUBIN_BC = 1,
    NVSHMEM_CUBIN_LTOIR = 2
};

enum NVSHMEM_THREADGROUP_SCOPE_T {
    NVSHMEM_THREAD = 0,
    NVSHMEM_WARP,
    NVSHMEM_WARPGROUP,
    NVSHMEM_BLOCK,
    NVSHMEM_ALL_SCOPES
};

struct threadgroup_scope_t {
    NVSHMEM_THREADGROUP_SCOPE_T type;
    std::string name;
};
extern threadgroup_scope_t threadgroup_scope;

template <typename T>
static __device__ T assign(const unsigned long val) {
    return val;
}
template <>
__device__ half assign<half>(const unsigned long val) {
    return __ull2half_rn(val);
}

template <>
__device__ __ppu_bfloat16 assign<__ppu_bfloat16>(const unsigned long val) {
#if HGGC_VERSION < 12020
    if (!printed_error) {
        printf("Tests built before hggc version 12.2 cannot support __ppu_bfloat16.\n");
        printf("Errors expected.\n");
        printed_error = true;
    }

#if defined(SAILSHMEM_HAS_SDK_HEADER_REFACTOR)
    return __hg_double2bfloat16((double)val);
#else
    return __double2bfloat16((double)val);
#endif
#else
#if defined(SAILSHMEM_HAS_SDK_HEADER_REFACTOR)
    return __hg_ull2bfloat16_rn(val);
#else
    return __ull2bfloat16_rn(val);
#endif
#endif
}
#endif

#define NVSHMEMTEST_ERRSTR_FORMAT_1(TYPENAME, SC)                          \
    "error: found = " NVSHPRI_##TYPENAME " expected = " NVSHPRI_##TYPENAME \
        ", index = %zu, nelems = %zu type = " #TYPENAME ", scope = " #SC ", team = %d\n"

#define NVSHMEMTEST_ERRSTR_FORMAT_2(TYPENAME, OP, SC)                                  \
    "error: found = " NVSHPRI_##TYPENAME " expected = " NVSHPRI_##TYPENAME             \
        ", index = %zu, nelems = %zu type = " #TYPENAME ", op = " #OP ", scope = " #SC \
        ", team = %d\n"

template <typename TYPE>
static __device__ auto to_printable(TYPE val) {
    return val;
}
static __device__ float to_printable(half val) { return __half2float(val); }
static __device__ float to_printable(__ppu_bfloat16 val) {
#if defined(SAILSHMEM_HAS_SDK_HEADER_REFACTOR)
    return __hg_bfloat162float(val);
#else
    return __bfloat162float(val);
#endif
}

void init_test_case_kernel(HGfunction *kernel, const char *kernel_name);

#undef HGGC_CHECK
#define HGGC_CHECK(stmt)                                                          \
    do {                                                                          \
        hggcError_t result = (stmt);                                              \
        if (hggcSuccess != result) {                                              \
            fprintf(stderr, "[%s:%d] hggc failed with %s \n", __FILE__, __LINE__, \
                    hggcGetErrorString(result));                                  \
            exit(-1);                                                             \
        }                                                                         \
        assert(hggcSuccess == result);                                            \
    } while (0)

#undef HG_CHECK
#define HG_CHECK(stmt)                                                                  \
    do {                                                                                \
        HGresult result = (stmt);                                                       \
        const char *str;                                                                \
        if (HGGC_SUCCESS != result) {                                                   \
            HGresult ret = hgGetErrorString(result, &str);                              \
            if (ret == HGGC_ERROR_INVALID_VALUE) str = "Unknown error";                 \
            fprintf(stderr, "[%s:%d] hggc failed with %s \n", __FILE__, __LINE__, str); \
            exit(-1);                                                                   \
        }                                                                               \
        assert(HGGC_SUCCESS == result);                                                 \
    } while (0)

#define ERROR_EXIT(...)                                                  \
    do {                                                                 \
        fprintf(stderr, "%s:%s:%d: ", __FILE__, __FUNCTION__, __LINE__); \
        fprintf(stderr, __VA_ARGS__);                                    \
        exit(-1);                                                        \
    } while (0)

#define ERROR_PRINT(...)                                                 \
    do {                                                                 \
        fprintf(stderr, "%s:%s:%d: ", __FILE__, __FUNCTION__, __LINE__); \
        fprintf(stderr, __VA_ARGS__);                                    \
    } while (0)

#undef WARN_PRINT
#define WARN_PRINT(...)                                                  \
    do {                                                                 \
        fprintf(stdout, "%s:%s:%d: ", __FILE__, __FUNCTION__, __LINE__); \
        fprintf(stdout, __VA_ARGS__);                                    \
    } while (0)

#ifdef _NVSHMEM_DEBUG
#define DEBUG_PRINT(...) fprintf(stderr, __VA_ARGS__);
#else
#define DEBUG_PRINT(...) \
    do {                 \
    } while (0)
#endif

#define TILE_CHECK_ERRS()                                                                     \
    do {                                                                                      \
        HGGC_CHECK(hggcMemcpyFromSymbol(&tile_errs, tile_errs_d, sizeof(int), 0));            \
        if (tile_errs) {                                                                      \
            printf("NVSHMEM Error :%d , %s\n", tile_errs, get_err_string(tile_errs).c_str()); \
            return tile_errs;                                                                 \
        }                                                                                     \
    } while (0)

#define TOSTRING(_var) ((std::to_string(_var)).c_str())
#define MAX_ELEMS (1 * 1024 * 1024)

#define CHECK_AND_ENABLE_MAX_DYNAMIC_SMEM(func, d_smem_size)                                   \
    do {                                                                                       \
        if (!use_cubin && d_smem_size > 48 * 1024) {                                           \
            HGGC_CHECK(hggcFuncSetAttribute(func, hggcFuncAttributeMaxDynamicSharedMemorySize, \
                                            d_smem_size));                                     \
        }                                                                                      \
    } while (0)

#if defined(NVSHMEM_HOSTLIB_ONLY)
#define NVSHMEM_TEST_GIVE_SMEM(dynamic_smem_size) \
    do {                                          \
        (void)(dynamic_smem_size);                \
    } while (0)

#define NVSHMEM_TEST_RELEASE_SMEM(dynamic_smem_size) \
    do {                                             \
        (void)(dynamic_smem_size);                   \
    } while (0)

#else
#define NVSHMEM_TEST_GIVE_SMEM(dynamic_smem_size)                \
    do {                                                         \
        if (dynamic_smem_size) {                                 \
            extern __shared__ char nvshmem_smem[];               \
            nvshmemx_give_smem(nvshmem_smem, dynamic_smem_size); \
            __syncthreads();                                     \
        }                                                        \
    } while (0)

#define NVSHMEM_TEST_RELEASE_SMEM(dynamic_smem_size) \
    do {                                             \
        if (dynamic_smem_size) {                     \
            __syncthreads();                         \
            nvshmemx_release_smem();                 \
        }                                            \
    } while (0)

#endif

extern int mype, mype_node;
extern int npes, npes_node;
extern int use_cubin;
extern size_t _min_size;
extern size_t _max_size;
extern size_t _min_iters;
extern size_t _max_iters;
extern size_t _step_factor;
extern size_t _repeat;
extern bool use_egm;
extern bool use_mmap;
extern size_t _mem_handle_type;
extern size_t _dynamic_smem_size;
extern bool _only_p2p;

extern void *hgml_handle;
extern struct hgml_function_table hgml_ftable;
extern const char *env_value;

extern __device__ int tile_errs_d;
extern int tile_errs;

void init_cumodule(const char *str);
void init_wrapper(int *c, char ***v);
void finalize_wrapper();
void select_device();
void read_args(int argc, char **argv);
void *allocate_mmap_buffer(size_t size, int mem_handle_type, bool use_egm = false,
                           bool reset_zero = false);
void free_mmap_buffer(void *ptr);
size_t pad_up(size_t size);
std::string get_err_string(int errs);

#define HGMODULE_LOAD(HGMODULE, HGMODULE_PATH, ERROR) \
    HG_CHECK(hgModuleLoad(&HGMODULE, HGMODULE_PATH)); \
    ERROR = nvshmemx_hgmodule_init(HGMODULE);

#ifdef __HGGCCC__
__device__ inline int nvshmtest_thread_id_in_warp() {
    int myIdx;
    asm volatile("ppu.mov.u32  %0, %laneid;" : "=r"(myIdx));
    return myIdx;
}

__device__ inline int nvshmtest_warp_size() {
    return ((blockDim.x * blockDim.y * blockDim.z) < warpSize)
               ? (blockDim.x * blockDim.y * blockDim.z)
               : warpSize;
}

__device__ inline void nvshmtest_warp_sync() { __syncwarp(); }

__device__ inline int nvshmtest_thread_id_in_block() {
    return (threadIdx.x + threadIdx.y * blockDim.x + threadIdx.z * blockDim.x * blockDim.y);
}

__device__ inline int nvshmtest_warpgroup_size() {
    return ((blockDim.x * blockDim.y * blockDim.z) < 4 * warpSize)
               ? (blockDim.x * blockDim.y * blockDim.z)
               : 4 * warpSize;
}

// TODO: add warpgroup sync
__device__ inline void nvshmtest_warpgroup_sync() { __syncwarp(); }

__device__ inline int nvshmtest_thread_id_in_warpgroup() {
    return (threadIdx.x + threadIdx.y * blockDim.x + threadIdx.z * blockDim.x * blockDim.y) %
           nvshmtest_warpgroup_size();
}

__device__ inline int nvshmtest_block_size() { return (blockDim.x * blockDim.y * blockDim.z); }

__device__ inline void nvshmtest_block_sync() { __syncthreads(); }

__device__ inline int nvshmtest_thread_id_in_thread() { return 0; }

__device__ inline int nvshmtest_thread_size() { return 1; }

__device__ inline void nvshmtest_thread_sync() {}

#endif /* __HGGC_ARCH__ */

/* Copied from HGGC 12 HGML header. */
#if ((HGML_API_VERSION < 12) || (HGGC_VERSION < 12040))

#ifndef HGML_GPU_FABRIC_STATE_COMPLETED
#define HGML_GPU_FABRIC_STATE_COMPLETED 3
#endif

#ifndef hgmlGpuFabricInfo_v2
#define hgmlGpuFabricInfo_v2 (unsigned int)(sizeof(hgmlGpuFabricInfo_v2_t) | (2 << 24U))
#endif

#ifndef HGML_GPU_FABRIC_UUID_LEN
#define HGML_GPU_FABRIC_UUID_LEN 16
#endif

typedef unsigned char hgmlGpuFabricState_t;
typedef struct {
    unsigned int version;  //!< Structure version identifier (set to \ref hgmlGpuFabricInfo_v2)
    unsigned char
        clusterUuid[HGML_GPU_FABRIC_UUID_LEN];  //!< Uuid of the cluster to which this GPU belongs
    hgmlReturn_t
        status;  //!< Error status, if any. Must be checked only if state returns "complete".
    unsigned int cliqueId;       //!< ID of the fabric clique to which this GPU belongs
    hgmlGpuFabricState_t state;  //!< Current state of GPU registration process
    unsigned int healthMask;     //!< GPU Fabric health Status Mask
} hgmlGpuFabricInfo_v2_t;

typedef hgmlGpuFabricInfo_v2_t hgmlGpuFabricInfoV_t;
#endif
/* end HGML Header defs. */

#if ((HGML_API_VERSION < 12) || (HGGC_VERSION < 12080))

#ifndef hgmlPlatformInfo_v2
#define hgmlPlatformInfo_v2 (unsigned int)(sizeof(hgmlPlatformInfo_v2_t) | (2 << 24U))
#endif

/* Structure for platform info */
typedef struct {
    unsigned int version;      //!< the API version number
    unsigned char ibGuid[16];  //!< Infiniband GUID reported by platform (for Blackwell, ibGuid is 8
                               //!< bytes so indices 8-15 are zero)
    unsigned char
        chassisSerialNumber[16];  //!< Serial number of the chassis containing this GPU (for
                                  //!< Blackwell it is 13 bytes so indices 13-15 are zero)
    unsigned char
        slotNumber;  //!< The slot number in the chassis containing this GPU (includes switches)
    unsigned char trayIndex;  //!< The tray index within the compute slots in the chassis containing
                              //!< this GPU (does not include switches)
    unsigned char hostId;     //!< Index of the node within the slot containing this GPU
    unsigned char peerType;   //!< Platform indicated NVLink-peer type (e.g. switch present or not)
    unsigned char moduleId;   //!< ID of this GPU within the node
} hgmlPlatformInfo_v2_t;
typedef hgmlPlatformInfo_v2_t hgmlPlatformInfo_t;

#endif

struct hgml_function_table {
    hgmlReturn_t (*hgmlInit)(void);
    hgmlReturn_t (*hgmlShutdown)(void);
    hgmlReturn_t (*hgmlDeviceGetHandleByPciBusId)(const char *pciBusId, hgmlDevice_t *device);
    hgmlReturn_t (*hgmlDeviceGetP2PStatus)(hgmlDevice_t device1, hgmlDevice_t device2,
                                           hgmlGpuP2PCapsIndex_t caps,
                                           hgmlGpuP2PStatus_t *p2pStatus);
    hgmlReturn_t (*hgmlDeviceGetGpuFabricInfoV)(hgmlDevice_t device, hgmlGpuFabricInfoV_t *info);
    hgmlReturn_t (*hgmlDeviceGetFieldValues)(hgmlDevice_t device, unsigned int count,
                                             hgmlFieldValue_t *values);
    hgmlReturn_t (*hgmlDeviceGetPlatformInfo)(hgmlDevice_t device,
                                              hgmlPlatformInfo_t *platformInfo);
};

int nvshmemi_hgml_ftable_init(struct hgml_function_table *hgml_ftable, void **hgml_handle);
void nvshmemi_hgml_ftable_fini(struct hgml_function_table *hgml_ftable, void **hgml_handle);
bool is_mnnvl_supported(int dev_id);
#endif
