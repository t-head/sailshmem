/*
 * Copyright (c) 2016-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#include <hggc.h>                                                          // for HGdevice
#include <hggc_runtime.h>                                                  // for hggcG...
#include <ext/alloc_traits.h>                                              // for __all...
#include <hgml.h>                                                          // for HGML_...
#include <stdint.h>                                                        // for uint64_t
#include <stdio.h>                                                         // for NULL
#include <stdlib.h>                                                        // for malloc
#include <string.h>                                                        // for memcmp
#include <unistd.h>                                                        // for pid_t
#include <map>                                                             // for map
#include <memory>                                                          // for alloc...
#include <vector>                                                          // for vector
#include "internal/host_transport/hggcwrap.h"                              // for HGPFN
#include "non_abi/nvshmemx_error.h"                                        // for NVSHM...
#include "internal/host/debug.h"                                           // for INFO
#include "internal/host/nvshmem_internal.h"                                // for nvshm...
#include "internal/host/nvshmemi_symmetric_heap.hpp"                       // for nvshm...
#include "internal/host/nvshmemi_mem_transport.hpp"                        // for nvshm...
#include "internal/host/nvshmemi_types.h"                                  // for nvshm...
#include "internal/host/util.h"                                            // for NVSHM...
#include "internal/bootstrap_host_transport/nvshmemi_bootstrap_defines.h"  // for nvshm...
#include "internal/host_transport/nvshmemi_transport_defines.h"            // for nvshm...
#include "internal/host_transport/transport.h"                             // for nvshm...
#include "non_abi/nvshmem_build_options.h"                                 // for NVSHM...

// Static member variable definitions (only the ones not defined elsewhere)
void *nvshmemi_mem_p2p_transport::hgml_handle_ = nullptr;
struct hgml_function_table nvshmemi_mem_p2p_transport::hgml_ftable_;

/**
 * nvshmemi_mem_p2p_transport specific functions
 */

// Static wrapper function for atexit that matches the expected signature
void nvshmemi_mem_p2p_transport::nvshmemi_hgml_ftable_fini_wrapper(void) {
    nvshmemi_hgml_ftable_fini(&hgml_ftable_, &hgml_handle_);
}

void nvshmemi_mem_p2p_transport::print_mem_handle(int pe_id, int transport_idx,
                                                  nvshmemi_symmetric_heap &obj) {
    int i = pe_id;
    int j = transport_idx;
    nvshmemi_state_t *state = obj.get_state();
    char *hex =
        nvshmemu_hexdump(&obj.p2p_handles_.back()[i * state->num_initialized_transports + j],
                         sizeof(HGipcMemHandle));
    INFO(NVSHMEM_INIT, "[%d] hgIpcOpenMemHandle fromhandle 0x%s", state->mype, hex);
    NVSHMEMU_HOST_PTR_FREE(hex);
    INFO(NVSHMEM_INIT, "[%d] hgIpcOpenMemHandle tobuf %p", state->mype,
         *(obj.peer_heap_base_p2p_ + i));
}

int nvshmemi_mem_p2p_transport::create_proc_map(nvshmemi_symmetric_heap &obj) {
    pid_t pid = 0;
    pid_t *peer_pids = NULL;
    pid = getpid();
    int status = 0;
    if (proc_map_.size() > 0) {
        return 0;
    }
    peer_pids = (pid_t *)std::malloc(sizeof(pid_t) * obj.get_state()->npes);
    status = nvshmemi_boot_handle.allgather((void *)&pid, (void *)peer_pids, sizeof(pid_t),
                                            &nvshmemi_boot_handle);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "allgather of pids failed \n");

    NVSHMEMU_FOR_EACH(pe, obj.get_state()->npes) {
        NVSHMEMU_FOR_EACH_IF(
            j, obj.get_state()->num_initialized_transports,
            (NVSHMEMU_IS_BIT_SET(obj.get_state()->transport_bitmap, j) &&
             (obj.get_state()->transports[j]->cap[pe] & NVSHMEM_TRANSPORT_CAP_MAP)),
            { proc_map_[peer_pids[pe]] = pe; });
    }

    INFO(NVSHMEM_MEM, "I am connected to %lu p2p processes (including myself)", proc_map_.size());
