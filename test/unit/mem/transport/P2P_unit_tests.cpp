/*
 * Copyright (c) 2024, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */
#include <iostream>
#include <gtest/gtest.h>
#include <gmock/gmock.h>
#include <vector>

// Declarations of functions and structs should be included, definitions we create on our own
#include "nvshmemi_mem_transport.hpp"
#include "internal/host/nvshmemi_symmetric_heap.hpp"
#include "util.h"
#include "debug.h"
#include "hgmlwrap.h"
#include "nvshmemi_types.h"
#include "nvshmem_internal.h"
#include "hggc_runtime_api.h"
#include "hgml.h"
#include "hggc.h"
#include "internal/bootstrap_host_transport/nvshmemi_bootstrap_defines.h"

using namespace std;
using namespace testing;

nvshmemi_mem_p2p_transport *nvshmemi_mem_p2p_transport::p2p_objref_ = nullptr;
// Structs necessary to make sure that the linker finds references
bootstrap_handle_t nvshmemi_boot_handle;
struct nvshmemi_hggc_fn_table *nvshmemi_hggc_syms = NULL;  // 0 init
int nvshmem_debug_level;
int nvshmemi_hggc_driver_version;
nvshmemi_state_t state;
nvshmemi_options_s nvshmemi_options;

/*-------------------------------------------------Wrapper Function Declarations For
 * Mocking--------------------------------------------------------*/
char *nvshmemu_hexdump(void *ptr, size_t len);
hggcError_t hggcGetDeviceCount(int *count);
int nvshmemi_hgml_ftable_init(struct hgml_function_table *hgml_ftable, void **hgml_handle);
hggcError_t hggcGetDeviceProperties(hggcDeviceProp *prop, int device);
int nvshmemi_update_device_state();

hgmlReturn_t hgmlInit();
hgmlReturn_t hgmlShutdown();

HGresult pfn_hgDeviceGet(HGdevice *device, int ordinal);
HGresult pfn_hgCtxGetDevice(HGdevice *device);
HGresult pfn_hgDeviceGetAttribute(int *pi, HGdevice_attribute attrib, HGdevice dev);

void nvshmem_debug_log(nvshmem_debug_log_level level, unsigned long flags, const char *filefunc,
                       int line, const char *fmt, ...) {
    if (nvshmem_debug_level <= NVSHMEM_LOG_NONE) {
        return;
    }
}

nvshmemi_symmetric_heap_vidmem_dynamic_vmm::~nvshmemi_symmetric_heap_vidmem_dynamic_vmm() {}
int nvshmemi_symmetric_heap_vidmem_dynamic_vmm::reserve_heap() { return 0; }
int nvshmemi_symmetric_heap::map_heap_range_by_size(void *buf, size_t size) { return 1; }
int nvshmemi_symmetric_heap::update_heap_handle_cache(void *buf, size_t size) { return 1; }
int nvshmemi_symmetric_heap::register_heap_memory(nvshmem_mem_handle_t *input, void *buffer,
                                                  size_t size) {
    return 1;
}
int nvshmemi_symmetric_heap_dynamic::register_heap_memory(nvshmem_mem_handle_t *mem_handle_in,
                                                          void *buf, size_t size) {
    return 1;
}
void *nvshmemi_symmetric_heap::heap_allocate(size_t size, size_t count, size_t alignment,
                                             int type) {
    void *ptr = NULL;
    return ptr;
}
void nvshmemi_symmetric_heap::heap_deallocate(void *ptr) { return; }
void *nvshmemi_symmetric_heap::heap_malloc(size_t size) {
    void *ptr = NULL;
    return ptr;
}
void *nvshmemi_symmetric_heap::heap_calloc(size_t size, size_t count) {
    void *ptr = NULL;
    return ptr;
}
void *nvshmemi_symmetric_heap::heap_align(size_t size, size_t alignment) {
    void *ptr = NULL;
    return ptr;
}
int nvshmemi_symmetric_heap_dynamic::setup_mspace() { return 1; }
void nvshmemi_symmetric_heap::update_idx_in_handle(void *addr, size_t size) { return; }
int nvshmemi_symmetric_heap_vidmem_dynamic_vmm::setup_symmetric_heap() { return 0; }
int nvshmemi_symmetric_heap_vidmem_dynamic_vmm::cleanup_symmetric_heap() { return 0; }
int nvshmemi_symmetric_heap_vidmem_dynamic_vmm::nvls_create_heap_memory_by_team(
    nvshmemi_team_t *team) {
    return 0;
};
int nvshmemi_symmetric_heap_vidmem_dynamic_vmm::nvls_bind_heap_memory_by_team(
    nvshmemi_team_t *team) {
    return 0;
}
int nvshmemi_symmetric_heap_vidmem_dynamic_vmm::nvls_map_heap_memory_by_team(
    nvshmemi_team_t *team) {
    return 0;
}
void nvshmemi_symmetric_heap_vidmem_dynamic_vmm::nvls_unmap_heap_memory_by_team(
    nvshmemi_team_t *team) {
    return;
}
void nvshmemi_symmetric_heap_vidmem_dynamic_vmm::nvls_unbind_heap_memory_by_team(
    nvshmemi_team_t *team) {
    return;
}
void *nvshmemi_symmetric_heap_vidmem_dynamic_vmm::allocate_symmetric_memory(size_t size,
                                                                            size_t count,
                                                                            size_t alignment,
                                                                            int type) {
    void *ptr = NULL;
    return ptr;
}
int nvshmemi_symmetric_heap_vidmem_dynamic_vmm::map_heap_range_by_pe(int pe_id, int transport_idx,
                                                                     char *buf = nullptr,
                                                                     size_t size = 0) {
    return 0;
}
int nvshmemi_symmetric_heap_vidmem_dynamic_vmm::exchange_heap_memory_handle(
    nvshmem_mem_handle_t *local_handles) {
    return 0;
}
int nvshmemi_symmetric_heap_vidmem_dynamic_vmm::import_memory(nvshmem_mem_handle_t *mem_handle,
                                                              void **buf, size_t length) {
    return 0;
}
int nvshmemi_symmetric_heap_vidmem_dynamic_vmm::release_memory(void *buf, size_t size = 0) {
    return 0;
}
int nvshmemi_symmetric_heap_vidmem_dynamic_vmm::allocate_physical_memory_to_heap(size_t size) {
    return 0;
}
int nvshmemi_symmetric_heap_vidmem_dynamic_vmm::export_memory(nvshmem_mem_handle_t *mem_handle,
                                                              nvshmem_mem_handle_t *mem_handle_in) {
    return 0;
}

