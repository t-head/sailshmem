/*
 * Copyright (c) 2024, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */
#include <gtest/gtest.h>
#include <gmock/gmock.h>
#include <vector>
#include <cstdint>

// Declarations of functions and structs should be included, definitions we create on our own

#include "sockets.h"
#include "util.h"
#include "debug.h"
#include "hgmlwrap.h"
#include "nvshmemi_types.h"
#include "hgml.h"
#include "hggc.h"
#include "hggc_runtime.h"
#include "hggc_runtime_api.h"
#include "host/nvshmem_coll_api.h"
#include "internal/host/nvshmemi_nvls_rsc.hpp"
#include "internal/bootstrap_host_transport/nvshmemi_bootstrap_defines.h"
#include "internal/host_transport/transport.h"
#include "internal/host/nvshmemi_mem_transport.hpp"
#include "nvshmemi_symmetric_heap.hpp"

using namespace std;
using namespace testing;

namespace nvls {
class Mock_nvshmemi_nvls_rsc : public nvshmemi_nvls_rsc {
   public:
    MOCK_METHOD1(subscribe_group, int(HGmemGenericAllocationHandle *mc_handle));
    MOCK_METHOD2(export_group, int(uint64_t mem_size, char *shareable_handle));
    MOCK_METHOD3(import_group, int(char *shareable_handle, HGmemGenericAllocationHandle *mc_handle,
                                   uint64_t mem_size));
    MOCK_METHOD3(unbind_group_mem,
                 int(HGmemGenericAllocationHandle *mc_handle, off_t mc_offset, size_t mem_size));
    MOCK_METHOD5(bind_group_mem,
                 int(HGmemGenericAllocationHandle *mc_handle, nvshmem_mem_handle_t *mem_handle,
                     size_t mem_size, off_t mem_offset, off_t mc_offset));
    MOCK_METHOD4(map_group_mem, int(HGmemGenericAllocationHandle *mc_handle, size_t mem_size,
                                    off_t mem_offset, off_t mc_offset));
    MOCK_METHOD2(unmap_group_mem, int(off_t mc_offset, size_t mem_size));
};
}  // namespace nvls

using namespace nvls;

nvshmemi_symmetric_heap *nv_symheap;
nvshmemi_team_t **nvshmemi_team_pool;
bootstrap_handle_t nvshmemi_boot_handle;
struct nvshmemi_hggc_fn_table *nvshmemi_hggc_syms = NULL;
int nvshmem_debug_level;
int nvshmem_hgtx_options;
long nvshmemi_max_teams;

uintptr_t addr_val = 0;
void *addr = &addr_val;
nvshmemi_state_t *nvshmemi_state;
nvshmemi_device_host_state_t nvshmemi_device_state;
nvshmemi_options_s nvshmemi_options;

nvshmemi_state_t state;

void nvshmem_debug_log(nvshmem_debug_log_level level, unsigned long flags, const char *filefunc,
                       int line, const char *fmt, ...) {
    if (nvshmem_debug_level <= NVSHMEM_LOG_NONE) {
        return;
    }
}

class Mock_general_global_functions {
   public:
    MOCK_METHOD2(nvshmemi_team_translate_pe_to_team_world_wrap,
                 int(nvshmemi_team_t *src_team, int src_pe));
    MOCK_METHOD0(nvshmemi_update_device_state, int());
    MOCK_METHOD0(nvshmemi_check_state_and_init, int());
    MOCK_METHOD0(nvshmemi_barrier_all, void());
    MOCK_METHOD3(ipcOpenSocket, int(ipcHandle *&handle, pid_t a, pid_t b));
    MOCK_METHOD4(ipcSendFd, int(ipcHandle *handle, const int fd, pid_t process, pid_t a));
    MOCK_METHOD2(ipcRecvFd, int(ipcHandle *handle, int *fd));
    MOCK_METHOD1(ipcCloseSocket, int(ipcHandle *handle));
    MOCK_METHOD3(shared_memory_create,
                 int(const char *name, size_t sz, nvshmemi_shared_memory_info *info));
    MOCK_METHOD0(nvshmemi_get_teams_mem_requirement, size_t());
    MOCK_METHOD2(hggcMalloc, hggcError_t(void **devPtr, size_t size));
    MOCK_METHOD3(hggcHostRegister, hggcError_t(void *ptr, size_t size, unsigned int flags));
    MOCK_METHOD3(hggcHostGetDevicePointer,
                 hggcError_t(void **pDevice, void *pHost, unsigned int flags));
    MOCK_METHOD1(hggcFree, hggcError_t(void *devPtr));
    MOCK_METHOD4(hggcMemcpy,
                 hggcError_t(void *dst, const void *src, size_t count, hggcMemcpyKind kind));
    MOCK_METHOD0(hggcDeviceSynchronize, hggcError_t(void));
    MOCK_METHOD2(hggcIpcGetMemHandle, hggcError_t(hggcIpcMemHandle_t *handle, void *devPtr));
    MOCK_METHOD3(hggcIpcOpenMemHandle,
                 hggcError_t(void **devPtr, hggcIpcMemHandle_t handle, unsigned int flags));
    MOCK_METHOD1(hggcIpcCloseMemHandle, hggcError_t(void *devPtr));
    MOCK_METHOD2(shared_memory_close, void(char *shm_name, nvshmemi_shared_memory_info *info));
    MOCK_METHOD1(hggcHostUnregister, hggcError_t(void *ptr));
    MOCK_METHOD1(hggcGetErrorString, const char *(hggcError_t error));
    MOCK_METHOD3(shared_memory_open,
                 int(const char *name, size_t sz, nvshmemi_shared_memory_info *info));
    MOCK_METHOD1(nvshmem_barrier, int(nvshmem_team_t team));
    MOCK_METHOD5(nvshmemx_char_put_nbi_on_stream,
                 void(char *dest, const char *source, size_t nelems, int pe, hggcStream_t stream));
    MOCK_METHOD1(nvshmemi_team_support_nvls, bool(nvshmemi_team_t *team));
    MOCK_METHOD3(nvshmemi_team_translate_pe,
                 int(nvshmemi_team_t *src, int src_pe, nvshmemi_team_t *dst));
    MOCK_METHOD2(nvshmemi_team_get_psync, long *(nvshmemi_team_t *team, nvshmemi_team_op_t op));
};