out:
    NVSHMEMU_HOST_PTR_FREE(peer_pids);
    return (status);
}

/* Self-check that FABRIC handles can be exported & imported via IMEX. */
bool nvshmemi_mem_p2p_transport::check_imex_fabric_support(int device_id) {
    HGmemAllocationProp prop = {};
    HGmemGenericAllocationHandle test_handle = 0;
    HGmemGenericAllocationHandle imported_handle = 0;
    size_t granularity = 0;
    char shareable_handle[64] = {0};
    bool created = false;
    bool imported = false;
    HGresult err = HGGC_SUCCESS;

    prop.type = HG_MEM_ALLOCATION_TYPE_PINNED;
    prop.location.type = HG_MEM_LOCATION_TYPE_DEVICE;
    prop.location.id = device_id;
    prop.requestedHandleTypes =
        static_cast<HGmemAllocationHandleType>(HG_MEM_HANDLE_TYPE_FABRIC);
    prop.allocFlags.gpuDirectRDMACapable = 1;

    err = HGPFN(nvshmemi_hggc_syms,
                hgMemGetAllocationGranularity(&granularity, &prop,
                                              HG_MEM_ALLOC_GRANULARITY_RECOMMENDED));
    if (err != HGGC_SUCCESS || granularity == 0) return false;

    err = HGPFN(nvshmemi_hggc_syms,
                hgMemCreate(&test_handle, granularity,
                            (const HGmemAllocationProp *)&prop, 0));
    if (err != HGGC_SUCCESS) return false;
    created = true;

    err = HGPFN(nvshmemi_hggc_syms,
                hgMemExportToShareableHandle(
                    (void *)shareable_handle, test_handle,
                    static_cast<HGmemAllocationHandleType>(HG_MEM_HANDLE_TYPE_FABRIC), 0));
    if (err != HGGC_SUCCESS) goto cleanup;

    err = HGPFN(nvshmemi_hggc_syms,
                hgMemImportFromShareableHandle(
                    &imported_handle, (void *)shareable_handle,
                    static_cast<HGmemAllocationHandleType>(HG_MEM_HANDLE_TYPE_FABRIC)));
    if (err != HGGC_SUCCESS) goto cleanup;
    imported = true;

cleanup:
    if (imported) HGPFN(nvshmemi_hggc_syms, hgMemRelease(imported_handle));
    if (created) HGPFN(nvshmemi_hggc_syms, hgMemRelease(test_handle));
    return (err == HGGC_SUCCESS);
}

