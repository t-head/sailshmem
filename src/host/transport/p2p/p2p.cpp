/*
 * Copyright (c) 2016-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#include "p2p.h"
#include <hggc_runtime.h>                             // for D...
#include <hgml.h>                                     // for HGML_...
#include <stdio.h>                                    // for snprintf
#include <stdlib.h>                                   // for free
#include <string.h>                                   // for memset
#include "internal/host_transport/hggcwrap.h"         // for HGPFN
#include "non_abi/nvshmemx_error.h"                   // for NVSHM...
#include "internal/host/debug.h"                      // for INFO
#include "internal/host/nvshmem_internal.h"           // for nvshm...
#include "internal/host/hgmlwrap.h"                   // for hgml_...
#include "internal/host/nvshmemi_symmetric_heap.hpp"  // for nvshm...
#include "internal/host/nvshmemi_mem_transport.hpp"   // for nvshm...
#include "internal/host/nvshmemi_types.h"             // for nvshm...
#include "internal/host/util.h"                       // for NVSHM...
#include "internal/host_transport/transport.h"        // for nvshm...

int nvshmemt_p2p_init(nvshmem_transport_t *transport);

int nvshmemt_p2p_show_info(struct nvshmem_transport * /*transport*/, int /*style*/) {
    /*XXX : not implemented*/
    return 0;
}