struct Mock_bootstrap_handle {
   public:
    MOCK_METHOD4(allgather, int(const void *sendbuf, void *recvbuf, int bytes,
                                struct bootstrap_handle *handle));
    MOCK_METHOD1(barrier, int(struct bootstrap_handle *handle));
};

struct Mock_nvshmemi_hggc_function_table {
   public:
    MOCK_METHOD3(pfn_hgMemGetAllocationGranularity,
                 HGresult(size_t *granularity, const HGmemAllocationProp *prop,
                          HGmemAllocationGranularity_flags option));
    MOCK_METHOD4(pfn_hgMemCreate,
                 HGresult(HGmemGenericAllocationHandle *handle, size_t size,
                          const HGmemAllocationProp *prop, unsigned long long flags));
    MOCK_METHOD5(pfn_hgMemMap,
                 HGresult(HGdeviceptr ptr, size_t size, size_t offset,
                          HGmemGenericAllocationHandle handle, unsigned long long flags));
    MOCK_METHOD2(pfn_hgMemUnmap, HGresult(HGdeviceptr ptr, size_t size));
    MOCK_METHOD4(pfn_hgMemSetAccess,
                 HGresult(HGdeviceptr ptr, size_t size, const HGmemAccessDesc *desc, size_t count));
    MOCK_METHOD5(pfn_hgMemAddressReserve, HGresult(HGdeviceptr *ptr, size_t size, size_t alignment,
                                                   HGdeviceptr addr, unsigned long long flags));
    MOCK_METHOD2(pfn_hgMemAddressFree, HGresult(HGdeviceptr ptr, size_t size));
    MOCK_METHOD1(pfn_hgMemRelease, HGresult(HGmemGenericAllocationHandle handle));
    MOCK_METHOD4(pfn_hgMemExportToShareableHandle,
                 HGresult(void *shareableHandle, HGmemGenericAllocationHandle handle,
                          HGmemAllocationHandleType handleType, unsigned long long flags));
};

class Mock_mspace : public mspace {
   public:
    explicit Mock_mspace(void *base, size_t capacity) {}
    ~Mock_mspace() = default;
    MOCK_METHOD2(add_new_chunk, void(void *base, size_t capacity));
    MOCK_METHOD1(track_large_chunks, int(int enable));
    MOCK_METHOD1(allocate, void *(size_t bytes));
    MOCK_METHOD1(deallocate, void(void *mem));
    MOCK_METHOD2(allocate_zeroed, void *(size_t n_elements, size_t elem_size));
    MOCK_METHOD2(allocate_aligned, void *(size_t alignment, size_t bytes));
    MOCK_METHOD2(checkInuse, bool(void *ptr, size_t size));
};

Mock_general_global_functions *mggf;
nvshmemi_mem_p2p_transport *mnvmpt;
nvshmemi_mem_remote_transport *mnvmrt;
Mock_bootstrap_handle *mbh;
Mock_nvshmemi_hggc_function_table *mnvcft;
Mock_mspace *mmspace;
Mock_nvshmemi_nvls_rsc *mnvls;

int nvshmemi_team_translate_pe_to_team_world_wrap(nvshmemi_team_t *src_team, int src_pe) {
    return mggf->nvshmemi_team_translate_pe_to_team_world_wrap(src_team, src_pe);
}
int nvshmemi_update_device_state() { return mggf->nvshmemi_update_device_state(); }
int nvshmemi_check_state_and_init() { return mggf->nvshmemi_check_state_and_init(); }
void nvshmemi_barrier_all() { return mggf->nvshmemi_barrier_all(); }
int ipcOpenSocket(ipcHandle *&handle, pid_t a, pid_t b) {
    return mggf->ipcOpenSocket(handle, a, b);
}
int ipcSendFd(ipcHandle *handle, int fd, pid_t process, pid_t a) {
    return mggf->ipcSendFd(handle, fd, process, a);
}
int ipcRecvFd(ipcHandle *handle, int *fd) { return mggf->ipcRecvFd(handle, fd); }
int ipcCloseSocket(ipcHandle *handle) { return mggf->ipcCloseSocket(handle); }
int shared_memory_create(const char *name, size_t sz, nvshmemi_shared_memory_info *info) {
    return mggf->shared_memory_create(name, sz, info);
}
size_t nvshmemi_get_teams_mem_requirement() { return mggf->nvshmemi_get_teams_mem_requirement(); }
hggcError_t hggcMalloc(void **devPtr, size_t size) { return mggf->hggcMalloc(devPtr, size); }
hggcError_t hggcHostRegister(void *ptr, size_t size, unsigned int flags) {
    return mggf->hggcHostRegister(ptr, size, flags);
}
hggcError_t hggcHostGetDevicePointer(void **pDevice, void *pHost, unsigned int flags) {
    return mggf->hggcHostGetDevicePointer(pDevice, pHost, flags);
}
hggcError_t hggcFree(void *devPtr) { return mggf->hggcFree(devPtr); }
hggcError_t hggcIpcGetMemHandle(hggcIpcMemHandle_t *handle, void *devPtr) {
    return mggf->hggcIpcGetMemHandle(handle, devPtr);
}
hggcError_t hggcIpcOpenMemHandle(void **devPtr, hggcIpcMemHandle_t handle, unsigned int flags) {
    return mggf->hggcIpcOpenMemHandle(devPtr, handle, flags);
}
hggcError_t hggcIpcCloseMemHandle(void *devPtr) { return mggf->hggcIpcCloseMemHandle(devPtr); }
void shared_memory_close(char *shm_name, nvshmemi_shared_memory_info *info) {
    return mggf->shared_memory_close(shm_name, info);
}
hggcError_t hggcHostUnregister(void *ptr) { return mggf->hggcHostUnregister(ptr); }
const char *hggcGetErrorString(hggcError_t error) { return mggf->hggcGetErrorString(error); }
hggcError_t hggcMemcpy(void *dst, const void *src, size_t nelems, hggcMemcpyKind kind) {
    return mggf->hggcMemcpy(dst, src, nelems, kind);
}

hggcError_t hggcDeviceSynchronize(void) { return mggf->hggcDeviceSynchronize(); }

#ifdef __cplusplus
extern "C" {
#endif

void nvshmemx_char_put_nbi_on_stream(char *dest, const char *source, size_t nelems, int pe,
                                     hggcStream_t stream) {
    return mggf->nvshmemx_char_put_nbi_on_stream(dest, source, nelems, pe, stream);
}

#ifdef __cplusplus
}
#endif