nvshmemi_mem_p2p_transport::nvshmemi_mem_p2p_transport(int mype, int npes) {
    int status = 0;
    int hgml_status = 0;
    int device_id = -1;
    int ndev;
    int nbytes = 0;
    HGdevice hgdevice;
    HGdevice *hgdev = NULL;
    char pcie_bdf[NVSHMEM_PCIE_BDF_BUFFER_LEN] = {0};
    bool *peer_error_status = NULL;

    errored_on_initialization_ =
        true; /* By default, p2p is not initialized, so some features may be disabled */

    nvshmemi_nvls_connected_pes_.resize(npes,0); //this is a bitmap
    nvshmemi_nvl_connected_pes_.resize(npes,0);
    nvshmemi_handle_accessible_pes_.resize(npes,0);
    hggcDeviceProp prop;
    int flag = false;
    hgmlDevice_t local_device;
    hgmlGpuFabricInfo_t fabricInfo = {}, fabricInfo1 = {}, fabricInfo2 = {};
    hgmlPlatformInfo_t platformInfo = {}, platformInfo1 = {}, platformInfo2 = {};
    const unsigned char zero[HGML_GPU_FABRIC_UUID_LEN] = {0};
    hgmlGpuFabricInfo_t *pe_fabricInfo = nullptr;
    std::vector<hgmlPlatformInfo_t> pe_platformInfo;

    /* start HGML Library */
    if (hgml_handle_ == nullptr) {
        hgml_status = nvshmemi_hgml_ftable_init(&hgml_ftable_, &hgml_handle_);
        if (hgml_status != HGML_SUCCESS) {
            status = NVSHMEMX_ERROR_INTERNAL;
            INFO(NVSHMEM_MEM, "Unable to open HGML. Some features will be disabled.");
            goto out;
        }

        hgml_status = hgml_ftable_.hgmlInit();
        if (hgml_status != HGML_SUCCESS) {
            status = NVSHMEMX_ERROR_INTERNAL;
            INFO(NVSHMEM_MEM, "Unable to initialize HGML. Some features will be disabled. %d",
                 hgml_status);
            goto out;
        }
        atexit(nvshmemi_hgml_ftable_fini_wrapper);
    }

    /* Discover hgdevice instance and device ID */
    status = hggcGetDeviceCount(&ndev);
    NVSHMEMI_NE_ERROR_JMP(status, HGGC_SUCCESS, NVSHMEMX_ERROR_INTERNAL, out,
                          "hggcGetDeviceCount failed \n");

    status = HGPFN(nvshmemi_hggc_syms, hgCtxGetDevice(&hgdevice));
    NVSHMEMI_HG_NE_ERROR_JMP(nvshmemi_hggc_syms, status, HGGC_SUCCESS, NVSHMEMX_ERROR_INTERNAL, out,
                          "hgCtxGetDevice failed \n");

    hgdev = (HGdevice *)std::malloc(sizeof(HGdevice) * ndev);
    NVSHMEMI_NULL_ERROR_JMP(hgdev, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "hgdev array allocation failed \n");

    NVSHMEMU_FOR_EACH(i, ndev) {
        status = HGPFN(nvshmemi_hggc_syms, hgDeviceGet(&hgdev[i], i));
        NVSHMEMI_HG_NE_ERROR_JMP(nvshmemi_hggc_syms, status, HGGC_SUCCESS, NVSHMEMX_ERROR_INTERNAL, out,
                              "hgDeviceGet failed \n");
        if (hgdev[i] == hgdevice) {
            device_id = i;
            hggcDeviceProp prop;
            status = hggcGetDeviceProperties(&prop, i);
            NVSHMEMI_NE_ERROR_JMP(status, HGGC_SUCCESS, NVSHMEMX_ERROR_INTERNAL, out,
                                  "hggcGetDeviceProperties failed \n");
            nbytes = snprintf(pcie_bdf, NVSHMEM_PCIE_BDF_BUFFER_LEN, "%x:%x:%x.0", prop.pciDomainID,
                              prop.pciBusID, prop.pciDeviceID);
            if (nbytes < 0 || nbytes > NVSHMEM_PCIE_BDF_BUFFER_LEN) {
                status = NVSHMEMX_ERROR_INTERNAL;
                NVSHMEMI_ERROR_JMP(nbytes, NVSHMEMX_ERROR_INTERNAL, out,
                                   "Unable to set device pcie bdf for our local device.\n");
            }
        }
    }

    /* For the assigned device_id, discover hgmlDevice properties */
    hggcGetDeviceProperties(&prop, device_id);
    if (nvshmemi_hggc_driver_version >= 12040 && get_hggc_comp_cap() >= 89 &&
        !nvshmemi_options.DISABLE_MNNVL) {
        hgml_status = hgml_ftable_.hgmlDeviceGetHandleByPciBusId(pcie_bdf, &local_device);
        NVSHMEMI_NE_ERROR_JMP(hgml_status, HGML_SUCCESS, NVSHMEMX_ERROR_INTERNAL, out,
                              "hgmlDeviceGetHandleByPciBusId failed \n");

        /* Some platforms with older driver may not support this API, so bypass MNNVL discovery */
        if (hgml_ftable_.hgmlDeviceGetGpuFabricInfo == NULL) {
            INFO(NVSHMEM_INIT,
                 "hgmlDeviceGetGpuFabricInfo not found. Detection of MNNVL environment will not "
                 "be attempted\n");
            status |= NVSHMEMX_SUCCESS;
            goto out;
        }

        hgml_status = hgml_ftable_.hgmlDeviceGetGpuFabricInfo(local_device, &fabricInfo);
        NVSHMEMI_NE_ERROR_JMP(hgml_status, HGML_SUCCESS, NVSHMEMX_ERROR_INTERNAL, out,
                              "hgmlDeviceGetGpuFabricInfo() failed... Detection of MNNVL "
                              "environment will not be attempted");
        if (nvshmemi_options.MNNVL_UUID_provided) {
            unsigned long temp_uuid0 = (unsigned long)nvshmemi_options.MNNVL_UUID;
            unsigned long temp_uuid1 = (unsigned long)nvshmemi_options.MNNVL_UUID;
            memcpy(fabricInfo.clusterUuid, &temp_uuid0, sizeof(temp_uuid0));
            memcpy(fabricInfo.clusterUuid + sizeof(temp_uuid0), &temp_uuid1, sizeof(temp_uuid1));
        }
        if (nvshmemi_options.CLIQUE_ID_provided) fabricInfo.cliqueId = nvshmemi_options.CLIQUE_ID;

        pe_fabricInfo = (hgmlGpuFabricInfo_t *)std::malloc(sizeof(hgmlGpuFabricInfo_t) * npes);
        NVSHMEMI_NULL_ERROR_JMP(pe_fabricInfo, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                                "pe_fabricInfo array allocation failed\n");

        if (nvshmemi_options.MNNVL_OVERRIDE_MC_CLIQUE_ID) {
            // Override the cliqueId to use rackIDs to determine NVLink domain
            if (hgml_ftable_.hgmlDeviceGetPlatformInfo == nullptr) {
                NVSHMEMI_ERROR_PRINT("hgmlDeviceGetPlatformInfo not found. Override of cliqueId will not be "
                     "attempted\n");
                status = NVSHMEMX_ERROR_INTERNAL;
                goto out;
            }

            pe_platformInfo.resize(npes);

            hgml_status = hgml_ftable_.hgmlDeviceGetPlatformInfo(local_device, &platformInfo);
            NVSHMEMI_NE_ERROR_JMP(hgml_status, HGML_SUCCESS, NVSHMEMX_ERROR_INTERNAL, out,
                                  "hgmlDeviceGetPlatformInfo failed \n");

            pe_platformInfo[mype] = platformInfo;

            status = nvshmemi_boot_handle.allgather((void *)&platformInfo, (void *)pe_platformInfo.data(),
                                                    sizeof(hgmlPlatformInfo_t), &nvshmemi_boot_handle);
            NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                  "allgather of pe_platformInfo failed \n");
            platformInfo1 = pe_platformInfo[mype];
        }

        pe_fabricInfo[mype] = fabricInfo;
        status =
            nvshmemi_boot_handle.allgather((void *)&fabricInfo, (void *)pe_fabricInfo,
                                           sizeof(hgmlGpuFabricInfo_t), &nvshmemi_boot_handle);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                              "allgather of pe_fabricInfo failed \n");

        nvshmemi_has_mnnvl_fabric_ = 1;
        HGPFN(nvshmemi_hggc_syms,
              hgDeviceGetAttribute(
                  &flag,
                  static_cast<HGdevice_attribute>(HG_DEVICE_ATTRIBUTE_HANDLE_TYPE_FABRIC_SUPPORTED),
                  device_id));
        if (!flag) nvshmemi_has_mnnvl_fabric_ = 0;

        fabricInfo1 = pe_fabricInfo[mype];
        if (nvshmemi_options.MNNVL_FORCE_USE == 0 &&
            (fabricInfo1.state < HGML_GPU_FABRIC_STATE_COMPLETED ||
            memcmp(fabricInfo1.clusterUuid, zero, HGML_GPU_FABRIC_UUID_LEN) == 0))
            nvshmemi_has_mnnvl_fabric_ = 0;

        /* IMEX self-check: verify FABRIC handle export/import works locally. */
        if (nvshmemi_options.MNNVL_FORCE_USE == 0 &&
            nvshmemi_has_mnnvl_fabric_ && flag &&
            !nvshmemi_options.CUMEM_HANDLE_TYPE_provided) {
            if (!check_imex_fabric_support(device_id)) {
                if (npes > nvshmemi_boot_handle.npes_node) {
                    WARN("MNNVL is available but IMEX is not working. Set "
                         "NVSHMEM_DISABLE_MNNVL=1 to ignore.");
                    status = NVSHMEMX_ERROR_INTERNAL;
                    goto out;
                } else {
                    WARN("IMEX unavailable, falling back to POSIX FD handle.");
                    nvshmemi_has_mnnvl_fabric_ = 0;
                    flag = 0;
                }
            }
        }

        nvshmemi_mem_handle_type_ =
            (nvshmemi_has_mnnvl_fabric_ && flag)
                ? static_cast<HGmemAllocationHandleType>(HG_MEM_HANDLE_TYPE_FABRIC)
                : HG_MEM_HANDLE_TYPE_POSIX_FILE_DESCRIPTOR;

        /* if OVERRIDE_CLIQUE_ID is enabled, then only PEs with same rackID will be considered
         * as nvls_connected_pes, others will not be considered.
         */
        for (int i = 0; i < npes && nvshmemi_has_mnnvl_fabric_; i++) {
            fabricInfo2 = pe_fabricInfo[i];
            if (nvshmemi_options.MNNVL_FORCE_USE == 1 ||
                ((fabricInfo2.state == HGML_GPU_FABRIC_STATE_COMPLETED) &&
                (memcmp(fabricInfo1.clusterUuid, fabricInfo2.clusterUuid,
                        HGML_GPU_FABRIC_UUID_LEN) == 0) &&
                (fabricInfo1.cliqueId == fabricInfo2.cliqueId))) {

                // setup nvl_connected_pes initially to include all PEs
                // that are connected via NVL. If there are VA mapping restrictions,
                // then this will updated.
                nvshmemi_nvl_connected_pes_[i] = 1;

                nvshmemi_handle_accessible_pes_[i] = 1;

                if (nvshmemi_options.MNNVL_OVERRIDE_MC_CLIQUE_ID) {
                    // group PEs with same rackID in multicast domain (a subset of nvl_connected_pes)
                    platformInfo2 = pe_platformInfo[i];
                    if (memcmp(platformInfo1.chassisSerialNumber, platformInfo2.chassisSerialNumber, sizeof(platformInfo1.chassisSerialNumber)) == 0) {
                        nvshmemi_nvls_connected_pes_[i] = 1;
                    }
                } else {
                    // track nvl_connected_pes
                    nvshmemi_nvls_connected_pes_[i] = 1;
                }
            }
        }

        if (nvshmemi_has_mnnvl_fabric_) {
            INFO(NVSHMEM_MEM, "Multi-node NVLink is supported and enabled on this platform");
        }
    }

    if (nvshmemi_options.CUMEM_HANDLE_TYPE_provided) {
        if (strcmp_case_insensitive(nvshmemi_options.CUMEM_HANDLE_TYPE, "FABRIC") == 0)
            nvshmemi_mem_handle_type_ = HG_MEM_HANDLE_TYPE_FABRIC;
        else if (strcmp_case_insensitive(nvshmemi_options.CUMEM_HANDLE_TYPE, "ANY") == 0)
            nvshmemi_mem_handle_type_ = (HGmemAllocationHandleType)(
                HG_MEM_HANDLE_TYPE_FABRIC | HG_MEM_HANDLE_TYPE_POSIX_FILE_DESCRIPTOR);
        else
            nvshmemi_mem_handle_type_ = HG_MEM_HANDLE_TYPE_POSIX_FILE_DESCRIPTOR;
    }

    if (nvshmemi_mem_handle_type_ == HG_MEM_HANDLE_TYPE_FABRIC) {
        INFO(NVSHMEM_MEM, "Symmetric Memory Heap Handle Type: Fabric Handle\n");
    } else if (nvshmemi_mem_handle_type_ ==
               (HG_MEM_HANDLE_TYPE_FABRIC | HG_MEM_HANDLE_TYPE_POSIX_FILE_DESCRIPTOR)) {
        INFO(NVSHMEM_MEM, "Symmetric Memory Heap Handle Type: ANY "
                          "(effective: Fabric when MNNVL active, POSIX otherwise)\n");
    } else {
        INFO(NVSHMEM_MEM, "Symmetric Memory Heap Handle Type: POSIX File Descriptor\n");
    }