class Mock_nvshmemi_mem_p2p_transport {
   public:
    MOCK_METHOD2(nvshmemu_hexdump, char *(void *ptr, size_t len));
    MOCK_METHOD0(getpid, __pid_t());
    MOCK_METHOD2(nvshmemi_hgml_ftable_init,
                 int(struct hgml_function_table *hgml_ftable, void **hgml_handle));
    MOCK_METHOD2(nvshmemi_hgml_ftable_fini,
                 void(struct hgml_function_table *hgml_ftable, void **hgml_handle));
    MOCK_METHOD1(hggcGetDeviceCount, hggcError_t(int *count));
    MOCK_METHOD2(hggcGetDeviceProperties, hggcError_t(hggcDeviceProp *prop, int device));
    MOCK_METHOD0(nvshmemi_update_device_state, int());
};

struct Mock_bootstrap_handle {
   public:
    MOCK_METHOD4(allgather, int(const void *sendbuf, void *recvbuf, int bytes,
                                struct bootstrap_handle *handle));
};

class Mock_hgml_function_table {
   public:
    MOCK_METHOD0(hgmlInit, hgmlReturn_t());
    MOCK_METHOD2(hgmlDeviceGetHandleByPciBusId,
                 hgmlReturn_t(const char *pciBusId, hgmlDevice_t *device));
    MOCK_METHOD0(hgmlShutdown, hgmlReturn_t());
    MOCK_METHOD2(hgmlDeviceGetGpuFabricInfoV,
                 hgmlReturn_t(hgmlDevice_t device, hgmlGpuFabricInfoV_t *info));
};

class Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm
    : public nvshmemi_symmetric_heap_vidmem_dynamic_vmm {
   public:
    explicit Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm(nvshmemi_state_t *state)
        : nvshmemi_symmetric_heap_vidmem_dynamic_vmm(state) {}
    ~Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm() = default;
    MOCK_METHOD2(map_heap_range_by_size, int(void *buf, size_t size));
    MOCK_METHOD2(update_heap_handle_cache, int(void *buf, size_t size));
    MOCK_METHOD4(map_heap_range_by_pe, int(int pe_id, int transport_idx, char *buf, size_t size));
    MOCK_METHOD0(reserve_heap, int());
    MOCK_METHOD4(allocate_symmetric_memory,
                 void *(size_t size, size_t count, size_t alignment, int type));
    MOCK_METHOD3(export_memory, int(nvshmem_mem_handle_t *mem_handle, void *buf, size_t length));
    MOCK_METHOD0(setup_symmetric_heap, int(void));
    MOCK_METHOD0(cleanup_symmetric_heap, int(void));
    MOCK_METHOD1(exchange_heap_memory_handle, int(nvshmem_mem_handle_t *local_handles));
    MOCK_METHOD2(export_memory,
                 int(nvshmem_mem_handle_t *mem_handle, nvshmem_mem_handle_t *mem_handle_in));
    MOCK_METHOD3(import_memory, int(nvshmem_mem_handle_t *mem_handle, void **buf, size_t length));
    MOCK_METHOD2(release_memory, int(void *buf, size_t size));
    MOCK_METHOD0(get_state, nvshmemi_state_t *());
    MOCK_METHOD3(register_heap_memory, int(nvshmem_mem_handle_t *input, void *buffer, size_t size));
    MOCK_METHOD4(heap_allocate, void *(size_t size, size_t count, size_t alignment, int type));
    MOCK_METHOD1(heap_deallocate, void(void *ptr));
    MOCK_METHOD1(heap_malloc, void *(size_t size));
    MOCK_METHOD2(heap_calloc, void *(size_t size, size_t count));
    MOCK_METHOD2(heap_align, void *(size_t size, size_t alignment));
    MOCK_METHOD0(setup_mspace, int());
    MOCK_METHOD2(update_idx_in_handle, void(void *addr, size_t size));
    MOCK_METHOD1(nvls_create_heap_memory_by_team, int(nvshmemi_team_t *team));
    MOCK_METHOD1(nvls_bind_heap_memory_by_team, int(nvshmemi_team_t *team));
    MOCK_METHOD1(nvls_map_heap_memory_by_team, int(nvshmemi_team_t *team));
    MOCK_METHOD1(nvls_unmap_heap_memory_by_team, void(nvshmemi_team_t *team));
    MOCK_METHOD1(nvls_unbind_heap_memory_by_team, void(nvshmemi_team_t *team));
    MOCK_METHOD1(allocate_physical_memory_to_heap, int(size_t size));
};

struct Mock_nvshmemi_hggc_fn_table {
   public:
    MOCK_METHOD1(pfn_hgCtxGetDevice, HGresult(HGdevice *device));
    MOCK_METHOD2(pfn_hgDeviceGet, HGresult(HGdevice *device, int ordinal));
    MOCK_METHOD3(pfn_hgDeviceGetAttribute,
                 HGresult(int *pi, HGdevice_attribute attrib, HGdevice dev));
};

Mock_nvshmemi_mem_p2p_transport *mpt;
Mock_bootstrap_handle *mbh;
Mock_hgml_function_table *mnft = nullptr;
Mock_nvshmemi_hggc_fn_table *mnvcft;

/*-------Mock_nvshmemi_mem_p2p_transport functions that provide a level of abstraction for the
 * tester functions--------------*/

char *nvshmemu_hexdump(void *ptr, size_t len) { return mpt->nvshmemu_hexdump(ptr, len); }
hggcError_t hggcGetDeviceCount(int *count) { return mpt->hggcGetDeviceCount(count); }
void nvshmemi_hgml_ftable_fini(struct hgml_function_table *hgml_ftable, void **hgml_handle) {
    return;
}
int nvshmemi_hgml_ftable_init(struct hgml_function_table *hgml_ftable, void **hgml_handle) {
    return mpt->nvshmemi_hgml_ftable_init(hgml_ftable, hgml_handle);
}
hggcError_t hggcGetDeviceProperties(hggcDeviceProp *prop, int device) {
    return mpt->hggcGetDeviceProperties(prop, device);
}
int nvshmemi_update_device_state() { return mpt->nvshmemi_update_device_state(); }

/*-----------------------Mocked HGML functions that allow for unit testing of
 * mem_transport.cpp------------------------------*/
hgmlReturn_t hgmlInit() { return mnft->hgmlInit_v2(); }
hgmlReturn_t hgmlShutdown() { return mnft->hgmlShutdown(); }
hgmlReturn_t hgmlDeviceGetHandleByPciBusId(const char *pciBusId, hgmlDevice_t *device) {
    return mnft->hgmlDeviceGetHandleByPciBusId(pciBusId, device);
}
hgmlReturn_t hgmlDeviceGetGpuFabricInfoV(hgmlDevice_t device, hgmlGpuFabricInfoV_t *info) {
    return mnft->hgmlDeviceGetGpuFabricInfoV(device, info);
}
/*-----------------------Mocked HGGC functions that allow for unit testing of
 * mem_transport.cpp------------------------------*/