int shared_memory_open(const char *name, size_t sz, nvshmemi_shared_memory_info *info) {
    return mggf->shared_memory_open(name, sz, info);
}
int nvshmem_barrier(nvshmem_team_t team) { return 0; }
bool nvshmemi_team_support_nvls(nvshmemi_team_t *team) {
    return mggf->nvshmemi_team_support_nvls(team);
}

int nvshmemi_team_translate_pe(nvshmemi_team_t *src, int src_pe, nvshmemi_team_t *dst) {
    return mggf->nvshmemi_team_translate_pe(src, src_pe, dst);
}

long *nvshmemi_team_get_psync(nvshmemi_team_t *team, nvshmemi_team_op_t op) {
    return mggf->nvshmemi_team_get_psync(team, op);
}

mspace::mspace(void *base, size_t capacity) { Mock_mspace(base, capacity); }
void mspace::add_new_chunk(void *base, size_t capacity) {
    return mmspace->add_new_chunk(base, capacity);
}
int mspace::track_large_chunks(int enable) { return mmspace->track_large_chunks(enable); }
void *mspace::allocate(size_t bytes) { return mmspace->allocate(bytes); }
void mspace::deallocate(void *mem) { return mmspace->deallocate(mem); }
void *mspace::allocate_zeroed(size_t n_elements, size_t elem_size) {
    return mmspace->allocate_zeroed(n_elements, elem_size);
}
void *mspace::allocate_aligned(size_t alignment, size_t bytes) {
    return mmspace->allocate_aligned(alignment, bytes);
}
bool mspace::checkInuse(void *ptr, size_t size) { return mmspace->checkInuse(ptr, size); }

int allgather(const void *sendbuf, void *recvbuf, int bytes, struct bootstrap_handle *handle) {
    return mbh->allgather(sendbuf, recvbuf, bytes, handle);
}

int barrier(struct bootstrap_handle *handle) { return mbh->barrier(handle); }

HGresult pfn_hgMemGetAllocationGranularity(size_t *granularity, const HGmemAllocationProp *prop,
                                           HGmemAllocationGranularity_flags option) {
    return mnvcft->pfn_hgMemGetAllocationGranularity(granularity, prop, option);
}
HGresult pfn_hgMemCreate(HGmemGenericAllocationHandle *handle, size_t size,
                         const HGmemAllocationProp *prop, unsigned long long flags) {
    return mnvcft->pfn_hgMemCreate(handle, size, prop, flags);
}
HGresult pfn_hgMemMap(HGdeviceptr ptr, size_t size, size_t offset,
                      HGmemGenericAllocationHandle handle, unsigned long long flags) {
    return mnvcft->pfn_hgMemMap(ptr, size, offset, handle, flags);
}
HGresult pfn_hgMemSetAccess(HGdeviceptr ptr, size_t size, const HGmemAccessDesc *desc,
                            size_t count) {
    return mnvcft->pfn_hgMemSetAccess(ptr, size, desc, count);
}
HGresult pfn_hgMemAddressReserve(HGdeviceptr *ptr, size_t size, size_t alignment, HGdeviceptr addr,
                                 unsigned long long flags) {
    return mnvcft->pfn_hgMemAddressReserve(ptr, size, alignment, addr, flags);
}
HGresult pfn_hgMemAddressFree(HGdeviceptr ptr, size_t size) {
    return mnvcft->pfn_hgMemAddressFree(ptr, size);
}
HGresult pfn_hgMemUnmap(HGdeviceptr ptr, size_t size) { return mnvcft->pfn_hgMemUnmap(ptr, size); }
HGresult pfn_hgMemRelease(HGmemGenericAllocationHandle handle) {
    return mnvcft->pfn_hgMemRelease(handle);
}
HGresult pfn_hgMemExportToShareableHandle(void *shareableHandle,
                                          HGmemGenericAllocationHandle handle,
                                          HGmemAllocationHandleType handleType,
                                          unsigned long long flags) {
    return mnvcft->pfn_hgMemExportToShareableHandle(shareableHandle, handle, handleType, flags);
}

int nvls::nvshmemi_nvls_rsc::unbind_group_mem(HGmemGenericAllocationHandle *mc_handle,
                                              off_t mc_offset, size_t mem_size) {
    return mnvls->unbind_group_mem(mc_handle, mc_offset, mem_size);
}
int nvls::nvshmemi_nvls_rsc::subscribe_group(HGmemGenericAllocationHandle *mc_handle) {
    return mnvls->subscribe_group(mc_handle);
}
int nvls::nvshmemi_nvls_rsc::import_group(char *shareable_handle,
                                          HGmemGenericAllocationHandle *mc_handle,
                                          uint64_t mem_size) {
    return mnvls->import_group(shareable_handle, mc_handle, mem_size);
}
int nvls::nvshmemi_nvls_rsc::bind_group_mem(HGmemGenericAllocationHandle *mc_handle,
                                            nvshmem_mem_handle_t *mem_handle, size_t mem_size,
                                            off_t mem_offset, off_t mc_offset) {
    return mnvls->bind_group_mem(mc_handle, mem_handle, mem_size, mem_offset, mc_offset);
}
int nvls::nvshmemi_nvls_rsc::map_group_mem(HGmemGenericAllocationHandle *mc_handle, size_t mem_size,
                                           off_t mem_offset, off_t mc_offset) {
    return mnvls->map_group_mem(mc_handle, mem_size, mem_offset, mc_offset);
}
int nvls::nvshmemi_nvls_rsc::unmap_group_mem(off_t mc_offset, size_t mem_size) {
    return mnvls->unmap_group_mem(mc_offset, mem_size);
}
int nvls::nvshmemi_nvls_rsc::export_group(uint64_t mem_size, char *shareable_handle) {
    return mnvls->export_group(mem_size, shareable_handle);
}

static bootstrap_handle_t initialize_bootstrap_handle() {
    bootstrap_handle_t new_bootstrap_handle = {.version = 0,
                                               .pg_rank = 0,
                                               .pg_size = 0,
                                               .mype_node = 0,
                                               .npes_node = 0,
                                               .allgather = &allgather,
                                               .alltoall = NULL,
                                               .barrier = &barrier,
                                               .global_exit = NULL,
                                               .finalize = NULL,
                                               .show_info = NULL,
                                               .pre_init_ops = NULL,
                                               .comm_state = NULL};
    return new_bootstrap_handle;
}