int nvshmemt_p2p_can_reach_peer(int *access, struct nvshmem_transport_pe_info *peer_info,
                                nvshmem_transport_t transport) {
    int status = 0;
    int found = 0;
    int p2p_connected = 0;
    HGdevice peer_hgdev;
    int peer_devid;
    transport_p2p_state_t *p2p_state = (transport_p2p_state_t *)transport->state;
    int atomics_supported = 0;
    char remote_pcie_bus_id[NVSHMEM_PCIE_BDF_BUFFER_LEN];
    struct hgml_function_table *hgml_ftable = nvshmemi_state->p2p_transport->get_hgml_ftable();

    hgmlReturn_t hgml_status;
    hgmlDevice_t local_device;
    hgmlDevice_t remote_device;
    hgmlGpuP2PStatus_t stat;

    INFO(NVSHMEM_TRANSPORT,
         "[%p] ndev %d pcie_devid %x hgdevice %x peer host hash %lx p2p host hash %lx", p2p_state,
         p2p_state->ndev, peer_info->pcie_id.dev_id, p2p_state->hgdevice, peer_info->hostHash,
         p2p_state->hostHash);

    /* Check if the peer GPU is connected via the MNNVL fabric  and accessible via ptr */
    if (nvshmemi_state->p2p_transport->is_nvl_connected_pe(peer_info->pe)) {
        *access = NVSHMEM_TRANSPORT_CAP_MAP | NVSHMEM_TRANSPORT_CAP_MAP_GPU_ST |
                  NVSHMEM_TRANSPORT_CAP_MAP_GPU_LD | NVSHMEM_TRANSPORT_CAP_MAP_GPU_ATOMICS |
                  NVSHMEM_TRANSPORT_CAP_LOGICAL_ENDPOINT;
        goto out;
    }

    if (nvshmemi_state->p2p_transport->is_handle_accessible_pe(peer_info->pe)) {
        *access = NVSHMEM_TRANSPORT_CAP_LOGICAL_ENDPOINT;
        goto out;
    }

    if (peer_info->hostHash != p2p_state->hostHash) {
        *access = 0;
        goto out;
    }

    /*find device with the given pcie id*/
    for (int j = 0; j < p2p_state->ndev; j++) {
        if ((p2p_state->pcie_ids[j].dev_id == peer_info->pcie_id.dev_id) &&
            (p2p_state->pcie_ids[j].bus_id == peer_info->pcie_id.bus_id) &&
            (p2p_state->pcie_ids[j].domain_id == peer_info->pcie_id.domain_id)) {
            peer_hgdev = p2p_state->hgdev[j];
            peer_devid = p2p_state->devid[j];
            found = 1;
            break;
        }
    }

    /* In the case where we don't have access to the GPU directly, look using HGML.*/
    if (!found) {
        status = snprintf(remote_pcie_bus_id, NVSHMEM_PCIE_BDF_BUFFER_LEN, "%x:%x:%x.0",
                          peer_info->pcie_id.domain_id, peer_info->pcie_id.bus_id,
                          peer_info->pcie_id.dev_id);
        if (status < 0 || status > NVSHMEM_PCIE_BDF_BUFFER_LEN) {
            INFO(NVSHMEM_TRANSPORT, "Unable to prepare buffer for HGML device detection.\n");
            status = 0;
            goto out;
        }

        status = 0;
        hgml_status =
            hgml_ftable->hgmlDeviceGetHandleByPciBusId(remote_pcie_bus_id, &remote_device);
        if (hgml_status != HGML_SUCCESS) {
            INFO(NVSHMEM_TRANSPORT, "Unable to dereference device by UUID using HGML.\n");
            goto out;
        }
        hgml_status =
            hgml_ftable->hgmlDeviceGetHandleByPciBusId(p2p_state->pcie_bdf, &local_device);
        if (hgml_status != HGML_SUCCESS) {
            INFO(NVSHMEM_TRANSPORT, "Unable to dereference device by UUID using HGML.\n");
            goto out;
        }
        hgml_status = hgml_ftable->hgmlDeviceGetP2PStatus(local_device, remote_device,
                                                          HGML_P2P_CAPS_INDEX_READ, &stat);
        if (hgml_status != HGML_SUCCESS) {
            *access = 0;
            INFO(
                NVSHMEM_TRANSPORT,
                "Unable to get read status using HGML. Disabling P2P communication for pe %d\n",
                peer_info->pe);
            goto out;
        } else if (stat == HGML_P2P_STATUS_OK) {
            *access |= NVSHMEM_TRANSPORT_CAP_MAP | NVSHMEM_TRANSPORT_CAP_MAP_GPU_LD;
        }
        hgml_status = hgml_ftable->hgmlDeviceGetP2PStatus(local_device, remote_device,
                                                            HGML_P2P_CAPS_INDEX_WRITE, &stat);
        if (hgml_status != HGML_SUCCESS) {
            *access = 0;
            INFO(NVSHMEM_TRANSPORT,
                    "Unable to get write status using HGML. Disabling P2P communication for pe "
                    "%d\n",
                    peer_info->pe);
            goto out;
        } else if (stat == HGML_P2P_STATUS_OK) {
            *access |= NVSHMEM_TRANSPORT_CAP_MAP | NVSHMEM_TRANSPORT_CAP_MAP_GPU_ST;
        }
        hgml_status = hgml_ftable->hgmlDeviceGetP2PStatus(local_device, remote_device,
                                                            HGML_P2P_CAPS_INDEX_ATOMICS, &stat);
        if (hgml_status != HGML_SUCCESS) {
            INFO(NVSHMEM_TRANSPORT, "Unable to get atomic status using HGML.\n");
        } else if (stat == HGML_P2P_STATUS_OK) {
            *access |= NVSHMEM_TRANSPORT_CAP_MAP_GPU_ATOMICS;
        }
        goto out;
    }

    if (peer_hgdev == p2p_state->hgdevice) {
        *access = NVSHMEM_TRANSPORT_CAP_MAP | NVSHMEM_TRANSPORT_CAP_MAP_GPU_ST |
                  NVSHMEM_TRANSPORT_CAP_MAP_GPU_LD | NVSHMEM_TRANSPORT_CAP_MAP_GPU_ATOMICS;
        goto out;
    }

    // use CanAccessPeer if device is visible
    status = hggcDeviceCanAccessPeer(&p2p_connected, p2p_state->device_id, peer_devid);
    NVSHMEMI_NE_ERROR_JMP(status, HGGC_SUCCESS, NVSHMEMX_ERROR_INTERNAL, out,
                          "hggcDeviceCanAccessPeer failed \n");

    if (p2p_connected) {
        *access = NVSHMEM_TRANSPORT_CAP_MAP | NVSHMEM_TRANSPORT_CAP_MAP_GPU_ST |
                  NVSHMEM_TRANSPORT_CAP_MAP_GPU_LD;
        status = hggcDeviceGetP2PAttribute(&atomics_supported, hggcDevP2PAttrNativeAtomicSupported,
                                           p2p_state->device_id, peer_devid);
        NVSHMEMI_NE_ERROR_JMP(status, HGGC_SUCCESS, NVSHMEMX_ERROR_INTERNAL, out,
                              "hggcDeviceGetP2PAttribute failed \n");
        if (atomics_supported) {
            *access |= NVSHMEM_TRANSPORT_CAP_MAP_GPU_ATOMICS;
        }
    }

    if (nvshmemi_state->is_platform_nvl) {
        status = snprintf(remote_pcie_bus_id, NVSHMEM_PCIE_BDF_BUFFER_LEN, "%x:%x:%x.0",
                          peer_info->pcie_id.domain_id, peer_info->pcie_id.bus_id,
                          peer_info->pcie_id.dev_id);
        if (status < 0 || status > NVSHMEM_PCIE_BDF_BUFFER_LEN) {
            INFO(NVSHMEM_TRANSPORT, "Unable to prepare buffer for HGML device detection.\n");
            nvshmemi_state->is_platform_nvl = false;
            goto out;
        }

        status = 0;

        hgml_status =
            hgml_ftable->hgmlDeviceGetHandleByPciBusId(remote_pcie_bus_id, &remote_device);
        if (hgml_status != HGML_SUCCESS) {
            INFO(NVSHMEM_TRANSPORT,
                 "Unable to dereference device by UUID using HGML for NVL check.\n");
            nvshmemi_state->is_platform_nvl = false;
            goto out;
        }
        hgml_status =
            hgml_ftable->hgmlDeviceGetHandleByPciBusId(p2p_state->pcie_bdf, &local_device);
        if (hgml_status != HGML_SUCCESS) {
            INFO(NVSHMEM_TRANSPORT,
                 "Unable to dereference device by UUID using HGML for NVL check.\n");
            nvshmemi_state->is_platform_nvl = false;
            goto out;
        }

        hgml_status = hgml_ftable->hgmlDeviceGetP2PStatus(local_device, remote_device,
                                                          HGML_P2P_CAPS_INDEX_ICNLINK, &stat);
        if (hgml_status != HGML_SUCCESS || stat != HGML_P2P_STATUS_OK) {
            nvshmemi_state->is_platform_nvl = false;
        }
    }

out:
    return status;
}