HGresult pfn_hgCtxGetDevice(HGdevice *device) { return mnvcft->pfn_hgCtxGetDevice(device); }
HGresult pfn_hgDeviceGet(HGdevice *device, int ordinal) {
    return mnvcft->pfn_hgDeviceGet(device, ordinal);
}
HGresult pfn_hgDeviceGetAttribute(int *pi, HGdevice_attribute attrib, HGdevice dev) {
    return mnvcft->pfn_hgDeviceGetAttribute(pi, attrib, dev);
}

/*-----------------------Mocked Bootstrap functions that allow for unit testing of
 * mem_transport.cpp--------------------------*/

int allgather(const void *sendbuf, void *recvbuf, int bytes, struct bootstrap_handle *handle) {
    return mbh->allgather(sendbuf, recvbuf, bytes, handle);
}
/*-------------------------------------------------Helper
 * functions--------------------------------------------------------*/

/*
Static function that initializes a new hgml_function_table with
function pointers pointing to mocked functions found in this file
*/
static hgml_function_table initialize_HGML_func_table() {
    struct hgml_function_table new_hgml_ftable = {
        .hgmlInit_v2 = &hgmlInit,
        .hgmlShutdown = &hgmlShutdown,
        .hgmlDeviceGetHandleByPciBusId = &hgmlDeviceGetHandleByPciBusId,
        .hgmlDeviceGetP2PStatus = NULL,
        .hgmlDeviceGetGpuFabricInfoV = &hgmlDeviceGetGpuFabricInfoV};

    return new_hgml_ftable;
}