static nvshmemi_hggc_fn_table initialize_HGGC_fn_table() {
    struct nvshmemi_hggc_fn_table new_hggc_fn_table = {
        .pfn_hgCtxGetDevice = NULL,
        .pfn_hgCtxSynchronize = NULL,
        .pfn_hgDeviceGet = NULL,
        .pfn_hgDeviceGetAttribute = NULL,
        .pfn_hgPointerSetAttribute = NULL,
        .pfn_HGmoduleGetGlobal = NULL,
        .pfn_hgGetErrorString = NULL,
        .pfn_hgGetErrorName = NULL,
        .pfn_hgCtxSetCurrent = NULL,
        .pfn_HGdevicePrimaryCtxRetain = NULL,
        .pfn_hgCtxGetCurrent = NULL,
        .pfn_hgCtxGetFlags = NULL,
        .pfn_hgCtxSetFlags = NULL,
        .pfn_hgFlushGPUDirectRDMAWrites = NULL,
        .pfn_hgMemGetHandleForAddressRange = NULL,
        .pfn_hgMemCreate = &pfn_hgMemCreate,
        .pfn_hgMemAddressReserve = &pfn_hgMemAddressReserve,
        .pfn_hgMemAddressFree = &pfn_hgMemAddressFree,
        .pfn_hgMemMap = &pfn_hgMemMap,
        .pfn_hgMemGetAllocationGranularity = &pfn_hgMemGetAllocationGranularity,
        .pfn_hgMemImportFromShareableHandle = NULL,
        .pfn_hgMemExportToShareableHandle = &pfn_hgMemExportToShareableHandle,
        .pfn_hgMemRelease = &pfn_hgMemRelease,
        .pfn_hgMemSetAccess = &pfn_hgMemSetAccess,
        .pfn_hgMemUnmap = &pfn_hgMemUnmap,
        .pfn_hgMulticastCreate = NULL,
        .pfn_hgMulticastAddDevice = NULL,
        .pfn_hgMulticastBindMem = NULL,
        .pfn_hgMulticastUnbind = NULL,
        .pfn_hgMulticastGetGranularity = NULL,
        .pfn_hgStreamWriteValue64 = NULL,
        .pfn_hgStreamWaitValue64 = NULL,
        .pfn_hgInit = NULL,
        .pfn_hgGetProcAddress = NULL,
        .pfn_hgGetExportTable = NULL};
    return new_hggc_fn_table;
}

TEST(dynamic_heap_calloc_unit_test, dynamic_ptrFound) {
    state.mype = 0;
    state.npes = 0;

    size_t size = 1;
    size_t count = 1;

    bootstrap_handle_t new_bootstrap_handle = initialize_bootstrap_handle();

    struct nvshmemi_hggc_fn_table new_hggc_fn_table = initialize_HGGC_fn_table();
    nvshmemi_hggc_syms = &new_hggc_fn_table;

    mnvmpt = nvshmemi_mem_p2p_transport::get_instance(state.mype, state.npes);
    mbh = new Mock_bootstrap_handle();
    mnvcft = new Mock_nvshmemi_hggc_function_table();

    int val1 = 42;
    void *ptr_for_mspace = &val1;

    size_t capacity = 10;
    mmspace = new Mock_mspace(ptr_for_mspace, capacity);

    nvshmemi_boot_handle = new_bootstrap_handle;
    // Mocked function applied during constructor creation
    EXPECT_CALL(*mnvmpt, get_mem_handle_type()).WillOnce(DoAll(Return(HG_MEM_HANDLE_TYPE_WIN32)));

    // Mocked function applied during reserve_heap
    EXPECT_CALL(*mnvcft, pfn_hgMemGetAllocationGranularity(_, _, _))
        .WillOnce(DoAll(SetArgPointee<0>(1), Return(HGGC_ERROR_INVALID_VALUE)));

    // Mocked function applied during heap_calloc function call chain
    EXPECT_CALL(*mbh, allgather(_, _, _, _)).WillOnce(Return(0));

    int val2 = 42;
    void *ptr_for_mock_alloc0 = &val2;
    EXPECT_CALL(*mmspace, allocate_zeroed(_, _)).WillOnce(Return(ptr_for_mock_alloc0));

    nvshmemi_symmetric_heap_vidmem_dynamic_vmm *heap =
        new nvshmemi_symmetric_heap_vidmem_dynamic_vmm(&state);
    nvshmemi_options.ENABLE_ERROR_CHECKS = 1;

    // Mocked function applied during reserve_heap
    EXPECT_CALL(*mnvmpt, get_num_p2p_connected_pes(_)).WillOnce(Return(2));

    int reserve_status = heap->reserve_heap();
    void *result_ptr = heap->heap_calloc(size, count);

    EXPECT_EQ(ptr_for_mock_alloc0, result_ptr);

    delete heap;
    delete mbh;
    delete mnvcft;
    delete mmspace;
}