int nvshmemt_p2p_finalize(nvshmem_transport_t transport) {
    if (!transport) return 0;

    if (transport->state) {
        transport_p2p_state_t *p2p_state = (transport_p2p_state_t *)transport->state;

        free(p2p_state->hgdev);

        free(p2p_state->pcie_ids);

        free(p2p_state);
    }

    free(transport);
    return 0;
}

int nvshmemt_p2p_init(nvshmem_transport_t *t) {
    int status = 0;
    int nbytes = 0;
    struct nvshmem_transport *transport = NULL;
    transport_p2p_state_t *p2p_state = NULL;

    transport = (struct nvshmem_transport *)malloc(sizeof(struct nvshmem_transport));
    NVSHMEMI_NULL_ERROR_JMP(transport, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "p2p transport allocation failed \n");
    memset(transport, 0, sizeof(struct nvshmem_transport));
    transport->is_successfully_initialized =
        false; /* set it to true after everything has been successfully initialized */

    p2p_state = (transport_p2p_state_t *)calloc(1, sizeof(transport_p2p_state_t));
    NVSHMEMI_NULL_ERROR_JMP(p2p_state, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "p2p state allocation failed \n");

    status = HGPFN(nvshmemi_hggc_syms, hgCtxGetDevice(&p2p_state->hgdevice));
    NVSHMEMI_HG_NE_ERROR_JMP(nvshmemi_hggc_syms, status, HGGC_SUCCESS, NVSHMEMX_ERROR_INTERNAL, out,
                          "hgCtxGetDevice failed \n");

    p2p_state->hostHash = nvshmemu_getHostHash();

    status = hggcGetDeviceCount(&p2p_state->ndev);
    NVSHMEMI_NE_ERROR_JMP(status, HGGC_SUCCESS, NVSHMEMX_ERROR_INTERNAL, out,
                          "hggcGetDeviceCount failed \n");

    p2p_state->hgdev = (HGdevice *)malloc(sizeof(HGdevice) * p2p_state->ndev);
    NVSHMEMI_NULL_ERROR_JMP(p2p_state->hgdev, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "p2p dev array allocation failed \n");

    p2p_state->devid = (int *)malloc(sizeof(int) * p2p_state->ndev);
    NVSHMEMI_NULL_ERROR_JMP(p2p_state->devid, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "p2p dev array allocation failed \n");

    p2p_state->pcie_ids = (pcie_id_t *)malloc(sizeof(pcie_id_t) * p2p_state->ndev);
    NVSHMEMI_NULL_ERROR_JMP(p2p_state->pcie_ids, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "p2p pcie_ids array allocation failed \n");

    for (int i = 0; i < p2p_state->ndev; i++) {
        status = HGPFN(nvshmemi_hggc_syms, hgDeviceGet(&p2p_state->hgdev[i], i));
        NVSHMEMI_HG_NE_ERROR_JMP(nvshmemi_hggc_syms, status, HGGC_SUCCESS, NVSHMEMX_ERROR_INTERNAL, out,
                              "hgDeviceGet failed \n");
        p2p_state->devid[i] = i;

        if (p2p_state->hgdev[i] == p2p_state->hgdevice) {
            p2p_state->device_id = i;
            hggcDeviceProp prop;
            status = hggcGetDeviceProperties(&prop, i);
            NVSHMEMI_NE_ERROR_JMP(status, HGGC_SUCCESS, NVSHMEMX_ERROR_INTERNAL, out,
                                  "hggcGetDeviceProperties failed \n");
            nbytes = snprintf(p2p_state->pcie_bdf, NVSHMEM_PCIE_BDF_BUFFER_LEN, "%x:%x:%x.0",
                              prop.pciDomainID, prop.pciBusID, prop.pciDeviceID);
            if (nbytes < 0 || nbytes > NVSHMEM_PCIE_BDF_BUFFER_LEN) {
                status = NVSHMEMX_ERROR_INTERNAL;
                NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                   "Unable to set device pcie bdf for our local device.\n");
            }
        }

        status = nvshmemi_get_pcie_attrs(&p2p_state->pcie_ids[i], p2p_state->hgdev[i]);
        NVSHMEMI_NE_ERROR_JMP(status, HGGC_SUCCESS, NVSHMEMX_ERROR_INTERNAL, out,
                              "nvshmemi_get_pcie_attrs failed \n");
    }

    transport->host_ops.can_reach_peer = nvshmemt_p2p_can_reach_peer;
    transport->host_ops.finalize = nvshmemt_p2p_finalize;
    transport->host_ops.show_info = nvshmemt_p2p_show_info;

    transport->attr = NVSHMEM_TRANSPORT_ATTR_NO_ENDPOINTS;
    transport->state = p2p_state;
    transport->is_successfully_initialized = true;
    transport->no_proxy = true;

    *t = transport;
out:
    if (status) {
        NVSHMEMU_HOST_PTR_FREE(transport);
        if (p2p_state) {
            NVSHMEMU_HOST_PTR_FREE(p2p_state->hgdev);
            NVSHMEMU_HOST_PTR_FREE(p2p_state->pcie_ids);
            NVSHMEMU_HOST_PTR_FREE(p2p_state);
        }
    }

    /* If p2p mem transport intiailization failed during discovery for platform reasons, mark p2p as
     * not ready for nvshmem initialization in the caller */
    if (nvshmemi_state->p2p_transport != nullptr) {
        if (nvshmemi_state->p2p_transport->is_initialized()) {
            return (status);
        } else {
            return (status | NVSHMEMX_ERROR_INTERNAL);
        }
    } else {
        return (status | NVSHMEMX_ERROR_INTERNAL);
    }
}