out:
    if (status == 0) errored_on_initialization_ = false;

    NVSHMEMU_HOST_PTR_FREE(hgdev);
    if ((status || hgml_status) && hgml_ftable_.hgmlShutdown != NULL) {
        hgml_status = hgml_ftable_.hgmlShutdown();
        if (hgml_status != HGML_SUCCESS) {
            INFO(NVSHMEM_MEM, "Unable to stop HGML library in NVSHMEM.");
        }
        nvshmemi_hgml_ftable_fini(&hgml_ftable_, &hgml_handle_);
        if (status)
            INFO(NVSHMEM_MEM,
                 "Unable to intialize mem p2p transport (likely non-fatal). status = %d\n", status);
    }

    NVSHMEMU_HOST_PTR_FREE(pe_fabricInfo);
    /* Successful initialization on my PE and peer PEs
       This is to avoid a case where some PEs on some node are P2P reachable and some PEs on some
       node are not, causing asymmetry
    */
    peer_error_status = (bool *)std::calloc(npes, sizeof(*peer_error_status));
    nvshmemi_boot_handle.allgather((void *)(&errored_on_initialization_), peer_error_status,
                                   sizeof(bool), &nvshmemi_boot_handle);
    NVSHMEMU_FOR_EACH(i, npes) {
        if (static_cast<int>(i) != mype && peer_error_status[i] != errored_on_initialization_) {
            errored_on_initialization_ = true;
            break;
        }
    }

    NVSHMEMU_HOST_PTR_FREE(peer_error_status);
}