TEST(dynamic_heap_calloc_unit_test, dynamic_allGather2Fail_regHeapChunk) {
    state.mype = 0;
    state.npes = 0;
    state.transport_bitmap = 0;

    size_t size = 1;
    size_t count = 1;

    bootstrap_handle_t new_bootstrap_handle = initialize_bootstrap_handle();

    struct nvshmemi_hggc_fn_table new_hggc_fn_table = initialize_HGGC_fn_table();
    nvshmemi_hggc_syms = &new_hggc_fn_table;

    int value = 42;
    void *ptr = &value;

    mnvmpt = nvshmemi_mem_p2p_transport::get_instance(state.mype, state.npes);
    mnvmrt = nvshmemi_mem_remote_transport::get_instance();
    mbh = new Mock_bootstrap_handle();
    mnvcft = new Mock_nvshmemi_hggc_function_table();
    mggf = new Mock_general_global_functions();

    size_t capacity = 10;
    mmspace = new Mock_mspace(ptr, capacity);

    nvshmemi_boot_handle = new_bootstrap_handle;
    // Mocked function applied during constructor creation
    EXPECT_CALL(*mnvmpt, get_mem_handle_type()).WillOnce(DoAll(Return(HG_MEM_HANDLE_TYPE_WIN32)));

    // Mocked function applied during reserve_heap
    EXPECT_CALL(*mnvcft, pfn_hgMemGetAllocationGranularity(_, _, _))
        .WillOnce(DoAll(SetArgPointee<0>(1), Return(HGGC_SUCCESS)));

    EXPECT_CALL(*mggf, nvshmemi_get_teams_mem_requirement()).WillOnce(Return(10));

    EXPECT_CALL(*mmspace, track_large_chunks(1)).WillOnce(Return(0));

    int glob_heap_base = 1;
    void *glob_heap_base_ptr = &glob_heap_base;
    HGdeviceptr glob_heap_base_dev_ptr = (HGdeviceptr)glob_heap_base_ptr;

    EXPECT_CALL(*mnvcft, pfn_hgMemAddressReserve(_, _, _, _, 0))
        .WillOnce(DoAll(SetArgPointee<0>(glob_heap_base_dev_ptr), Return(HGGC_SUCCESS)));

    // Mocked function applied during heap_calloc function call chain
    EXPECT_CALL(*mbh, allgather(_, _, _, _)).WillOnce(Return(0)).WillOnce(Return(7));

    EXPECT_CALL(*mmspace, allocate_zeroed(_, _)).WillOnce(Return(nullptr));

    EXPECT_CALL(*mnvcft, pfn_hgMemCreate(_, _, _, 0)).WillOnce(Return(HGGC_SUCCESS));

    EXPECT_CALL(*mnvcft, pfn_hgMemMap(_, _, 0, _, 0)).WillOnce(Return(HGGC_SUCCESS));

    EXPECT_CALL(*mnvcft, pfn_hgMemSetAccess(_, _, _, 1)).WillOnce(Return(HGGC_SUCCESS));

    EXPECT_CALL(*mnvcft, pfn_hgMemAddressFree(_, _)).WillOnce(Return(HGGC_ERROR_OUT_OF_MEMORY));

    nvshmemi_symmetric_heap_vidmem_dynamic_vmm *heap =
        new nvshmemi_symmetric_heap_vidmem_dynamic_vmm(&state);
    nvshmemi_options.ENABLE_ERROR_CHECKS = 1;

    // Mocked function applied during reserve_heap
    EXPECT_CALL(*mnvmpt, get_num_p2p_connected_pes(_)).WillOnce(Return(1));

    int reserve_status = heap->reserve_heap();
    void *result_ptr = heap->heap_calloc(size, count);

    EXPECT_EQ(result_ptr, nullptr);

    delete heap;
    delete mbh;
    delete mnvcft;
    delete mmspace;
    delete mggf;
}

TEST(dynamic_heap_calloc_unit_test, dynamic_successful_noPaths) {
    state.mype = 0;
    state.npes = 0;

    size_t size = 1;
    size_t count = 1;

    bootstrap_handle_t new_bootstrap_handle = initialize_bootstrap_handle();
    nvshmemi_boot_handle = new_bootstrap_handle;

    struct nvshmemi_hggc_fn_table new_hggc_fn_table = initialize_HGGC_fn_table();
    nvshmemi_hggc_syms = &new_hggc_fn_table;

    int value = 42;
    void *ptr = &value;

    mnvmpt = nvshmemi_mem_p2p_transport::get_instance(state.mype, state.npes);
    mnvmrt = nvshmemi_mem_remote_transport::get_instance();

    mbh = new Mock_bootstrap_handle();
    mnvcft = new Mock_nvshmemi_hggc_function_table();
    mggf = new Mock_general_global_functions();

    size_t capacity = 10;
    mmspace = new Mock_mspace(ptr, capacity);

    // Mocked function applied during constructor creation
    EXPECT_CALL(*mnvmpt, get_mem_handle_type()).WillOnce(DoAll(Return(HG_MEM_HANDLE_TYPE_WIN32)));

    // Mocked function applied during reserve_heap
    EXPECT_CALL(*mnvcft, pfn_hgMemGetAllocationGranularity(_, _, _))
        .WillOnce(DoAll(SetArgPointee<0>(1), Return(HGGC_SUCCESS)));

    EXPECT_CALL(*mggf, nvshmemi_get_teams_mem_requirement()).WillOnce(Return(10));

    EXPECT_CALL(*mmspace, track_large_chunks(1)).WillOnce(Return(0));

    int glob_heap_base = 1;
    void *glob_heap_base_ptr = &glob_heap_base;
    HGdeviceptr glob_heap_base_dev_ptr = (HGdeviceptr)glob_heap_base_ptr;

    EXPECT_CALL(*mnvcft, pfn_hgMemAddressReserve(_, _, _, _, 0))
        .WillOnce(DoAll(SetArgPointee<0>(glob_heap_base_dev_ptr), Return(HGGC_SUCCESS)));

    // Mocked function applied during heap_calloc function call chain
    EXPECT_CALL(*mbh, allgather(_, _, _, _)).WillRepeatedly(Return(0));

    EXPECT_CALL(*mmspace, allocate_zeroed(_, _))
        .WillOnce(DoAll(Assign(&(state.npes), 1), Return(nullptr)))
        .WillOnce(Return(ptr));

    EXPECT_CALL(*mnvcft, pfn_hgMemCreate(_, _, _, 0)).WillOnce(Return(HGGC_SUCCESS));

    EXPECT_CALL(*mnvcft, pfn_hgMemMap(_, _, 0, _, 0)).WillOnce(Return(HGGC_SUCCESS));

    char *str = new char[20];

    EXPECT_CALL(*mnvcft, pfn_hgMemSetAccess(_, _, _, 1)).WillOnce(Return(HGGC_SUCCESS));

    EXPECT_CALL(*mnvmrt, gather_mem_handles(_, _, _, _)).WillOnce(Return(0));

    EXPECT_CALL(*mmspace, add_new_chunk(_, _)).WillOnce(Return());

    EXPECT_CALL(*mbh, barrier(_)).WillOnce(Return(0));

    EXPECT_CALL(*mggf, nvshmemi_update_device_state()).WillOnce(Return(0));

    nvshmemi_symmetric_heap_vidmem_dynamic_vmm *heap =
        new nvshmemi_symmetric_heap_vidmem_dynamic_vmm(&state);
    nvshmemi_options.ENABLE_ERROR_CHECKS = 1;

    // Mocked function applied during reserve_heap
    EXPECT_CALL(*mnvmpt, get_num_p2p_connected_pes(_)).WillOnce(Return(1));

    int reserve_status = heap->reserve_heap();
    void *result_ptr = heap->heap_calloc(size, count);

    EXPECT_EQ(ptr, result_ptr);

    delete heap;
    delete mbh;
    delete mnvcft;
    delete mmspace;
    delete mggf;
}