static nvshmemi_hggc_fn_table initialize_HGGC_func_table() {
    struct nvshmemi_hggc_fn_table new_hggc_fn_table = {
        .pfn_hgCtxGetDevice = &pfn_hgCtxGetDevice,
        .pfn_hgCtxSynchronize = NULL,
        .pfn_hgDeviceGet = &pfn_hgDeviceGet,
        .pfn_hgDeviceGetAttribute = &pfn_hgDeviceGetAttribute,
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
        .pfn_hgMemCreate = NULL,
        .pfn_hgMemAddressReserve = NULL,
        .pfn_hgMemAddressFree = NULL,
        .pfn_hgMemMap = NULL,
        .pfn_hgMemGetAllocationGranularity = NULL,
        .pfn_hgMemImportFromShareableHandle = NULL,
        .pfn_hgMemExportToShareableHandle = NULL,
        .pfn_hgMemRelease = NULL,
        .pfn_hgMemSetAccess = NULL,
        .pfn_hgMemUnmap = NULL,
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

static bootstrap_handle_t initialize_bootstrap_handle() {
    bootstrap_handle_t new_bootstrap_handle = {.version = 0,
                                               .pg_rank = 0,
                                               .pg_size = 0,
                                               .mype_node = 0,
                                               .npes_node = 0,
                                               .allgather = &allgather,
                                               .alltoall = NULL,
                                               .barrier = NULL,
                                               .global_exit = NULL,
                                               .finalize = NULL,
                                               .show_info = NULL,
                                               .pre_init_ops = NULL,
                                               .comm_state = NULL};

    return new_bootstrap_handle;
}

static void deleteGlobalPtrs(string &abcd) {
    if (abcd[0] == 'a') {
        delete mpt;
    }

    if (abcd[1] == 'b') {
        delete mbh;
    }

    if (abcd[2] == 'c') {
        delete mnft;
    }

    if (abcd[3] == 'd') {
        delete mnvcft;
    }
}

TEST(constructor_destructor_test, mem_transport_constructor_P2P_no_branches) {
    // Arrange
    state.mype = 0;
    state.npes = 100;

    struct hgml_function_table new_hgml_ftable = initialize_HGML_func_table();
    struct nvshmemi_hggc_fn_table new_hggc_fn_table = initialize_HGGC_func_table();
    bootstrap_handle_t new_bootstrap_handle = initialize_bootstrap_handle();

    nvshmemi_mem_p2p_transport *transport;
    nvshmemi_hggc_syms = &new_hggc_fn_table;

    mpt = new Mock_nvshmemi_mem_p2p_transport();
    mnft = new Mock_hgml_function_table();
    mbh = new Mock_bootstrap_handle();
    mnvcft = new Mock_nvshmemi_hggc_fn_table();

    Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm *mnvsh =
        new Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm(&state);

    EXPECT_CALL(*mpt, nvshmemi_hgml_ftable_init(_, _))
        .WillOnce(DoAll(SetArgPointee<0>(dynamic_cast<hgml_function_table &>(new_hgml_ftable)),
                        Assign(&nvshmemi_boot_handle, new_bootstrap_handle), Return(0)));

    EXPECT_CALL(*mnft, hgmlInit()).WillOnce(Return(HGML_SUCCESS));

    EXPECT_CALL(*mpt, hggcGetDeviceCount(_))
        .WillOnce(DoAll(SetArgPointee<0>(1), Return(hggcSuccess)));

    EXPECT_CALL(*mnvcft, pfn_hgCtxGetDevice(_)).WillOnce(Return(HGGC_SUCCESS));

    EXPECT_CALL(*mnvcft, pfn_hgDeviceGet(_, _)).WillOnce(DoAll(Return(HGGC_SUCCESS)));

    EXPECT_CALL(*mpt, hggcGetDeviceProperties(_, _)).WillOnce(Return(hggcSuccess));

    EXPECT_CALL(*mbh, allgather(_, _, _, _)).WillOnce(Return(0));

    transport = nvshmemi_mem_p2p_transport::get_instance(state.mype, state.npes);

    // Act

    // Assert
    EXPECT_EQ(1, transport->is_initialized());

    string abcd = "abcd";
    delete transport;
    deleteGlobalPtrs(abcd);
}

TEST(constructor_destructor_test, mem_transport_constructor_P2P_ftable_init_fail) {
    state.mype = 0;
    state.npes = 0;

    struct hgml_function_table new_hgml_ftable = initialize_HGML_func_table();
    struct nvshmemi_hggc_fn_table new_hggc_fn_table = initialize_HGGC_func_table();
    bootstrap_handle_t new_bootstrap_handle = initialize_bootstrap_handle();

    nvshmemi_mem_p2p_transport *transport;
    nvshmemi_hggc_syms = &new_hggc_fn_table;

    mpt = new Mock_nvshmemi_mem_p2p_transport();
    mnft = new Mock_hgml_function_table();
    mbh = new Mock_bootstrap_handle();

    Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm *mnvsh =
        new Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm(&state);

    EXPECT_CALL(*mpt, nvshmemi_hgml_ftable_init(_, _))
        .WillOnce(DoAll(SetArgPointee<0>(dynamic_cast<hgml_function_table &>(new_hgml_ftable)),
                        Assign(&nvshmemi_boot_handle, new_bootstrap_handle), Return(1)));

    EXPECT_CALL(*mnft, hgmlShutdown()).WillRepeatedly(Return(HGML_SUCCESS));

    EXPECT_CALL(*mbh, allgather(_, _, _, _)).WillOnce(Return(0));

    transport = nvshmemi_mem_p2p_transport::get_instance(state.mype, state.npes);

    EXPECT_EQ(0, transport->is_initialized());

    string abcd = "abc-";
    delete transport;
    deleteGlobalPtrs(abcd);
}

// hgml_status set to 1
TEST(constructor_destructor_test, mem_transport_constructor_hgmlInit_fail) {
    state.mype = 0;
    state.npes = 0;

    struct hgml_function_table new_hgml_ftable = initialize_HGML_func_table();
    struct nvshmemi_hggc_fn_table new_hggc_fn_table = initialize_HGGC_func_table();
    bootstrap_handle_t new_bootstrap_handle = initialize_bootstrap_handle();

    nvshmemi_mem_p2p_transport *transport;
    nvshmemi_hggc_syms = &new_hggc_fn_table;

    mpt = new Mock_nvshmemi_mem_p2p_transport();
    mnft = new Mock_hgml_function_table();
    mbh = new Mock_bootstrap_handle();
    // mnvcft = new Mock_nvshmemi_hggc_fn_table();

    Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm *mnvsh =
        new Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm(&state);

    EXPECT_CALL(*mpt, nvshmemi_hgml_ftable_init(_, _))
        .WillOnce(DoAll(SetArgPointee<0>(dynamic_cast<hgml_function_table &>(new_hgml_ftable)),
                        Assign(&nvshmemi_boot_handle, new_bootstrap_handle), Return(0)));

    EXPECT_CALL(*mnft, hgmlInit()).WillOnce(Return(HGML_ERROR_INVALID_ARGUMENT));

    EXPECT_CALL(*mnft, hgmlShutdown()).WillRepeatedly(Return(HGML_SUCCESS));

    EXPECT_CALL(*mbh, allgather(_, _, _, _)).WillOnce(Return(0));

    transport = nvshmemi_mem_p2p_transport::get_instance(state.mype, state.npes);

    EXPECT_EQ(0, transport->is_initialized());

    string abcd = "abc-";
    delete transport;
    deleteGlobalPtrs(abcd);
}

// Status set to 1
TEST(constructor_destructor_test, mem_transport_hggcGetDeviceCountFail) {
    state.mype = 0;
    state.npes = 100;

    struct hgml_function_table new_hgml_ftable = initialize_HGML_func_table();
    struct nvshmemi_hggc_fn_table new_hggc_fn_table = initialize_HGGC_func_table();
    bootstrap_handle_t new_bootstrap_handle = initialize_bootstrap_handle();

    nvshmemi_mem_p2p_transport *transport;
    nvshmemi_hggc_syms = &new_hggc_fn_table;

    mpt = new Mock_nvshmemi_mem_p2p_transport();
    mnft = new Mock_hgml_function_table();
    mbh = new Mock_bootstrap_handle();
    mnvcft = new Mock_nvshmemi_hggc_fn_table();

    Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm *mnvsh =
        new Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm(&state);

    EXPECT_CALL(*mpt, nvshmemi_hgml_ftable_init(_, _))
        .WillOnce(DoAll(SetArgPointee<0>(dynamic_cast<hgml_function_table &>(new_hgml_ftable)),
                        Assign(&nvshmemi_boot_handle, new_bootstrap_handle), Return(0)));

    EXPECT_CALL(*mnft, hgmlInit()).WillOnce(Return(HGML_SUCCESS));

    EXPECT_CALL(*mnft, hgmlShutdown()).WillOnce(Return(HGML_SUCCESS));

    EXPECT_CALL(*mpt, hggcGetDeviceCount(_))
        .WillOnce(DoAll(SetArgPointee<0>(1), Return(hggcErrorInvalidValue)));

    EXPECT_CALL(*mbh, allgather(_, _, _, _)).WillOnce(Return(0));

    transport = nvshmemi_mem_p2p_transport::get_instance(state.mype, state.npes);

    // Assert

    EXPECT_EQ(0, transport->is_initialized());

    string abcd = "abc-";
    delete transport;
    deleteGlobalPtrs(abcd);
}

TEST(constructor_destructor_test, mem_transport_hgCtxGetDevice_fail) {
    state.mype = 0;
    state.npes = 100;

    struct hgml_function_table new_hgml_ftable = initialize_HGML_func_table();
    struct nvshmemi_hggc_fn_table new_hggc_fn_table = initialize_HGGC_func_table();
    bootstrap_handle_t new_bootstrap_handle = initialize_bootstrap_handle();

    nvshmemi_mem_p2p_transport *transport;
    nvshmemi_hggc_syms = &new_hggc_fn_table;

    mpt = new Mock_nvshmemi_mem_p2p_transport();
    mnft = new Mock_hgml_function_table();
    mbh = new Mock_bootstrap_handle();
    mnvcft = new Mock_nvshmemi_hggc_fn_table();

    Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm *mnvsh =
        new Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm(&state);

    EXPECT_CALL(*mpt, nvshmemi_hgml_ftable_init(_, _))
        .WillOnce(DoAll(SetArgPointee<0>(dynamic_cast<hgml_function_table &>(new_hgml_ftable)),
                        Assign(&nvshmemi_boot_handle, new_bootstrap_handle), Return(0)));

    EXPECT_CALL(*mnft, hgmlInit()).WillOnce(Return(HGML_SUCCESS));

    EXPECT_CALL(*mnft, hgmlShutdown()).WillOnce(Return(HGML_SUCCESS));

    EXPECT_CALL(*mpt, hggcGetDeviceCount(_))
        .WillOnce(DoAll(SetArgPointee<0>(1), Return(hggcSuccess)));

    EXPECT_CALL(*mnvcft, pfn_hgCtxGetDevice(_)).WillOnce(Return(HGGC_ERROR_INVALID_VALUE));  // 2

    EXPECT_CALL(*mbh, allgather(_, _, _, _)).WillOnce(Return(0));

    transport = nvshmemi_mem_p2p_transport::get_instance(state.mype, state.npes);

    // Act

    // Assert
    EXPECT_EQ(0, transport->is_initialized());

    delete transport;

    string abcd = "abcd";
    deleteGlobalPtrs(abcd);
}

TEST(constructor_destructor_test, mem_transport_hgDeviceGetFail) {
    // Arrange
    state.mype = 0;
    state.npes = 100;

    struct hgml_function_table new_hgml_ftable = initialize_HGML_func_table();
    struct nvshmemi_hggc_fn_table new_hggc_fn_table = initialize_HGGC_func_table();
    bootstrap_handle_t new_bootstrap_handle = initialize_bootstrap_handle();

    nvshmemi_mem_p2p_transport *transport;
    nvshmemi_hggc_syms = &new_hggc_fn_table;

    mpt = new Mock_nvshmemi_mem_p2p_transport();
    mnft = new Mock_hgml_function_table();
    mbh = new Mock_bootstrap_handle();
    mnvcft = new Mock_nvshmemi_hggc_fn_table();

    Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm *mnvsh =
        new Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm(&state);

    EXPECT_CALL(*mpt, nvshmemi_hgml_ftable_init(_, _))
        .WillOnce(DoAll(SetArgPointee<0>(dynamic_cast<hgml_function_table &>(new_hgml_ftable)),
                        Assign(&nvshmemi_boot_handle, new_bootstrap_handle), Return(0)));

    EXPECT_CALL(*mnft, hgmlInit()).WillOnce(Return(HGML_SUCCESS));

    EXPECT_CALL(*mnft, hgmlShutdown()).WillOnce(Return(HGML_SUCCESS));

    EXPECT_CALL(*mpt, hggcGetDeviceCount(_))
        .WillOnce(DoAll(SetArgPointee<0>(1), Return(hggcSuccess)));

    EXPECT_CALL(*mnvcft, pfn_hgCtxGetDevice(_)).WillOnce(Return(HGGC_SUCCESS));

    EXPECT_CALL(*mnvcft, pfn_hgDeviceGet(_, _)).WillOnce(Return(HGGC_ERROR_INVALID_VALUE));

    EXPECT_CALL(*mbh, allgather(_, _, _, _)).WillOnce(Return(0));

    transport = nvshmemi_mem_p2p_transport::get_instance(state.mype, state.npes);

    // Act

    // Assert
    EXPECT_EQ(0, transport->is_initialized());

    string abcd = "abcd";
    delete transport;
    deleteGlobalPtrs(abcd);
}

TEST(constructor_destructor_test, mem_transport_hgDeviceGetDeviceProperties) {
    // Arrange
    state.mype = 0;
    state.npes = 10;

    struct hgml_function_table new_hgml_ftable = initialize_HGML_func_table();
    struct nvshmemi_hggc_fn_table new_hggc_fn_table = initialize_HGGC_func_table();
    bootstrap_handle_t new_bootstrap_handle = initialize_bootstrap_handle();

    nvshmemi_mem_p2p_transport *transport;
    nvshmemi_hggc_syms = &new_hggc_fn_table;

    mpt = new Mock_nvshmemi_mem_p2p_transport();
    mnft = new Mock_hgml_function_table();
    mbh = new Mock_bootstrap_handle();
    mnvcft = new Mock_nvshmemi_hggc_fn_table();

    Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm *mnvsh =
        new Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm(&state);

    EXPECT_CALL(*mpt, nvshmemi_hgml_ftable_init(_, _))
        .WillOnce(DoAll(SetArgPointee<0>(dynamic_cast<hgml_function_table &>(new_hgml_ftable)),
                        Assign(&nvshmemi_boot_handle, new_bootstrap_handle), Return(0)));

    EXPECT_CALL(*mnft, hgmlInit()).WillOnce(Return(HGML_SUCCESS));

    EXPECT_CALL(*mpt, hggcGetDeviceCount(_))
        .WillOnce(DoAll(SetArgPointee<0>(1), Return(hggcSuccess)));

    EXPECT_CALL(*mnvcft, pfn_hgCtxGetDevice(_)).WillOnce(Return(HGGC_SUCCESS));

    EXPECT_CALL(*mnvcft, pfn_hgDeviceGet(_, _))
        .WillOnce(DoAll(SetArgPointee<0>(HGGC_SUCCESS), Return(HGGC_SUCCESS)));

    EXPECT_CALL(*mpt, hggcGetDeviceProperties(_, _)).WillRepeatedly(Return(hggcSuccess));

    EXPECT_CALL(*mbh, allgather(_, _, _, _)).WillOnce(Return(0));

    transport = nvshmemi_mem_p2p_transport::get_instance(state.mype, state.npes);

    // Act

    // Assert
    EXPECT_EQ(1, transport->is_initialized());

    string abcd = "abcd";
    delete transport;
    deleteGlobalPtrs(abcd);
}

TEST(constructor_destructor_test, mem_transport_hgDeviceGetDevicePropertiesFail) {
    // Arrange
    state.mype = 0;
    state.npes = 10;

    struct hgml_function_table new_hgml_ftable = initialize_HGML_func_table();
    struct nvshmemi_hggc_fn_table new_hggc_fn_table = initialize_HGGC_func_table();
    bootstrap_handle_t new_bootstrap_handle = initialize_bootstrap_handle();

    nvshmemi_mem_p2p_transport *transport;
    nvshmemi_hggc_syms = &new_hggc_fn_table;

    mpt = new Mock_nvshmemi_mem_p2p_transport();
    mnft = new Mock_hgml_function_table();
    mbh = new Mock_bootstrap_handle();
    mnvcft = new Mock_nvshmemi_hggc_fn_table();

    Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm *mnvsh =
        new Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm(&state);

    EXPECT_CALL(*mpt, nvshmemi_hgml_ftable_init(_, _))
        .WillOnce(DoAll(SetArgPointee<0>(dynamic_cast<hgml_function_table &>(new_hgml_ftable)),
                        Assign(&nvshmemi_boot_handle, new_bootstrap_handle), Return(0)));

    EXPECT_CALL(*mnft, hgmlInit()).WillOnce(Return(HGML_SUCCESS));

    EXPECT_CALL(*mpt, hggcGetDeviceCount(_))
        .WillOnce(DoAll(SetArgPointee<0>(1), Return(hggcSuccess)));

    EXPECT_CALL(*mnvcft, pfn_hgCtxGetDevice(_)).WillOnce(Return(HGGC_SUCCESS));

    EXPECT_CALL(*mnvcft, pfn_hgDeviceGet(_, _))
        .WillOnce(DoAll(SetArgPointee<0>(HGGC_SUCCESS), Return(HGGC_SUCCESS)));

    EXPECT_CALL(*mpt, hggcGetDeviceProperties(_, _))
        .WillRepeatedly(Return(hggcErrorHggcrtUnloading));

    EXPECT_CALL(*mbh, allgather(_, _, _, _)).WillOnce(Return(0));

    transport = nvshmemi_mem_p2p_transport::get_instance(state.mype, state.npes);

    // Act

    // Assert
    EXPECT_EQ(1, transport->is_initialized());

    string abcd = "abcd";
    delete transport;
    deleteGlobalPtrs(abcd);
}

TEST(constructor_destructor_test, mem_transport_discoverHgmlDeviceProps) {
    // Arrange
    state.mype = 0;
    state.npes = 10;

    nvshmemi_hggc_driver_version = 12040;

    struct hgml_function_table new_hgml_ftable = initialize_HGML_func_table();
    struct nvshmemi_hggc_fn_table new_hggc_fn_table = initialize_HGGC_func_table();
    bootstrap_handle_t new_bootstrap_handle = initialize_bootstrap_handle();
    struct hggcDeviceProp prop;
    prop.major = 9;

    nvshmemi_mem_p2p_transport *transport;
    nvshmemi_hggc_syms = &new_hggc_fn_table;

    mpt = new Mock_nvshmemi_mem_p2p_transport();
    mnft = new Mock_hgml_function_table();
    mbh = new Mock_bootstrap_handle();
    mnvcft = new Mock_nvshmemi_hggc_fn_table();

    Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm *mnvsh =
        new Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm(&state);

    EXPECT_CALL(*mpt, nvshmemi_hgml_ftable_init(_, _))
        .WillOnce(DoAll(SetArgPointee<0>(dynamic_cast<hgml_function_table &>(new_hgml_ftable)),
                        Assign(&nvshmemi_boot_handle, new_bootstrap_handle), Return(0)));

    EXPECT_CALL(*mnft, hgmlInit()).WillOnce(Return(HGML_SUCCESS));

    EXPECT_CALL(*mnft, hgmlDeviceGetHandleByPciBusId(_, _)).WillOnce(Return(HGML_SUCCESS));

    EXPECT_CALL(*mnft, hgmlDeviceGetGpuFabricInfoV(_, _)).WillOnce(Return(HGML_SUCCESS));

    EXPECT_CALL(*mnvcft, pfn_hgDeviceGetAttribute(_, _, _)).WillOnce(Return(HGGC_SUCCESS));

    EXPECT_CALL(*mpt, hggcGetDeviceCount(_))
        .WillOnce(DoAll(SetArgPointee<0>(1), Return(hggcSuccess)));

    EXPECT_CALL(*mnvcft, pfn_hgCtxGetDevice(_)).WillOnce(Return(HGGC_SUCCESS));

    EXPECT_CALL(*mnvcft, pfn_hgDeviceGet(_, _))
        .WillOnce(DoAll(SetArgPointee<0>(HGGC_SUCCESS), Return(HGGC_SUCCESS)));

    EXPECT_CALL(*mpt, hggcGetDeviceProperties(_, _))
        .WillOnce(DoAll(SetArgPointee<0>(prop), Return(hggcSuccess)));

    EXPECT_CALL(*mbh, allgather(_, _, _, _)).WillRepeatedly(Return(0));

    transport = nvshmemi_mem_p2p_transport::get_instance(state.mype, state.npes);

    // Act

    // Assert
    EXPECT_EQ(1, transport->is_initialized());

    string abcd = "abcd";
    delete transport;
    deleteGlobalPtrs(abcd);
}

TEST(constructor_destructor_test, mem_transport_HgmlDeviceProps_PciBusIdFail) {
    // Arrange
    state.mype = 0;
    state.npes = 1;

    nvshmemi_hggc_driver_version = 12040;

    struct hgml_function_table new_hgml_ftable = initialize_HGML_func_table();
    struct nvshmemi_hggc_fn_table new_hggc_fn_table = initialize_HGGC_func_table();
    bootstrap_handle_t new_bootstrap_handle = initialize_bootstrap_handle();
    struct hggcDeviceProp prop;
    prop.major = 9;

    nvshmemi_mem_p2p_transport *transport;
    nvshmemi_hggc_syms = &new_hggc_fn_table;

    mpt = new Mock_nvshmemi_mem_p2p_transport();
    mnft = new Mock_hgml_function_table();
    mbh = new Mock_bootstrap_handle();
    mnvcft = new Mock_nvshmemi_hggc_fn_table();

    Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm *mnvsh =
        new Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm(&state);

    EXPECT_CALL(*mpt, nvshmemi_hgml_ftable_init(_, _))
        .WillOnce(DoAll(SetArgPointee<0>(dynamic_cast<hgml_function_table &>(new_hgml_ftable)),
                        Assign(&nvshmemi_boot_handle, new_bootstrap_handle), Return(0)));

    EXPECT_CALL(*mnft, hgmlInit()).WillOnce(Return(HGML_SUCCESS));

    EXPECT_CALL(*mnft, hgmlShutdown()).WillRepeatedly(Return(HGML_SUCCESS));

    EXPECT_CALL(*mnft, hgmlDeviceGetHandleByPciBusId(_, _))
        .WillOnce(Return(HGML_ERROR_INSUFFICIENT_SIZE));

    EXPECT_CALL(*mpt, hggcGetDeviceCount(_))
        .WillOnce(DoAll(SetArgPointee<0>(1), Return(hggcSuccess)));

    EXPECT_CALL(*mnvcft, pfn_hgCtxGetDevice(_)).WillOnce(Return(HGGC_SUCCESS));

    EXPECT_CALL(*mnvcft, pfn_hgDeviceGet(_, _))
        .WillOnce(DoAll(SetArgPointee<0>(HGGC_SUCCESS), Return(HGGC_SUCCESS)));

    EXPECT_CALL(*mpt, hggcGetDeviceProperties(_, _))
        .WillOnce(DoAll(SetArgPointee<0>(prop), Return(hggcSuccess)));

    EXPECT_CALL(*mbh, allgather(_, _, _, _)).WillRepeatedly(Return(0));

    transport = nvshmemi_mem_p2p_transport::get_instance(state.mype, state.npes);

    // Act

    // Assert
    EXPECT_EQ(1, transport->is_initialized());

    string abcd = "abcd";
    delete transport;
    deleteGlobalPtrs(abcd);
}

TEST(constructor_destructor_test, mem_transport_HgmlDeviceProps_InfoVNull) {
    // Arrange
    state.mype = 0;
    state.npes = 10;

    nvshmemi_hggc_driver_version = 12040;

    struct hgml_function_table new_hgml_ftable = {
        .hgmlInit_v2 = &hgmlInit,
        .hgmlShutdown = &hgmlShutdown,
        .hgmlDeviceGetHandleByPciBusId = &hgmlDeviceGetHandleByPciBusId,
        .hgmlDeviceGetP2PStatus = NULL,
        .hgmlDeviceGetGpuFabricInfoV = NULL};
    struct nvshmemi_hggc_fn_table new_hggc_fn_table = initialize_HGGC_func_table();
    bootstrap_handle_t new_bootstrap_handle = initialize_bootstrap_handle();
    struct hggcDeviceProp prop;
    prop.major = 9;

    nvshmemi_mem_p2p_transport *transport;
    nvshmemi_hggc_syms = &new_hggc_fn_table;

    mpt = new Mock_nvshmemi_mem_p2p_transport();
    mnft = new Mock_hgml_function_table();
    mbh = new Mock_bootstrap_handle();
    mnvcft = new Mock_nvshmemi_hggc_fn_table();

    Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm *mnvsh =
        new Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm(&state);

    EXPECT_CALL(*mpt, nvshmemi_hgml_ftable_init(_, _))
        .WillOnce(DoAll(SetArgPointee<0>(dynamic_cast<hgml_function_table &>(new_hgml_ftable)),
                        Assign(&nvshmemi_boot_handle, new_bootstrap_handle), Return(0)));

    EXPECT_CALL(*mnft, hgmlInit()).WillOnce(Return(HGML_SUCCESS));

    EXPECT_CALL(*mnft, hgmlShutdown()).WillRepeatedly(Return(HGML_SUCCESS));

    EXPECT_CALL(*mnft, hgmlDeviceGetHandleByPciBusId(_, _))
        .WillOnce(Return(HGML_ERROR_INSUFFICIENT_SIZE));

    EXPECT_CALL(*mpt, hggcGetDeviceCount(_))
        .WillOnce(DoAll(SetArgPointee<0>(1), Return(hggcSuccess)));

    EXPECT_CALL(*mnvcft, pfn_hgCtxGetDevice(_)).WillOnce(Return(HGGC_SUCCESS));

    EXPECT_CALL(*mnvcft, pfn_hgDeviceGet(_, _))
        .WillOnce(DoAll(SetArgPointee<0>(HGGC_SUCCESS), Return(HGGC_SUCCESS)));

    EXPECT_CALL(*mpt, hggcGetDeviceProperties(_, _))
        .WillOnce(DoAll(SetArgPointee<0>(prop), Return(hggcSuccess)));

    EXPECT_CALL(*mbh, allgather(_, _, _, _)).WillRepeatedly(Return(0));

    transport = nvshmemi_mem_p2p_transport::get_instance(state.mype, state.npes);

    // Act

    // Assert
    EXPECT_EQ(1, transport->is_initialized());

    string abcd = "abcd";
    delete transport;
    deleteGlobalPtrs(abcd);
}

TEST(constructor_destructor_test, mem_transport_HgmlDeviceProps_InfoVFail) {
    // Arrange
    state.mype = 0;
    state.npes = 10;

    nvshmemi_hggc_driver_version = 12040;

    struct hgml_function_table new_hgml_ftable = initialize_HGML_func_table();
    struct nvshmemi_hggc_fn_table new_hggc_fn_table = initialize_HGGC_func_table();
    bootstrap_handle_t new_bootstrap_handle = initialize_bootstrap_handle();

    struct hggcDeviceProp prop;
    prop.major = 9;

    nvshmemi_mem_p2p_transport *transport;
    nvshmemi_hggc_syms = &new_hggc_fn_table;

    mpt = new Mock_nvshmemi_mem_p2p_transport();
    mnft = new Mock_hgml_function_table();
    mbh = new Mock_bootstrap_handle();
    mnvcft = new Mock_nvshmemi_hggc_fn_table();

    Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm *mnvsh =
        new Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm(&state);

    EXPECT_CALL(*mpt, nvshmemi_hgml_ftable_init(_, _))
        .WillOnce(DoAll(SetArgPointee<0>(dynamic_cast<hgml_function_table &>(new_hgml_ftable)),
                        Assign(&nvshmemi_boot_handle, new_bootstrap_handle), Return(0)));

    EXPECT_CALL(*mnft, hgmlInit()).WillOnce(Return(HGML_SUCCESS));

    EXPECT_CALL(*mnft, hgmlShutdown()).WillRepeatedly(Return(HGML_SUCCESS));

    EXPECT_CALL(*mnft, hgmlDeviceGetHandleByPciBusId(_, _)).WillOnce(Return(HGML_SUCCESS));

    EXPECT_CALL(*mnft, hgmlDeviceGetGpuFabricInfoV(_, _))
        .WillOnce(Return(HGML_ERROR_INSUFFICIENT_SIZE));

    EXPECT_CALL(*mpt, hggcGetDeviceCount(_))
        .WillOnce(DoAll(SetArgPointee<0>(1), Return(hggcSuccess)));

    EXPECT_CALL(*mnvcft, pfn_hgCtxGetDevice(_)).WillOnce(Return(HGGC_SUCCESS));

    EXPECT_CALL(*mnvcft, pfn_hgDeviceGet(_, _))
        .WillOnce(DoAll(SetArgPointee<0>(HGGC_SUCCESS), Return(HGGC_SUCCESS)));

    EXPECT_CALL(*mpt, hggcGetDeviceProperties(_, _))
        .WillOnce(DoAll(SetArgPointee<0>(prop), Return(hggcSuccess)));

    EXPECT_CALL(*mbh, allgather(_, _, _, _)).WillRepeatedly(Return(0));

    transport = nvshmemi_mem_p2p_transport::get_instance(state.mype, state.npes);

    // Act

    // Assert
    EXPECT_EQ(1, transport->is_initialized());

    string abcd = "abcd";
    delete transport;
    deleteGlobalPtrs(abcd);
}

TEST(constructor_destructor_test, mem_transport_HgmlDeviceProps_MNNVLSupport) {
    state.mype = 0;
    state.npes = 1;

    nvshmemi_hggc_driver_version = 12040;

    struct hgml_function_table new_hgml_ftable = initialize_HGML_func_table();
    struct nvshmemi_hggc_fn_table new_hggc_fn_table = initialize_HGGC_func_table();
    bootstrap_handle_t new_bootstrap_handle = initialize_bootstrap_handle();

    struct hggcDeviceProp prop;
    prop.major = 9;

    hgmlGpuFabricState_t st = 4;
    hgmlGpuFabricInfoV_t nvgfi;

    nvgfi.state = st;
    nvgfi.clusterUuid[0] = 'A';

    nvshmemi_mem_p2p_transport *transport;
    nvshmemi_hggc_syms = &new_hggc_fn_table;

    mpt = new Mock_nvshmemi_mem_p2p_transport();
    mnft = new Mock_hgml_function_table();
    mbh = new Mock_bootstrap_handle();
    mnvcft = new Mock_nvshmemi_hggc_fn_table();

    Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm *mnvsh =
        new Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm(&state);

    EXPECT_CALL(*mpt, nvshmemi_hgml_ftable_init(_, _))
        .WillOnce(DoAll(SetArgPointee<0>(dynamic_cast<hgml_function_table &>(new_hgml_ftable)),
                        Assign(&nvshmemi_boot_handle, new_bootstrap_handle), Return(0)));

    EXPECT_CALL(*mnft, hgmlInit()).WillOnce(Return(HGML_SUCCESS));

    EXPECT_CALL(*mnft, hgmlDeviceGetHandleByPciBusId(_, _)).WillOnce(Return(HGML_SUCCESS));

    EXPECT_CALL(*mnft, hgmlDeviceGetGpuFabricInfoV(_, _))
        .WillOnce(DoAll(SetArgPointee<1>(nvgfi), Return(HGML_SUCCESS)));

    EXPECT_CALL(*mpt, hggcGetDeviceCount(_))
        .WillOnce(DoAll(SetArgPointee<0>(1), Return(hggcSuccess)));

    EXPECT_CALL(*mnvcft, pfn_hgCtxGetDevice(_)).WillOnce(Return(HGGC_SUCCESS));

    EXPECT_CALL(*mnvcft, pfn_hgDeviceGet(_, _)).WillOnce(Return(HGGC_SUCCESS));

    EXPECT_CALL(*mnvcft, pfn_hgDeviceGetAttribute(_, _, _))
        .WillOnce(DoAll(SetArgPointee<0>(1), Assign(&state.npes, 0), Return(HGGC_SUCCESS)));

    EXPECT_CALL(*mpt, hggcGetDeviceProperties(_, _))
        .WillOnce(DoAll(SetArgPointee<0>(prop), Return(hggcSuccess)));

    EXPECT_CALL(*mbh, allgather(_, _, _, _)).WillOnce(Return(0)).WillOnce(Return(0));

    transport = nvshmemi_mem_p2p_transport::get_instance(state.mype, state.npes);
    int result = transport->is_initialized();

    // Act

    // Assert
    EXPECT_EQ(result, 1);

    delete transport;
    string abcd = "abcd";
    deleteGlobalPtrs(abcd);
}

TEST(create_proc_map_tests, successful) {
    // Arrange
    state.mype = 0;
    state.npes = 100;

    nvshmemi_hggc_driver_version = 12039;

    struct hgml_function_table new_hgml_ftable = initialize_HGML_func_table();
    struct nvshmemi_hggc_fn_table new_hggc_fn_table = initialize_HGGC_func_table();
    bootstrap_handle_t new_bootstrap_handle = initialize_bootstrap_handle();

    nvshmemi_mem_p2p_transport *transport;
    nvshmemi_hggc_syms = &new_hggc_fn_table;

    mpt = new Mock_nvshmemi_mem_p2p_transport();
    mnft = new Mock_hgml_function_table();
    mbh = new Mock_bootstrap_handle();
    mnvcft = new Mock_nvshmemi_hggc_fn_table();

    Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm *mnvsh =
        new Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm(&state);

    EXPECT_CALL(*mpt, nvshmemi_hgml_ftable_init(_, _))
        .WillOnce(DoAll(SetArgPointee<0>(dynamic_cast<hgml_function_table &>(new_hgml_ftable)),
                        Assign(&nvshmemi_boot_handle, new_bootstrap_handle), Return(0)));

    EXPECT_CALL(*mnft, hgmlInit()).WillOnce(Return(HGML_SUCCESS));

    EXPECT_CALL(*mpt, hggcGetDeviceCount(_))
        .WillOnce(DoAll(SetArgPointee<0>(1), Return(hggcSuccess)));

    EXPECT_CALL(*mnvcft, pfn_hgCtxGetDevice(_)).WillOnce(Return(HGGC_SUCCESS));

    EXPECT_CALL(*mnvcft, pfn_hgDeviceGet(_, _)).WillOnce(DoAll(Return(HGGC_SUCCESS)));

    EXPECT_CALL(*mpt, hggcGetDeviceProperties(_, _)).WillOnce(Return(hggcSuccess));

    EXPECT_CALL(*mbh, allgather(_, _, _, _)).WillRepeatedly(Return(NVSHMEMX_SUCCESS));

    transport = nvshmemi_mem_p2p_transport::get_instance(state.mype, state.npes);

    // Act
    int proc_map_status = transport->create_proc_map(*mnvsh);

    // Assert
    EXPECT_EQ(proc_map_status, 0);

    delete transport;
    string abcd = "abcd";
    deleteGlobalPtrs(abcd);
}

TEST(create_proc_map_tests, allgatherFailure) {
    // Arrange
    state.mype = 0;
    state.npes = 100;

    nvshmemi_hggc_driver_version = 12039;

    struct hgml_function_table new_hgml_ftable = initialize_HGML_func_table();
    struct nvshmemi_hggc_fn_table new_hggc_fn_table = initialize_HGGC_func_table();
    bootstrap_handle_t new_bootstrap_handle = initialize_bootstrap_handle();

    nvshmemi_mem_p2p_transport *transport;
    nvshmemi_hggc_syms = &new_hggc_fn_table;

    mpt = new Mock_nvshmemi_mem_p2p_transport();
    mnft = new Mock_hgml_function_table();
    mbh = new Mock_bootstrap_handle();
    mnvcft = new Mock_nvshmemi_hggc_fn_table();

    Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm *mnvsh =
        new Mock_nvshmemi_symmetric_heap_vidmem_dynamic_vmm(&state);

    EXPECT_CALL(*mpt, nvshmemi_hgml_ftable_init(_, _))
        .WillOnce(DoAll(SetArgPointee<0>(dynamic_cast<hgml_function_table &>(new_hgml_ftable)),
                        Assign(&nvshmemi_boot_handle, new_bootstrap_handle), Return(0)));

    EXPECT_CALL(*mnft, hgmlInit()).WillOnce(Return(HGML_SUCCESS));

    EXPECT_CALL(*mnft, hgmlShutdown()).WillRepeatedly(Return(HGML_SUCCESS));

    EXPECT_CALL(*mpt, hggcGetDeviceCount(_))
        .WillOnce(DoAll(SetArgPointee<0>(1), Return(hggcSuccess)));

    EXPECT_CALL(*mnvcft, pfn_hgCtxGetDevice(_)).WillOnce(Return(HGGC_SUCCESS));

    EXPECT_CALL(*mnvcft, pfn_hgDeviceGet(_, _)).WillOnce(DoAll(Return(HGGC_SUCCESS)));

    EXPECT_CALL(*mpt, hggcGetDeviceProperties(_, _)).WillOnce(Return(hggcSuccess));

    EXPECT_CALL(*mbh, allgather(_, _, _, _)).WillRepeatedly(Return(NVSHMEMX_ERROR_INVALID_VALUE));

    transport = nvshmemi_mem_p2p_transport::get_instance(state.mype, state.npes);

    // Act
    int proc_map_status = transport->create_proc_map(*mnvsh);

    // Assert
    EXPECT_EQ(proc_map_status, 7);

    string abcd = "abcd";
    delete transport;
    deleteGlobalPtrs(abcd);
}

int main(int argc, char **argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