int nvshmemi_mem_p2p_transport::get_num_p2p_connected_pes(nvshmemi_symmetric_heap &obj) {
    return std::max(obj.get_state()->npes_node,
                    static_cast<int>(std::count(nvshmemi_nvl_connected_pes_.begin(),
                                                nvshmemi_nvl_connected_pes_.end(), uint8_t{1})));
}

nvshmemi_mem_p2p_transport::~nvshmemi_mem_p2p_transport() {
    proc_map_.clear();
    if (p2p_objref_ != nullptr) p2p_objref_ = nullptr;
}

/*
 * nvshmemi_mem_remote_transport specific functions
 */
int nvshmemi_mem_remote_transport::gather_mem_handles(nvshmemi_symmetric_heap &obj,
                                                      uint64_t heap_offset, size_t size,
                                                      bool ext_allocation) {
    int status = 0;

    NVSHMEMU_FOR_EACH(i, obj.get_state()->num_initialized_transports) {
        nvshmem_transport_t tcurr = obj.get_state()->transports[i];
        if (NVSHMEMU_IS_BIT_SET(obj.get_state()->transport_bitmap, i) &&
            NVSHMEMI_TRANSPORT_OPS_IS_ADD_DEVICE_REMOTE_MEM(tcurr)) {
            if (ext_allocation) {
                status = tcurr->host_ops.add_device_remote_mem_handles(
                    tcurr, obj.get_state()->num_initialized_transports,
                    obj.remote_mmap_handles_.back().data(), heap_offset, size);
            } else {
                status = tcurr->host_ops.add_device_remote_mem_handles(
                    tcurr, obj.get_state()->num_initialized_transports,
                    obj.remote_handles_.back().data(), heap_offset, size);
            }
            NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                  "add_device_remote_mem_handles failed \n");

            status = nvshmemi_update_device_state();
            NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                  "nvshmemi_update_device_state() failed \n");
        }
    }