TEST(dynamic_heap_calloc_unit_test, dynamic_is_symmetric_fail) {
    state.mype = 0;
    state.npes = 1;

    size_t size = 1;
    size_t count = 1;

    bootstrap_handle_t new_bootstrap_handle = initialize_bootstrap_handle();
    nvshmemi_boot_handle = new_bootstrap_handle;

    mnvmpt = nvshmemi_mem_p2p_transport::get_instance(state.mype, state.npes);
    mbh = new Mock_bootstrap_handle();

    // Mocked function applied during constructor creation
    EXPECT_CALL(*mnvmpt, get_mem_handle_type()).WillOnce(DoAll(Return(HG_MEM_HANDLE_TYPE_WIN32)));

    // Mocked function applied during heap_calloc function call chain
    EXPECT_CALL(*mbh, allgather(_, _, _, _)).WillOnce(Return(0));

    nvshmemi_symmetric_heap_vidmem_dynamic_vmm *heap =
        new nvshmemi_symmetric_heap_vidmem_dynamic_vmm(&state);
    nvshmemi_options.ENABLE_ERROR_CHECKS = 1;
    void *result_ptr = heap->heap_calloc(size, count);

    EXPECT_EQ(NULL, result_ptr);

    delete heap;
    delete mbh;
}

TEST(dynamic_heap_calloc_unit_test, dynamic_barrierFail) {
    state.mype = 0;
    state.npes = 0;
    state.num_initialized_transports = 0;

    size_t size = 1;
    size_t count = 1;

    bootstrap_handle_t new_bootstrap_handle = initialize_bootstrap_handle();
    nvshmemi_boot_handle = new_bootstrap_handle;

    struct nvshmemi_hggc_fn_table new_hggc_fn_table = initialize_HGGC_fn_table();
    nvshmemi_hggc_syms = &new_hggc_fn_table;

    int value = 42;
    void *ptr = &value;

    mnvmpt = nvshmemi_mem_p2p_transport::get_instance(state.mype, state.npes);
    mnvmrt = nvshmemi_mem_remote_transport::get_instance();

    mbh = new Mock_bootstrap_handle();
    mnvcft = new Mock_nvshmemi_hggc_function_table();
    mggf = new Mock_general_global_functions();

    size_t capacity = 10;
    mmspace = new Mock_mspace(ptr, capacity);

    nvshmemi_options.ENABLE_ERROR_CHECKS = 1;
    nvshmemi_device_state.enable_rail_opt = false;

    // Mocked function applied during constructor creation
    EXPECT_CALL(*mnvmpt, get_mem_handle_type()).WillOnce(DoAll(Return(HG_MEM_HANDLE_TYPE_WIN32)));
    // Mocked function applied during reserve_heap
    EXPECT_CALL(*mnvcft, pfn_hgMemGetAllocationGranularity(_, _, _))
        .WillOnce(DoAll(SetArgPointee<0>(1), Return(HGGC_SUCCESS)));
    EXPECT_CALL(*mggf, nvshmemi_get_teams_mem_requirement()).WillOnce(Return(10));
    EXPECT_CALL(*mmspace, track_large_chunks(1)).WillOnce(Return(0));

    int glob_heap_base = 1;
    void *glob_heap_base_ptr = &glob_heap_base;
    HGdeviceptr glob_heap_base_dev_ptr = (HGdeviceptr)glob_heap_base_ptr;

    EXPECT_CALL(*mnvcft, pfn_hgMemAddressReserve(_, _, _, _, 0))
        .WillOnce(DoAll(SetArgPointee<0>(glob_heap_base_dev_ptr), Return(HGGC_SUCCESS)));

    // Mocked function applied during heap_calloc function call chain
    EXPECT_CALL(*mbh, allgather(_, _, _, _)).WillRepeatedly(Return(0));

    EXPECT_CALL(*mmspace, allocate_zeroed(_, _))
        .WillOnce(DoAll(Assign(&(state.npes), 1), Return(nullptr)));

    EXPECT_CALL(*mnvcft, pfn_hgMemCreate(_, _, _, 0)).WillOnce(Return(HGGC_SUCCESS));

    EXPECT_CALL(*mnvcft, pfn_hgMemMap(_, _, 0, _, 0)).WillOnce(Return(HGGC_SUCCESS));

    EXPECT_CALL(*mnvcft, pfn_hgMemSetAccess(_, _, _, 1)).WillOnce(Return(HGGC_SUCCESS));

    EXPECT_CALL(*mnvmrt, gather_mem_handles(_, _, _, _)).WillOnce(Return(0));

    EXPECT_CALL(*mmspace, add_new_chunk(_, _)).WillOnce(Return());

    EXPECT_CALL(*mbh, barrier(_)).WillOnce(Return(7));

    EXPECT_CALL(*mnvmrt, release_mem_handles(_, _)).WillOnce(Return(0));

    EXPECT_CALL(*mnvcft, pfn_hgMemUnmap(_, _)).WillRepeatedly(Return(HGGC_SUCCESS));

    EXPECT_CALL(*mnvcft, pfn_hgMemRelease(_)).WillOnce(Return(HGGC_SUCCESS));

    EXPECT_CALL(*mnvcft, pfn_hgMemAddressFree(_, _)).WillOnce(Return(HGGC_SUCCESS));

    nvshmemi_symmetric_heap_vidmem_dynamic_vmm *heap =
        new nvshmemi_symmetric_heap_vidmem_dynamic_vmm(&state);

    // Mocked function applied during reserve_heap
    EXPECT_CALL(*mnvmpt, get_num_p2p_connected_pes(_)).WillOnce(Return(2));

    int reserve_status = heap->reserve_heap();
    void *result_ptr = heap->heap_calloc(size, count);

    EXPECT_EQ(NULL, result_ptr);

    delete heap;
    delete mbh;
    delete mnvcft;
    delete mmspace;
    delete mggf;
}

