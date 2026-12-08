/*
 * Copyright (c) 2018-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef UTILS
#define UTILS
#include <dlfcn.h>
#include <hgml.h>
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <math.h>
#include <hggc_runtime.h>
#include <libgen.h>
#include <hggc.h>
#include <string>
#include <type_traits>
#ifdef NVSHMEMTEST_MPI_SUPPORT
#include "mpi.h"
#endif
#ifdef NVSHMEMTEST_SHMEM_SUPPORT
#include "shmem.h"
#include "shmemx.h"
#endif
#include "nvshmem.h"
#include "nvshmemx.h"

#define NVSHMEMI_TEST_STRINGIFY(x) #x

#define MEM_TYPE_AUTO 0
#define MEM_TYPE_POSIX_FD 1
#define MEM_TYPE_FABRIC 2
#define MEM_GRANULARITY 536870912  // 512MB
#define CUMODULE_LOAD(CUMODULE, CUMODULE_PATH, ERROR) \
    HG_CHECK(hgModuleLoad(&CUMODULE, CUMODULE_PATH)); \
    ERROR = nvshmemx_hgmodule_init(CUMODULE);

#if HGGCRT_VERSION < 12040
#define HG_DEVICE_ATTRIBUTE_HANDLE_TYPE_FABRIC_SUPPORTED (HGdevice_attribute)128
#define HG_MEM_HANDLE_TYPE_FABRIC (HGmemAllocationHandleType)0x8
#define HG_CTX_SYNC_MEMOPS 0x80
#endif

#if HGGCRT_VERSION < 12020
#define HG_MEM_LOCATION_TYPE_HOST_NUMA (HGmemLocationType)0x3
#define HG_DEVICE_ATTRIBUTE_HOST_NUMA_ID (HGdevice_attribute)134
#endif

bool init_test_case_kernel(HGfunction *kernel, const char *kernel_name,
                           const char *grid_aware_symbol = nullptr);

#ifdef NVSHMEMTEST_MPI_SUPPORT

#define MPI_LOAD_SYM(fn_name)                                                          \
    mpi_fn_table.fn_##fn_name = (fnptr_##fn_name)dlsym(nvshmemi_mpi_handle, #fn_name); \
    if (mpi_fn_table.fn_##fn_name == NULL) {                                           \
        fprintf(stderr, "Unable to load MPI symbol" #fn_name "\n");                    \
        return -1;                                                                     \
    }

typedef int (*fnptr_MPI_Init)(int *argc, char ***argv);
typedef int (*fnptr_MPI_Bcast)(void *buffer, int count, MPI_Datatype datatype, int root,
                               MPI_Comm comm);
typedef int (*fnptr_MPI_Comm_rank)(MPI_Comm comm, int *rank);
typedef int (*fnptr_MPI_Comm_size)(MPI_Comm comm, int *size);
typedef int (*fnptr_MPI_Finalize)(void);
typedef int (*fnptr_MPI_Comm_split_type)(MPI_Comm comm, int split_type, int key, MPI_Info info, MPI_Comm *newcomm);
typedef int (*fnptr_MPI_Comm_free)(MPI_Comm *comm);
struct nvshmemi_mpi_fn_table {
    fnptr_MPI_Init fn_MPI_Init;
    fnptr_MPI_Bcast fn_MPI_Bcast;
    fnptr_MPI_Comm_rank fn_MPI_Comm_rank;
    fnptr_MPI_Comm_size fn_MPI_Comm_size;
    fnptr_MPI_Finalize fn_MPI_Finalize;
    fnptr_MPI_Comm_split_type fn_MPI_Comm_split_type;
    fnptr_MPI_Comm_free fn_MPI_Comm_free;
};

extern void *nvshmemi_mpi_handle;
extern struct nvshmemi_mpi_fn_table mpi_fn_table;

#endif

#ifdef NVSHMEMTEST_SHMEM_SUPPORT

#define SHMEM_LOAD_SYM(fn_name)                                                            \
    shmem_fn_table.fn_##fn_name = (fnptr_##fn_name)dlsym(nvshmemi_shmem_handle, #fn_name); \
    if (shmem_fn_table.fn_##fn_name == NULL) {                                             \
        fprintf(stderr, "Unable to load SHMEM symbol" #fn_name "\n");                      \
        return -1;                                                                         \
    }

typedef void (*fnptr_shmem_init)(void);
typedef int (*fnptr_shmem_my_pe)(void);
typedef int (*fnptr_shmem_n_pes)(void);
typedef void (*fnptr_shmem_fcollect64)(void *target, const void *source, size_t nlong, int PE_start,
                                       int logPE_stride, int PE_size, long *pSync);
typedef void *(*fnptr_shmem_malloc)(size_t size);
typedef void (*fnptr_shmem_free)(void *ptr);
typedef void (*fnptr_shmem_finalize)(void);

struct nvshmemi_shmem_fn_table {
    fnptr_shmem_init fn_shmem_init;
    fnptr_shmem_my_pe fn_shmem_my_pe;
    fnptr_shmem_n_pes fn_shmem_n_pes;
    fnptr_shmem_fcollect64 fn_shmem_fcollect64;
    fnptr_shmem_malloc fn_shmem_malloc;
    fnptr_shmem_free fn_shmem_free;
    fnptr_shmem_finalize fn_shmem_finalize;
};

extern void *nvshmemi_shmem_handle;
extern struct nvshmemi_shmem_fn_table shmem_fn_table;

#endif

using namespace std;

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

#define HG_CHECK(stmt)                                                                     \
    do {                                                                                   \
        HGresult result = (stmt);                                                          \
        const char *str;                                                                   \
        if (HGGC_SUCCESS != result) {                                                      \
            HGresult ret = hgGetErrorString(result, &str);                                 \
            fprintf(stderr, "[%s:%d] hggc failed with (%d) %s \n", __FILE__, __LINE__,     \
                    (int)result, (ret == HGGC_SUCCESS) ? str : "hgGetErrorString failed"); \
            exit(-1);                                                                      \
        }                                                                                  \
        assert(HGGC_SUCCESS == result);                                                    \
    } while (0)

// Multi-CTA benchmark kernels must use their logical grid size when indexing or synchronizing.
int perftest_launch_collective(const void *symbol, dim3 grid, dim3 block, void **args,
                               size_t smem, hggcStream_t stream);
hggcError_t perftest_launch_runtime(const void *symbol, dim3 grid, dim3 block, void **args,
                                    size_t smem, hggcStream_t stream, bool cooperative = false,
                                    bool sub_dispatch = true);
HGresult perftest_launch_module(HGfunction function, dim3 grid, dim3 block, void **args,
                                unsigned int smem, HGstream stream, bool cooperative, bool sub_dispatch = true);

#define SAILSHMEMX_LAUNCH_WRAPPER(symbol, grid, block, args, shm, stream)               \
    perftest_launch_runtime((const void *)(symbol), grid, block, args, shm, stream)

#define SAILSHMEMX_COLL_LAUNCH_WRAPPER(symbol, grid, block, args, shm, stream) \
    perftest_launch_collective((const void *)(symbol), grid, block, args, shm, stream)

// Deduce parameter types from the kernel so conversions happen before packing the driver arguments.
template <typename... Args>
inline void perftest_launch(void (*symbol)(Args...), dim3 grid, dim3 block, size_t smem,
                            hggcStream_t stream, typename std::common_type<Args>::type... values) {
    void *args[] = {&values...};
    HGGC_CHECK(SAILSHMEMX_LAUNCH_WRAPPER(symbol, grid, block, args, smem, stream));
}

// Grid-aware kernels take the original grid.x as their final argument.
template <typename... Args, typename... Values>
inline void perftest_launch_with_grid(void (*symbol)(Args...), dim3 grid, dim3 block, size_t smem,
                                      hggcStream_t stream, Values... values) {
    perftest_launch(symbol, grid, block, smem, stream, values..., grid.x);
}

// All CTAs in these kernels must be resident to make progress at the grid barrier.
void perftest_check_cooperative_launch(int status, dim3 grid, dim3 block, size_t smem);

template <typename... Args>
inline void perftest_launch_cooperative(void (*symbol)(Args...), dim3 grid, dim3 block, size_t smem,
                                        hggcStream_t stream, bool sub_dispatch,
                                        typename std::common_type<Args>::type... values) {
    void *args[] = {&values...};
    auto status = perftest_launch_runtime((const void *)symbol, grid, block, args, smem, stream,
                                         true, sub_dispatch);
    perftest_check_cooperative_launch(status, grid, block, smem);
}

template <typename... Args, typename... Values>
inline void perftest_launch_grid_sync(void (*symbol)(Args...), dim3 grid, dim3 block, size_t smem,
                                      hggcStream_t stream, Values... values) {
    perftest_launch_cooperative(symbol, grid, block, smem, stream, true, values..., grid.x);
}

// Module symbols have no host-side signature. The legacy cooperative entry omits the grid argument.
template <typename... Args>
inline void perftest_launch_module_grid_abi(HGfunction function, dim3 grid, dim3 block,
                                            unsigned int smem, HGstream stream, bool grid_aware,
                                            Args... values) {
    HGresult status;
    if (grid_aware) {
        void *args[] = {&values..., &grid.x};
        status = perftest_launch_module(function, grid, block, args, smem, stream, true);
    } else {
        void *args[] = {&values...};
        status = perftest_launch_module(function, grid, block, args, smem, stream, true, false);
    }
    perftest_check_cooperative_launch(status, grid, block, smem);
}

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

#define MS_TO_S 1000
#define B_TO_GB (1000 * 1000 * 1000)

enum NVSHMEM_DATATYPE_T {
    NVSHMEM_INT = 0,
    NVSHMEM_LONG,
    NVSHMEM_LONGLONG,
    NVSHMEM_ULONGLONG,
    NVSHMEM_SIZE,
    NVSHMEM_PTRDIFF,
    NVSHMEM_FLOAT,
    NVSHMEM_DOUBLE,
    NVSHMEM_UINT,
    NVSHMEM_INT32,
    NVSHMEM_UINT32,
    NVSHMEM_INT64,
    NVSHMEM_UINT64,
    NVSHMEM_FP16,
    NVSHMEM_BF16
};

enum NVSHMEM_REDUCE_OP_T {
    NVSHMEM_MIN = 0,
    NVSHMEM_MAX,
    NVSHMEM_SUM,
    NVSHMEM_PROD,
    NVSHMEM_AND,
    NVSHMEM_OR,
    NVSHMEM_XOR
};

enum NVSHMEM_THREADGROUP_SCOPE_T {
    NVSHMEM_THREAD = 0,
    NVSHMEM_WARP,
    NVSHMEM_BLOCK,
    NVSHMEM_ALL_SCOPES
};

enum AMO_T {
    AMO_INC = 0,
    AMO_FETCH_INC,
    AMO_SET,
    AMO_ADD,
    AMO_FETCH_ADD,
    AMO_AND,
    AMO_FETCH_AND,
    AMO_OR,
    AMO_FETCH_OR,
    AMO_XOR,
    AMO_FETCH_XOR,
    AMO_SWAP,
    AMO_COMPARE_SWAP,
    AMO_ACK
};

enum PUTGET_ISSUE_T { ON_STREAM = 0, HOST };

enum DIR_T { WRITE = 0, READ };

enum NVSHMEM_CUBIN_LIBRARY_T {
    NVSHMEM_CUBIN_NONE = 0,
    NVSHMEM_CUBIN_BC = 1,
    NVSHMEM_CUBIN_LTOIR = 2
};

extern size_t min_size;
extern size_t max_size;
extern size_t num_blocks;
extern size_t threads_per_block;
extern size_t iters;
extern size_t warmup_iters;
extern size_t step_factor;
extern size_t max_size_log;
extern size_t stride;
extern size_t mem_handle_type;
extern bool bidirectional;

extern void *hgml_handle;
extern struct hgml_function_table hgml_ftable;
extern const char *env_value;

struct datatype_t {
    NVSHMEM_DATATYPE_T type;
    size_t size;
    string name;
};
extern datatype_t datatype;
struct reduce_op_t {
    NVSHMEM_REDUCE_OP_T type;
    string name;
};
extern reduce_op_t reduce_op;
struct threadgroup_scope_t {
    NVSHMEM_THREADGROUP_SCOPE_T type;
    string name;
};
extern threadgroup_scope_t threadgroup_scope;

struct amo_t {
    AMO_T type;
    string name;
};
extern amo_t test_amo;

struct putget_issue_t {
    PUTGET_ISSUE_T type;
    string name;
};
extern putget_issue_t putget_issue;

struct dir_t {
    DIR_T type;
    string name;
};
extern dir_t dir;

extern bool use_graph;
extern bool use_mmap;
extern bool use_egm;
extern bool use_smem;
extern bool use_bulk;

extern int use_cubin;

void init_cumodule(const char *str);
void init_wrapper(int *c, char ***v);
void finalize_wrapper();
int get_local_rank(int *p_local_rank);
int get_local_size(int *p_local_size);
void alloc_tables(void ***table_mem, int num_tables, int num_entries_per_table);
void free_tables(void **tables, int num_tables);
uint64_t calculate_collective_size(const char *coll_name, uint64_t num_elems, uint64_t type_size,
                                   int npes);
void print_table_basic(const char *job_name, const char *subjob_name, const char *var_name,
                       const char *output_var, const char *units, const char plus_minus,
                       uint64_t *size, double *value, int num_entries);
void print_table_v1(const char *job_name, const char *subjob_name, const char *var_name,
                    const char *output_var, const char *units, const char plus_minus,
                    uint64_t *size, double *value, int num_entries);
void print_table_v2(const char *job_name, const char *subjob_name, const char *var_name,
                    const char *output_var, const char *units, const char plus_minus,
                    uint64_t *size, double **value, int num_entries, size_t num_iters);
constexpr size_t max_grid_sync_ctas = 32;
void read_args(int argc, char **argv, size_t max_ctas = 0);
void *allocate_mmap_buffer(size_t size, int mem_handle_type, bool use_egm = false,
                           bool reset_zero = false);
void free_mmap_buffer(void *ptr);
size_t pad_up(size_t size);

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
typedef struct
{
    unsigned int version;                       //!< the API version number
    unsigned char ibGuid[16];                   //!< Infiniband GUID reported by platform (for Blackwell, ibGuid is 8 bytes so indices 8-15 are zero)
    unsigned char chassisSerialNumber[16];      //!< Serial number of the chassis containing this GPU (for Blackwell it is 13 bytes so indices 13-15 are zero)
    unsigned char slotNumber;                   //!< The slot number in the chassis containing this GPU (includes switches)
    unsigned char trayIndex;                    //!< The tray index within the compute slots in the chassis containing this GPU (does not include switches)
    unsigned char hostId;                       //!< Index of the node within the slot containing this GPU
    unsigned char peerType;                     //!< Platform indicated NVLink-peer type (e.g. switch present or not)
    unsigned char moduleId;                     //!< ID of this GPU within the node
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
    hgmlReturn_t (*hgmlDeviceGetFieldValues)(hgmlDevice_t device, unsigned int count, hgmlFieldValue_t *values);
    hgmlReturn_t (*hgmlDeviceGetPlatformInfo)(hgmlDevice_t device, hgmlPlatformInfo_t *platformInfo);
};

int nvshmemi_hgml_ftable_init(struct hgml_function_table *hgml_ftable, void **hgml_handle);
void nvshmemi_hgml_ftable_fini(struct hgml_function_table *hgml_ftable, void **hgml_handle);
bool is_mnnvl_supported(int dev_id);
#endif