out:
    return status;
}

int nvshmemi_mem_remote_transport::register_mem_handle(nvshmem_mem_handle_t *local_handles,
                                                       int transport_idx, void *buf, size_t size,
                                                       nvshmem_transport_t current) {
    if (!NVSHMEMI_TRANSPORT_OPS_IS_GET_MEM(current)) return 0;
    return current->host_ops.get_mem_handle((nvshmem_mem_handle_t *)(local_handles + transport_idx),
                                            buf, size, current, false);
}

int nvshmemi_mem_remote_transport::release_mem_handles(nvshmem_mem_handle_t *handles,
                                                       nvshmemi_symmetric_heap &obj) {
    int status = 0;
    NVSHMEMU_FOR_EACH_IF(i, obj.get_state()->num_initialized_transports,
                         NVSHMEMU_IS_BIT_SET(obj.get_state()->transport_bitmap, i) &&
                             NVSHMEMI_TRANSPORT_OPS_IS_RELEASE_MEM(obj.get_state()->transports[i]),
                         {
                             if (!is_mem_handle_null(&handles[i])) {
                                 status =
                                     obj.get_state()->transports[i]->host_ops.release_mem_handle(
                                         &handles[i], obj.get_state()->transports[i]);
                                 NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                                       "transport release memhandle failed \n");
                             }
                         });
out:
    return status;
}