TEST(dynamic_heap_calloc_unit_test, dynamic_export_mem_successful) {
    state.mype = 0;
    state.npes = 0;
    state.num_initialized_transports = 1;
    state.transport_bitmap = 1;

    struct nvshmem_transport new_tcurr = {};
    new_tcurr.cap = (int *)malloc(1 * sizeof(int));
    new_tcurr.cap[0] = 1;
    state.transports = (nvshmem_transport_t *)malloc(1 * sizeof(nvshmem_transport_t *));
    state.transports[0] = &new_tcurr;

    size_t size = 1;
    size_t count = 1;

    bootstrap_handle_t new_bootstrap_handle = initialize_bootstrap_handle();

    struct nvshmemi_hggc_fn_table new_hggc_fn_table = initialize_HGGC_fn_table();
    nvshmemi_hggc_syms = &new_hggc_fn_table;

    int value = 42;
    void *ptr = &value;

    mnvmpt = nvshmemi_mem_p2p_transport::get_instance(state.mype, state.npes);
    mnvmrt = nvshmemi_mem_remote_transport::get_instance();

    mbh = new Mock_bootstrap_handle();
    mnvcft = new Mock_nvshmemi_hggc_function_table();
    mggf = new Mock_general_global_functions();

    size_t capacity = 10;
    mmspace = new Mock_mspace(ptr, capacity);

    nvshmemi_boot_handle = new_bootstrap_handle;
    // Mocked function applied during constructor creation
    EXPECT_CALL(*mnvmpt, get_mem_handle_type()).WillOnce(DoAll(Return(HG_MEM_HANDLE_TYPE_WIN32)));

    // Mocked function applied during reserve_heap
    EXPECT_CALL(*mnvcft, pfn_hgMemGetAllocationGranularity(_, _, _))
        .WillOnce(DoAll(SetArgPointee<0>(1), Return(HGGC_SUCCESS)));

    EXPECT_CALL(*mggf, nvshmemi_get_teams_mem_requirement()).WillOnce(Return(10));

    EXPECT_CALL(*mmspace, track_large_chunks(1)).WillOnce(Return(0));

    int glob_heap_base = 1;
    void *glob_heap_base_ptr = &glob_heap_base;
    HGdeviceptr glob_heap_base_dev_ptr = (HGdeviceptr)glob_heap_base_ptr;

    EXPECT_CALL(*mnvcft, pfn_hgMemAddressReserve(_, _, _, _, 0))
        .WillOnce(DoAll(SetArgPointee<0>(glob_heap_base_dev_ptr), Return(HGGC_SUCCESS)));

    // Mocked function applied during heap_calloc function call chain
    EXPECT_CALL(*mbh, allgather(_, _, _, _)).WillRepeatedly(Return(0));

    EXPECT_CALL(*mmspace, allocate_zeroed(_, _))
        .WillOnce(DoAll(Assign(&(state.npes), 1), Return(nullptr)))
        .WillOnce(Return(ptr));

    EXPECT_CALL(*mnvcft, pfn_hgMemCreate(_, _, _, 0)).WillOnce(Return(HGGC_SUCCESS));

    EXPECT_CALL(*mnvcft, pfn_hgMemMap(_, _, 0, _, 0)).WillOnce(Return(HGGC_SUCCESS));

    char *str = new char[20];

    EXPECT_CALL(*mnvcft, pfn_hgMemSetAccess(_, _, _, 1)).WillOnce(Return(HGGC_SUCCESS));

    EXPECT_CALL(*mnvcft, pfn_hgMemExportToShareableHandle(_, _, _, _))
        .WillOnce(Return(HGGC_SUCCESS));

    EXPECT_CALL(*mnvmrt, gather_mem_handles(_, _, _, _)).WillOnce(Return(0));

    EXPECT_CALL(*mmspace, add_new_chunk(_, _)).WillOnce(Return());

    EXPECT_CALL(*mbh, barrier(_)).WillOnce(Return(0));

    EXPECT_CALL(*mggf, nvshmemi_update_device_state()).WillOnce(Return(0));

    nvshmemi_symmetric_heap_vidmem_dynamic_vmm *heap =
        new nvshmemi_symmetric_heap_vidmem_dynamic_vmm(&state);
    nvshmemi_options.ENABLE_ERROR_CHECKS = 1;

    // Mocked function applied during reserve_heap
    EXPECT_CALL(*mnvmpt, get_num_p2p_connected_pes(_)).WillOnce(Return(1));

    int reserve_status = heap->reserve_heap();
    void *result_ptr = heap->heap_calloc(size, count);

    EXPECT_EQ(ptr, result_ptr);

    delete heap;
    delete mbh;
    delete mnvcft;
    delete mmspace;
    delete mggf;
}

TEST(dynamic_heap_calloc_unit_test, dynamic_export_mem_else_successful) {
    state.mype = 0;
    state.npes = 0;
    state.num_initialized_transports = 1;
    state.transport_bitmap = 1;

    struct nvshmem_transport new_tcurr = {};
    new_tcurr.cap = (int *)malloc(1 * sizeof(int));
    new_tcurr.cap[0] = 0;
    state.transports = (nvshmem_transport_t *)malloc(1 * sizeof(nvshmem_transport_t *));
    state.transports[0] = &new_tcurr;

    size_t size = 1;
    size_t count = 1;

    bootstrap_handle_t new_bootstrap_handle = initialize_bootstrap_handle();

    struct nvshmemi_hggc_fn_table new_hggc_fn_table = initialize_HGGC_fn_table();
    nvshmemi_hggc_syms = &new_hggc_fn_table;

    int value = 42;
    void *ptr = &value;

    mnvmpt = nvshmemi_mem_p2p_transport::get_instance(state.mype, state.npes);
    mnvmrt = nvshmemi_mem_remote_transport::get_instance();

    mbh = new Mock_bootstrap_handle();
    mnvcft = new Mock_nvshmemi_hggc_function_table();
    mggf = new Mock_general_global_functions();

    size_t capacity = 10;
    mmspace = new Mock_mspace(ptr, capacity);

    nvshmemi_boot_handle = new_bootstrap_handle;
    // Mocked function applied during constructor creation
    EXPECT_CALL(*mnvmpt, get_mem_handle_type()).WillOnce(DoAll(Return(HG_MEM_HANDLE_TYPE_WIN32)));

    // Mocked function applied during reserve_heap
    EXPECT_CALL(*mnvcft, pfn_hgMemGetAllocationGranularity(_, _, _))
        .WillOnce(DoAll(SetArgPointee<0>(1), Return(HGGC_SUCCESS)));

    EXPECT_CALL(*mggf, nvshmemi_get_teams_mem_requirement()).WillOnce(Return(10));

    EXPECT_CALL(*mmspace, track_large_chunks(1)).WillOnce(Return(0));

    int glob_heap_base = 1;
    void *glob_heap_base_ptr = &glob_heap_base;
    HGdeviceptr glob_heap_base_dev_ptr = (HGdeviceptr)glob_heap_base_ptr;

    EXPECT_CALL(*mnvcft, pfn_hgMemAddressReserve(_, _, _, _, 0))
        .WillOnce(DoAll(SetArgPointee<0>(glob_heap_base_dev_ptr), Return(HGGC_SUCCESS)));

    // Mocked function applied during heap_calloc function call chain
    EXPECT_CALL(*mbh, allgather(_, _, _, _)).WillRepeatedly(Return(0));

    EXPECT_CALL(*mmspace, allocate_zeroed(_, _))
        .WillOnce(DoAll(Assign(&(state.npes), 1), Return(nullptr)))
        .WillOnce(Return(ptr));

    EXPECT_CALL(*mnvcft, pfn_hgMemCreate(_, _, _, 0)).WillOnce(Return(HGGC_SUCCESS));

    EXPECT_CALL(*mnvcft, pfn_hgMemMap(_, _, 0, _, 0)).WillOnce(Return(HGGC_SUCCESS));

    char *str = new char[20];

    EXPECT_CALL(*mnvcft, pfn_hgMemSetAccess(_, _, _, 1)).WillOnce(Return(HGGC_SUCCESS));

    EXPECT_CALL(*mnvmrt, register_mem_handle(_, _, _, _, _)).WillOnce(Return(0));

    EXPECT_CALL(*mnvmrt, gather_mem_handles(_, _, _, _)).WillOnce(Return(0));

    EXPECT_CALL(*mmspace, add_new_chunk(_, _)).WillOnce(Return());

    EXPECT_CALL(*mbh, barrier(_)).WillOnce(Return(0));

    EXPECT_CALL(*mggf, nvshmemi_update_device_state()).WillOnce(Return(0));

    nvshmemi_symmetric_heap_vidmem_dynamic_vmm *heap =
        new nvshmemi_symmetric_heap_vidmem_dynamic_vmm(&state);
    nvshmemi_options.ENABLE_ERROR_CHECKS = 1;

    // Mocked function applied during reserve_heap
    EXPECT_CALL(*mnvmpt, get_num_p2p_connected_pes(_)).WillOnce(Return(1));

    int reserve_status = heap->reserve_heap();
    void *result_ptr = heap->heap_calloc(size, count);

    EXPECT_EQ(result_ptr, ptr);

    delete heap;
    delete mbh;
    delete mnvcft;
    delete mmspace;
    delete mggf;
}

TEST(static_heap_align_unit_test, static_noPaths_success_ptrFound) {
    state.mype = 0;
    state.npes = 0;

    size_t size = 1;
    size_t count = 1;

    bootstrap_handle_t new_bootstrap_handle = initialize_bootstrap_handle();
    nvshmemi_boot_handle = new_bootstrap_handle;

    int value = 42;
    void *ptr = &value;

    mbh = new Mock_bootstrap_handle();

    size_t capacity = 10;
    mmspace = new Mock_mspace(ptr, capacity);

    // Mocked function applied during heap_align
    EXPECT_CALL(*mbh, allgather(_, _, _, _)).WillOnce(Return(0));

    EXPECT_CALL(*mmspace, allocate_aligned(_, _)).WillOnce(Return(ptr));

    nvshmemi_symmetric_heap_sysmem_static_shm *heap =
        new nvshmemi_symmetric_heap_sysmem_static_shm(&state);
    void *result_ptr = heap->heap_align(size, count);

    EXPECT_EQ(ptr, result_ptr);

    heap = nullptr;
    delete heap;
    delete mbh;
    delete mmspace;
}

TEST(get_transport_mem_handle_unit_test, address_lowerThanHeapBase) {
    state.mype = 0;
    state.npes = 0;

    size_t size = 1;
    size_t count = 1;

    bootstrap_handle_t new_bootstrap_handle = initialize_bootstrap_handle();
    nvshmemi_boot_handle = new_bootstrap_handle;

    struct nvshmemi_hggc_fn_table new_hggc_fn_table = initialize_HGGC_fn_table();
    nvshmemi_hggc_syms = &new_hggc_fn_table;

    int value = 42;
    void *ptr = &value;

    mnvmpt = nvshmemi_mem_p2p_transport::get_instance(state.mype, state.npes);
    mnvmrt = nvshmemi_mem_remote_transport::get_instance();

    mbh = new Mock_bootstrap_handle();
    mnvcft = new Mock_nvshmemi_hggc_function_table();
    mggf = new Mock_general_global_functions();

    size_t capacity = 10;
    mmspace = new Mock_mspace(ptr, capacity);
    // Mocked function applied during constructor creation
    EXPECT_CALL(*mnvmpt, get_mem_handle_type()).WillOnce(DoAll(Return(HG_MEM_HANDLE_TYPE_WIN32)));

    // Mocked function applied during reserve_heap
    EXPECT_CALL(*mnvcft, pfn_hgMemGetAllocationGranularity(_, _, _))
        .WillOnce(DoAll(SetArgPointee<0>(1), Return(HGGC_SUCCESS)));

    EXPECT_CALL(*mggf, nvshmemi_get_teams_mem_requirement()).WillOnce(Return(10));

    EXPECT_CALL(*mmspace, track_large_chunks(1)).WillOnce(Return(0));

    int glob_heap_base = 1;
    void *glob_heap_base_ptr = &glob_heap_base;
    HGdeviceptr glob_heap_base_dev_ptr = (HGdeviceptr)glob_heap_base_ptr;

    EXPECT_CALL(*mnvcft, pfn_hgMemAddressReserve(_, _, _, _, 0))
        .WillOnce(DoAll(SetArgPointee<0>(glob_heap_base_dev_ptr), Return(HGGC_SUCCESS)));

    // Mocked function applied to get_transport_mem_handle

    nvshmemi_symmetric_heap_vidmem_dynamic_vmm *heap =
        new nvshmemi_symmetric_heap_vidmem_dynamic_vmm(&state);

    size_t len_val = 10;
    size_t *len = &len_val;
    int pe = 1;
    int transport_idx = 10;

    // Mocked function applied during reserve_heap
    EXPECT_CALL(*mnvmpt, get_num_p2p_connected_pes(_)).WillOnce(Return(2));

    int reserve_heap_value = heap->reserve_heap();

    nvshmem_mem_handle *get_transport_mem_handles_result =
        heap->get_transport_mem_handle(addr, len, pe, transport_idx);

    EXPECT_EQ(get_transport_mem_handles_result, nullptr);

    delete heap;
    delete mbh;
    delete mnvcft;
    delete mmspace;
    delete mggf;
}

int main(int argc, char **argv) {
    ::testing::InitGoogleTest(&argc, argv);
    int result = RUN_ALL_TESTS();
    delete mnvmrt;
    delete mnvmpt;
    return result;
}
