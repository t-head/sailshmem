/*
 * Copyright (c) 2022-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 * See License.txt for more license information
 */

#include <errno.h>   // for EINVAL
#include <string.h>  // for strerror

#include "ibgda_internal.h"
#include "ibgda_nic_ops.h"
#include "troce_version.h"

// CPU cannot dereference next
static std::vector<struct ibgda_device_local_only_mhandle_cache> ibgda_device_local_only_mhandles;

static std::vector<nvshmemi_ibgda_device_key_t> ibgda_device_lkeys;
static std::vector<nvshmemi_ibgda_device_key_t> ibgda_device_rkeys;

// Ptr to GPU buffer. CPU cannot dereference.
static void *ibgda_device_lkeys_d = 0;
static void *ibgda_device_rkeys_d = 0;

/* transport constants */
int ibgda_qp_depth = 0;
int ibgda_srq_depth;
static int ibgda_num_requests_in_batch;
int ibgda_num_fetch_slots_per_dci;
int ibgda_num_fetch_slots_per_rc;

/* ibv state */
struct nvshmemt_ibv_function_table ftable;
static void *ibv_handle;

/* HGGC function table */
struct nvshmemi_hggc_fn_table *ibgda_hggc_syms;

#ifdef NVSHMEM_USE_GDRCOPY
static gdr_t gdr_desc;
static struct gdrcopy_function_table gdrcopy_ftable;
static void *gdrcopy_handle = NULL;
#endif
static bool use_gdrcopy = false;

static ibgda_mem_type_t ibgda_nic_buf_location;
ibgda_nic_handler_t ibgda_nic_handler;
static nic_provider_type_t ibgda_selected_provider = NIC_PROVIDER_UNKNOWN;
static const ibgda_nic_ops *ibgda_ops = nullptr;

static const struct ibgda_nic_ops *ibgda_ops_for_provider(
    nic_provider_type_t provider) {
    if (provider == NIC_PROVIDER_EIC) return ibgda_get_eic_ops();
    if (provider == NIC_PROVIDER_MLX5) return ibgda_get_mlx5_ops();
    if (provider == NIC_PROVIDER_TROCE) return ibgda_get_troce_ops();
    return NULL;
}

/* Prepare optional provider runtimes before probing candidate devices. Failure
 * of one runtime only makes that provider unavailable, not the transport. */
static void ibgda_provider_runtimes(bool initialize, int log_level = 0,
                                    bool disable_data_direct = false) {
    const nic_provider_type_t providers[] = {
        NIC_PROVIDER_MLX5, NIC_PROVIDER_EIC, NIC_PROVIDER_TROCE,
    };
    for (nic_provider_type_t provider : providers) {
        const struct ibgda_nic_ops *ops =
            ibgda_ops_for_provider(provider);
        // Providers omitted at build time have no ops or runtime to prepare.
        if (!ops) continue;
        if (initialize) {
            if (ops->runtime_init) ops->runtime_init(log_level, disable_data_direct);
        } else if (ops->runtime_fini) {
            ops->runtime_fini();
        }
    }
}

static bool ibgda_provider_runtime_available(nic_provider_type_t provider) {
    const struct ibgda_nic_ops *ops =
        ibgda_ops_for_provider(provider);
    return ops && (!ops->runtime_available || ops->runtime_available());
}


static __be32 ibgda_device_key(uint32_t key) {
    assert(ibgda_ops && ibgda_ops->device_key);
    return ibgda_ops->device_key(key);
}

static int ibgda_reg_mem_handle(nvshmemt_ibgda_state_t *state,
                                struct ibgda_device *device,
                                nvshmem_mem_handle_t *handle, void *buf, size_t length,
                                bool local_only, void *alias_va_ptr = nullptr) {
    assert(ibgda_ops && ibgda_ops->reg_mem_handle);
    return ibgda_ops->reg_mem_handle(state, device, handle, buf, length, local_only,
                                     alias_va_ptr);
}

static int ibgda_resolve_traffic_class(nvshmemt_ibgda_state_t *state,
                                       struct ibgda_device *device, int portid) {
    if (!ibgda_ops->resolve_traffic_class) return NVSHMEMX_SUCCESS;
    if (portid < 1 || portid > MAX_NUM_PORTS) return NVSHMEMX_ERROR_INVALID_VALUE;

    struct ibgda_traffic_class_config *config = &device->traffic_class[portid - 1];
    if (config->initialized) return NVSHMEMX_SUCCESS;

    int effective = state->common.options->IB_TRAFFIC_CLASS;
    bool global_override = false;
    int status = ibgda_ops->resolve_traffic_class(state, device, portid, effective,
                                                   &effective, &global_override);
    if (status != NVSHMEMX_SUCCESS) return status;
    if (effective < 0 || effective > 255) return NVSHMEMX_ERROR_INVALID_VALUE;

    config->value = effective;
    config->global_override = global_override;
    config->initialized = true;
    return NVSHMEMX_SUCCESS;
}

/* Forward declarations for helper functions */
static void ibgda_get_device_dct(nvshmemi_ibgda_device_dct_t *dev_dct,
                                 const struct ibgda_dct_handle *dct_handle,
                                 const struct ibgda_device *device);
static void ibgda_get_device_qp(nvshmemt_ibgda_state_t *ibgda_state,
                                nvshmemi_ibgda_device_qp_t *dev_qp, struct ibgda_device *device,
                                const struct ibgda_ep *ep, int ep_idx, int selected_dev_idx);
static int ibgda_destroy_ep(struct ibgda_ep *ep, nvshmemt_ibgda_state_t *ibgda_state);

/* =============================================================================
 * Utility functions start
 * ============================================================================= */

static int ibgda_parse_qp_map_by(nvshmemi_ibgda_device_qp_map_type_t *out_map_by, const char *str) {
    int status = 0;
    nvshmemi_ibgda_device_qp_map_type_t map_by;
    std::string req = str;

    // Trim whitespace
    req.erase(std::remove_if(req.begin(), req.end(), ::isspace), req.end());

    // To lower case
    std::for_each(req.begin(), req.end(), [](decltype(*req.begin()) &c) { c = ::tolower(c); });

    if (req == "cta") {
        map_by = NVSHMEMI_IBGDA_DEVICE_QP_MAP_TYPE_CTA;
    } else if (req == "sm") {
        map_by = NVSHMEMI_IBGDA_DEVICE_QP_MAP_TYPE_SM;
    } else if (req == "warp") {
        map_by = NVSHMEMI_IBGDA_DEVICE_QP_MAP_TYPE_WARP;
    } else if (req == "dct") {
        map_by = NVSHMEMI_IBGDA_DEVICE_QP_MAP_TYPE_DCT;
    } else {
        status = NVSHMEMX_ERROR_INVALID_VALUE;
    }

    if (status == 0) {
        *out_map_by = map_by;
    }

    return status;
}

static int ibgda_parse_nic_handler_request(ibgda_nic_handler_t *out_loc, const char *str) {
    int status = 0;
    ibgda_nic_handler_t loc = IBGDA_NIC_HANDLER_AUTO;
    std::string req = str;

    // Trim whitespace
    req.erase(std::remove_if(req.begin(), req.end(), ::isspace), req.end());

    // To lower case
    std::for_each(req.begin(), req.end(), [](decltype(*req.begin()) &c) { c = ::tolower(c); });

    if (req == "auto") {
        loc = IBGDA_NIC_HANDLER_AUTO;
    } else if (req == "gpu") {
        loc = IBGDA_NIC_HANDLER_GPU;
    } else if (req == "cpu") {
        loc = IBGDA_NIC_HANDLER_CPU_GDRCOPY;
    } else if (req == "cpu_host_memory") {
        loc = IBGDA_NIC_HANDLER_CPU_HOST_MEMORY;
    } else {
        status = NVSHMEMX_ERROR_INVALID_VALUE;
    }

    if (loc == IBGDA_NIC_HANDLER_CPU_GDRCOPY && !use_gdrcopy) {
        status = NVSHMEMX_ERROR_NOT_SUPPORTED;
        NVSHMEMI_ERROR_JMP(
            status, NVSHMEMX_ERROR_NOT_SUPPORTED, out,
            "NVSHMEM_IBGDA_NIC_HANDLER=cpu requires GDRCopy.\n"
            "please use one of NVSHMEM_IBGDA_NIC_HANDLER=auto/gpu/cpu_host_memory instead.\n");
    }

    if (status == 0) {
        *out_loc = loc;
    }

out:
    return status;
}

int nvshmemt_ibgda_can_reach_peer(int *access, struct nvshmem_transport_pe_info * /*peer_info*/,
                                  nvshmem_transport_t /*t*/) {
    int status = 0;

    *access = NVSHMEM_TRANSPORT_CAP_GPU_WRITE | NVSHMEM_TRANSPORT_CAP_GPU_READ |
              NVSHMEM_TRANSPORT_CAP_GPU_ATOMICS;

    return status;
}

int nvshmemt_ibgda_show_info(struct nvshmem_transport * /*transport*/, int /*style*/) {
    NVSHMEMI_ERROR_PRINT("ibgda show info not implemented");
    return 0;
}

/* =============================================================================
 * Utility functions end
 * ============================================================================= */

int ibgda_dci_progress(nvshmem_transport_t t) {
    nvshmemt_ibgda_state_t *ibgda_state = (nvshmemt_ibgda_state_t *)t->state;
    int n_devs_selected = ibgda_state->n_devs_selected;
    for (int j = 0; j < n_devs_selected; j++) {
        struct ibgda_device *device;
        int dev_idx;
        int num_prod_idx_slots;
        uint64_t *prod_idx_cache;
        uint64_t *prod_idx_snapshot;
        uint64_t *prod_idx_array;

        dev_idx = ibgda_state->selected_dev_ids[j];
        device = (struct ibgda_device *)ibgda_state->common.devices + dev_idx;
        num_prod_idx_slots = device->dci.num_eps;
        prod_idx_cache = device->dci.dci_ctrl.prod_idx_cache;
        prod_idx_snapshot = device->dci.dci_ctrl.prod_idx_snapshot;
        prod_idx_array = (uint64_t *)device->dci.dci_ctrl.prod_idx_mobject->aligned.cpu_ptr;

#ifdef NVSHMEM_USE_GDRCOPY
        if (device->nic_handler == IBGDA_NIC_HANDLER_CPU_GDRCOPY) {
            gdrcopy_ftable.copy_from_mapping(device->dci.dci_ctrl.prod_idx_mobject->mh,
                                             prod_idx_snapshot, prod_idx_array,
                                             sizeof(uint64_t) * num_prod_idx_slots);
        } else
#endif
            if (device->nic_handler == IBGDA_NIC_HANDLER_CPU_HOST_MEMORY) {
            for (int i = 0; i < num_prod_idx_slots; ++i) {
                prod_idx_snapshot[i] = ibgda_read_once(&prod_idx_array[i]);
            }
        } else {
            goto out;
        }

        for (int i = 0; i < num_prod_idx_slots; ++i) {
            uint64_t prod_idx = prod_idx_snapshot[i];
            struct ibgda_ep *ep;
            if (prod_idx_cache[i] < prod_idx) {
                ep = device->dci.eps[i];

                ibgda_ops->progress_ring_doorbell(ep, prod_idx);

                prod_idx_cache[i] = prod_idx;
            }
        }
    }
out:
    return NVSHMEMX_SUCCESS;
}

int ibgda_rc_progress(nvshmem_transport_t t) {
    nvshmemt_ibgda_state_t *ibgda_state = (nvshmemt_ibgda_state_t *)t->state;
    int n_devs_selected = ibgda_state->n_devs_selected;
    int n_pes = t->n_pes;
    std::lock_guard<std::mutex> lock(ibgda_state->rc_endpoint_lock);

    for (int j = 0; j < n_devs_selected; j++) {
        struct ibgda_device *device;
        int dev_idx;
        int num_eps;
        uint64_t *prod_idx_snapshot;
        uint64_t *prod_idx_buffer;
        uint64_t *prod_idx_cache;

        dev_idx = ibgda_state->selected_dev_ids[j];
        device = (struct ibgda_device *)ibgda_state->common.devices + dev_idx;
        num_eps = device->rc.num_eps_per_pe * n_pes;
        for (int i = 0; i < num_eps; ++i) {
            struct ibgda_ep *ep;
            ep = device->rc.eps[i];
            /* Skip unallocated endpoints. */
            if (ep == NULL) {
                continue;
            }
            prod_idx_buffer = (uint64_t *)ep->qp_ctrl.prod_idx_mobject->aligned.cpu_ptr;
            prod_idx_cache = ep->qp_ctrl.prod_idx_cache;
            prod_idx_snapshot = ep->qp_ctrl.prod_idx_snapshot;

#ifdef NVSHMEM_USE_GDRCOPY
            if (device->nic_handler == IBGDA_NIC_HANDLER_CPU_GDRCOPY) {
                gdrcopy_ftable.copy_from_mapping(ep->qp_ctrl.prod_idx_mobject->mh,
                                                 prod_idx_snapshot, prod_idx_buffer,
                                                 sizeof(uint64_t));
            } else
#endif
                if (device->nic_handler == IBGDA_NIC_HANDLER_CPU_HOST_MEMORY) {
                *prod_idx_snapshot = ibgda_read_once(prod_idx_buffer);
            } else {
                goto out;
            }
            if (*prod_idx_cache < *prod_idx_snapshot) {
                ibgda_ops->progress_ring_doorbell(ep, *prod_idx_snapshot);

                *prod_idx_cache = *prod_idx_snapshot;
            }
        }
    }
out:
    return NVSHMEMX_SUCCESS;
}

int nvshmemt_ibgda_progress(nvshmem_transport_t t) {
    if (!ibgda_ops->progress_ring_doorbell) return NVSHMEMX_SUCCESS;
    int status = 0;
    status = ibgda_dci_progress(t);
    if (status) return status;
    status = ibgda_rc_progress(t);
    return status;
}

/* =============================================================================
 * Memory handle management start
 * ============================================================================= */

int nvshmemt_ibgda_release_mem_handle(nvshmem_mem_handle_t *mem_handle, nvshmem_transport_t t) {
    int status = 0;
    nvshmemt_ibgda_state_t *ibgda_state = (nvshmemt_ibgda_state_t *)t->state;

    nvshmemi_ibgda_device_state_t *ibgda_device_state =
        (nvshmemi_ibgda_device_state_t *)t->type_specific_shared_state;
    assert(ibgda_device_state != NULL);

    struct ibgda_mem_handle *ibgda_mem_handle = (struct ibgda_mem_handle *)mem_handle;
    struct nvshmemt_ib_common_mem_handle *handle =
        (struct nvshmemt_ib_common_mem_handle *)&ibgda_mem_handle->dev_mem_handles[0];
    if (handle->local_only) {
        uint32_t position = 0;
        struct ibgda_device_local_only_mhandle_cache *prev_mhandle_cache = NULL;
        struct ibgda_device_local_only_mhandle_cache *next_mhandle_cache = NULL;
        struct ibgda_device_local_only_mhandle_cache *curr_mhandle_cache = NULL;
        void *mhandle_gpu_ptr;

        // Find the position in the host-side cache.
        for (auto it = ibgda_device_local_only_mhandles.begin();
             it != ibgda_device_local_only_mhandles.end(); ++it) {
            if (it->mhandle.start == (uint64_t)handle->buf) {
                curr_mhandle_cache = &ibgda_device_local_only_mhandles.data()[position];
                if (position > 0)
                    prev_mhandle_cache = &ibgda_device_local_only_mhandles.data()[position - 1];
                if (position < ibgda_device_local_only_mhandles.size() - 1)
                    next_mhandle_cache = &ibgda_device_local_only_mhandles.data()[position + 1];
                break;
            }
            ++position;
        }
        NVSHMEMI_NULL_ERROR_JMP(curr_mhandle_cache, status, NVSHMEMX_ERROR_INVALID_VALUE, out,
                                "mem_handle is not registered.\n");

        // Remove this element from the linked list on both host and GPU.
        if (prev_mhandle_cache) {
            if (next_mhandle_cache)
                prev_mhandle_cache->mhandle.next =
                    (nvshmemi_ibgda_device_local_only_mhandle_t *)next_mhandle_cache->dev_ptr;
            else
                prev_mhandle_cache->mhandle.next = NULL;
            mhandle_gpu_ptr = (void *)((uintptr_t)prev_mhandle_cache->dev_ptr +
                                       offsetof(nvshmemi_ibgda_device_local_only_mhandle_t, next));
            status =
                hggcMemcpyAsync(mhandle_gpu_ptr, (const void *)&prev_mhandle_cache->mhandle.next,
                                sizeof(prev_mhandle_cache->mhandle.next), hggcMemcpyHostToDevice,
                                ibgda_state->my_stream);
            NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_INTERNAL, out,
                                  "Setting local_only_mhandle in GPU memory failed.\n");
        } else {
            // The caller will trigger device state update.
            if (next_mhandle_cache)
                ibgda_device_state->globalmem.local_only_mhandle_head =
                    (nvshmemi_ibgda_device_local_only_mhandle_t *)next_mhandle_cache->dev_ptr;
            else
                ibgda_device_state->globalmem.local_only_mhandle_head = NULL;
        }

        // Free the copy of this element on GPU.
        status = hggcFree(curr_mhandle_cache->dev_ptr);
        NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_INTERNAL, out,
                              "hggcFree failed.\n");

        ibgda_device_local_only_mhandles.erase(ibgda_device_local_only_mhandles.begin() + position);
    }

    // TODO: Clean up non-local-only mem_handle

    for (int i = 0; i < ibgda_state->n_devs_selected; i++) {
        handle = (struct nvshmemt_ib_common_mem_handle *)&ibgda_mem_handle->dev_mem_handles[i];
        status = nvshmemt_ib_common_release_mem_handle(&ftable, (nvshmem_mem_handle_t *)handle,
                                                       ibgda_state->common.log_level);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                              "nvshmemt_ib_common_release_mem_handle failed.\n");
    }

    status = hggcStreamSynchronize(ibgda_state->my_stream);
    NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_INTERNAL, out,
                          "stream synchronize failed.\n");

out:
    return status;
}

int nvshmemt_ibgda_get_mem_handle(nvshmem_mem_handle_t *mem_handle, void *buf, size_t length,
                                  nvshmem_transport_t t, bool local_only) {
    int status = 0;
    struct nvshmem_transport *transport = (struct nvshmem_transport *)t;
    nvshmemt_ibgda_state_t *ibgda_state = (nvshmemt_ibgda_state_t *)transport->state;

    __be32 device_lkey;
    struct ibgda_mem_handle *handle;

    nvshmemi_ibgda_device_local_only_mhandle_t *device_mhandle_d = NULL;
    bool did_emplace = false;

    nvshmemi_ibgda_device_state_t *ibgda_device_state;
    ibgda_device_state = (nvshmemi_ibgda_device_state_t *)transport->type_specific_shared_state;
    assert(ibgda_device_state != NULL);
    int n_devs_selected = ibgda_state->n_devs_selected;

    memset((void *)mem_handle, 0, sizeof(*mem_handle));
    handle = (struct ibgda_mem_handle *)mem_handle;
    handle->num_devs = n_devs_selected;

    /*
     * In cases where same physical memory has been mapped to multiple VAs (say VA1 and VA2)
     * e.g., user buffers mmapped into symmetric heap. Using VA2 for buffer registration
     * and gdrcopy.pin_buffer is unsupported in RM/nv-p2p (Ref nvbug 507809).
     * We need to use VA1 (first mapped address mapped) as a work around.
     * For an mmapped buffer, buf is VA2, we track the VA2->VA1 mapping during mmap call
     * alias_va_ptr will hold the VA1 address, if applicable
     */
    void *alias_va_ptr = NULL;
    if (transport->alias_va_map != NULL && transport->alias_va_map->count(buf)) {
        INFO(ibgda_state->common.log_level, "IBGDA: alias va found for buf: %p, alias va: %p", buf,
             transport->alias_va_map->operator[](buf));
        alias_va_ptr = transport->alias_va_map->operator[](buf);
    }

    for (int i = 0; i < n_devs_selected; ++i) {
        struct ibgda_device *device =
            ((struct ibgda_device *)ibgda_state->common.devices + ibgda_state->selected_dev_ids[i]);
        nvshmem_mem_handle_t *dev_handle = (nvshmem_mem_handle_t *)&handle->dev_mem_handles[i];

        INFO(ibgda_state->common.log_level, "[%d] IBGDA: device used %s, data_direct support: %d",
             transport->my_pe, device->common_device.dev->name, device->common_device.data_direct);
        status = ibgda_reg_mem_handle(ibgda_state, device, dev_handle, buf, length,
                                      local_only, alias_va_ptr);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                              "Unable to register memory handle.\n");
    }

    if (local_only) {
        struct ibgda_device_local_only_mhandle_cache device_mhandle_cache;
        nvshmemi_ibgda_device_local_only_mhandle_t *device_mhandle_h =
            &device_mhandle_cache.mhandle;
        nvshmemi_init_ibgda_device_local_only_memhandle((*device_mhandle_h));

        void *mhandle_gpu_ptr;

        hggcPointerAttributes buf_attributes;

        status = hggcPointerGetAttributes(&buf_attributes, buf);
        NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_INTERNAL, out,
                              "hggcPointerGetAttributes failed.\n");

        status = hggcMalloc((void **)&device_mhandle_d, sizeof(*device_mhandle_d));
        NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                              "hggcMalloc failed.\n");

        device_mhandle_h->start = (uint64_t)buf;
        device_mhandle_h->end = (uint64_t)buf + length - 1;
        device_mhandle_h->is_sysmem_scope = (buf_attributes.type != hggcMemoryTypeDevice);
        device_mhandle_h->next = NULL;
        for (int i = 0; i < n_devs_selected; ++i) {
            device_lkey = ibgda_device_key(handle->dev_mem_handles[i].lkey);
            device_mhandle_h->lkeys[i] = device_lkey;
        }

        status = hggcMemcpyAsync((void *)device_mhandle_d, (const void *)device_mhandle_h,
                                 sizeof(*device_mhandle_d), hggcMemcpyHostToDevice,
                                 ibgda_state->my_stream);
        NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_INTERNAL, out,
                              "Copying device_mhandle to GPU memory failed.\n");

        device_mhandle_cache.dev_ptr = device_mhandle_d;

        if (ibgda_device_local_only_mhandles.empty()) {
            ibgda_device_state->globalmem.local_only_mhandle_head = device_mhandle_d;
        } else {
            struct ibgda_device_local_only_mhandle_cache *last_mhandle_cache =
                &ibgda_device_local_only_mhandles.back();
            mhandle_gpu_ptr = (void *)((uintptr_t)last_mhandle_cache->dev_ptr +
                                       offsetof(nvshmemi_ibgda_device_local_only_mhandle_t, next));
            last_mhandle_cache->mhandle.next = device_mhandle_d;
            status = hggcMemcpyAsync(mhandle_gpu_ptr, (const void *)&device_mhandle_d,
                                     sizeof(device_mhandle_d), hggcMemcpyHostToDevice,
                                     ibgda_state->my_stream);
            NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_INTERNAL, out,
                                  "Setting local_only_mhandle in GPU memory failed.\n");
        }

        ibgda_device_local_only_mhandles.emplace_back(device_mhandle_cache);
        did_emplace = true;
    } else {
        size_t num_lkeys;
        size_t num_elements;

        // length must be divisible by hgmem_granularity, which is a power of 2.
        assert((length & ((1ULL << transport->log2_hgmem_granularity) - 1)) == 0);

        num_elements = length >> transport->log2_hgmem_granularity;

        // With user buffers being mmaped at the of the heap, incremently adding to lkeys vector
        // won't be sufficient as buffers from end of heap could be registered. So we resize
        // ibgda_device_lkeys vector to number of chunks  * n_devs_selected and populate entries
        // as they are added.
        size_t chunk_idx = ((char *)buf - (char *)t->heap_base) >> t->log2_hgmem_granularity;
        size_t num_chunks =
            (((char *)buf - (char *)t->heap_base) + length + t->log2_hgmem_granularity - 1) >>
            t->log2_hgmem_granularity;
        if (ibgda_device_lkeys.size() < num_chunks * n_devs_selected) {
            ibgda_device_lkeys.resize(num_chunks * n_devs_selected);
        }
        while (num_elements > 0) {
            for (int i = 0; i < n_devs_selected; i++) {
                device_lkey = ibgda_device_key(handle->dev_mem_handles[i].lkey);
                nvshmemi_ibgda_device_key_t dev_key;
                dev_key.key = device_lkey;
                dev_key.next_addr = (uint64_t)buf + length;
                ibgda_device_lkeys.at(((chunk_idx + num_elements - 1) * n_devs_selected) + i) =
                    dev_key;
            }
            --num_elements;
        }

        did_emplace = true;

        if (ibgda_device_lkeys_d) {
            status = hggcFree(ibgda_device_lkeys_d);
            NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_INTERNAL, out,
                                  "hggcFree failed.\n");
            ibgda_device_lkeys_d = 0;
        }

        num_lkeys = ibgda_device_lkeys.size();

        // Put lkeys in constant memory first for cache optimization
        memcpy(ibgda_device_state->constmem.lkeys, ibgda_device_lkeys.data(),
               std::min<size_t>(num_lkeys, NVSHMEMI_IBGDA_MAX_CONST_LKEYS) *
                   sizeof(nvshmemi_ibgda_device_key_t));

        // If we have overflow, put the rest in global memory
        if (num_lkeys > NVSHMEMI_IBGDA_MAX_CONST_LKEYS) {
            size_t lkeys_array_size =
                sizeof(nvshmemi_ibgda_device_key_t) * (num_lkeys - NVSHMEMI_IBGDA_MAX_CONST_LKEYS);

            nvshmemi_ibgda_device_key_t *data_ptr =
                &ibgda_device_lkeys.data()[NVSHMEMI_IBGDA_MAX_CONST_LKEYS];

            status = hggcMalloc(&ibgda_device_lkeys_d, lkeys_array_size);
            NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                                  "hggcMalloc failed.\n");

            status = hggcMemcpyAsync(ibgda_device_lkeys_d, (const void *)data_ptr, lkeys_array_size,
                                     hggcMemcpyHostToDevice, ibgda_state->my_stream);
            NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_INTERNAL, out,
                                  "Copying lkeys to GPU memory failed.\n");
        }
        ibgda_device_state->globalmem.lkeys = (nvshmemi_ibgda_device_key_t *)ibgda_device_lkeys_d;
    }

    status = hggcStreamSynchronize(ibgda_state->my_stream);
    NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_INTERNAL, out,
                          "stream synchronize failed.\n");

out:
    if (status) {
        if (device_mhandle_d) hggcFree(device_mhandle_d);
        if (did_emplace) {
            if (local_only) {
                // Recoverable
                ibgda_device_local_only_mhandles.pop_back();
            } else {
                // Unrecoverable
                ibgda_device_lkeys.clear();
            }
        }

        for (int i = 0; i < n_devs_selected; ++i) {
            nvshmemt_ib_common_release_mem_handle(
                &ftable, (nvshmem_mem_handle_t *)&handle->dev_mem_handles[i],
                ibgda_state->common.log_level);
        }
    }
    return status;
}

/* =============================================================================
 * Memory handle management end
 * ============================================================================= */

/* =============================================================================
 * Memory object management start
 * ============================================================================= */





void ibgda_gpu_mem_free(struct ibgda_mem_object *mobject) {
    int status = 0;

    if (!mobject) return;

    assert(mobject->mem_type == IBGDA_MEM_TYPE_GPU);

#ifdef NVSHMEM_USE_GDRCOPY
    if (mobject->has_cpu_mapping) {
        assert(use_gdrcopy);

        status = gdrcopy_ftable.unmap(gdr_desc, mobject->mh, mobject->base.cpu_ptr,
                                      mobject->aligned.size);
        if (status) {
            NVSHMEMI_WARN_PRINT("gdr_unmap failed ... Continue\n");
        }

        status = gdrcopy_ftable.unpin_buffer(gdr_desc, mobject->mh);
        if (status) {
            NVSHMEMI_WARN_PRINT("gdr_unpin failed ... Continue\n");
        }
    }
#endif

    status = hggcFree(mobject->base.gpu_ptr);
    HGGC_RUNTIME_ERROR_STRING((hggcError_t)status);

    free(mobject);
}

int ibgda_gpu_mem_alloc(struct ibgda_mem_object **pmobject, size_t size, size_t alignment,
                               bool host_mapping) {
    int status = 0;

    int attr_val;

    void *ptr = 0;
    void *aligned_ptr;
    size_t bufsize = size;
#ifdef NVSHMEM_USE_GDRCOPY
    void *cpu_ptr_base = NULL;
    void *cpu_ptr = NULL;
#endif

    struct ibgda_mem_object *mobject =
        (struct ibgda_mem_object *)calloc(1, sizeof(struct ibgda_mem_object));
    NVSHMEMI_NULL_ERROR_JMP(mobject, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "Unable to allocate a new mobject.\n");

    if (alignment > 0) bufsize = size + alignment - 1;

    // fic2 CQ/WQ backing storage must use the SDK's contiguous allocation path.
    status = ibgda_ops && ibgda_ops->gpu_mem_alloc
                 ? ibgda_ops->gpu_mem_alloc(&ptr, bufsize)
                 : hggcMalloc(&ptr, bufsize);
    NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_INTERNAL, out,
                          "hggcMalloc failed.\n");

    attr_val = 1;
    status =
        HGPFN(ibgda_hggc_syms,
              hgPointerSetAttribute(&attr_val, HG_POINTER_ATTRIBUTE_SYNC_MEMOPS, (HGdeviceptr)ptr));
    NVSHMEMI_NE_ERROR_JMP(status, HGGC_SUCCESS, NVSHMEMX_ERROR_INTERNAL, out,
                          "hgPointerSetAttribute failed.\n");

    status = hggcMemset(ptr, 0, bufsize);
    NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_INTERNAL, out,
                          "hggcMemset failed.\n");

    if (alignment > 0) {
        aligned_ptr = (void *)((size_t)((char *)ptr + alignment - 1) & (~(alignment - 1)));
    } else {
        aligned_ptr = ptr;
    }

    if (host_mapping) {
#ifdef NVSHMEM_USE_GDRCOPY
        if (use_gdrcopy) {
            status = gdrcopy_ftable.pin_buffer(gdr_desc, (unsigned long)aligned_ptr,
                                               ibgda_round_up(size, IBGDA_GPAGE_SIZE), 0, 0,
                                               &mobject->mh);
            NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                  "gdrcopy pin_buffer failed \n");

            status = gdrcopy_ftable.map(gdr_desc, mobject->mh, &cpu_ptr_base, size);
            NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "gdrcopy map failed \n");

            gdr_info_t info;
            status = gdrcopy_ftable.get_info(gdr_desc, mobject->mh, &info);
            NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                  "gdrcopy get_info failed \n");

            // remember that mappings start on a 64KB boundary, so let's
            // calculate the offset from the head of the mapping to the
            // beginning of the buffer
            uintptr_t off;
            off = (uintptr_t)aligned_ptr - info.va;
            cpu_ptr = (void *)((uintptr_t)cpu_ptr_base + off);

            mobject->base.cpu_ptr = cpu_ptr_base;
            mobject->aligned.cpu_ptr = cpu_ptr;
        } else
#endif
        {
            NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_NOT_SUPPORTED, out,
                               "host_mapping is not supported as GDRCopy is disable \n");
        }
    }

    mobject->mem_type = IBGDA_MEM_TYPE_GPU;

    mobject->base.gpu_ptr = ptr;
    mobject->base.size = bufsize;

    mobject->aligned.gpu_ptr = aligned_ptr;
    mobject->aligned.size = size;

    mobject->has_cpu_mapping = host_mapping;
    mobject->has_gpu_mapping = true;
    mobject->has_nic_mapping = false;

    *pmobject = mobject;

out:
    if (status) {
        if (ptr) {
            hggcError_t _status = hggcFree(ptr);
            HGGC_RUNTIME_ERROR_STRING(_status);
        }

        if (mobject) free(mobject);
    }
    return status;
}

void ibgda_host_mem_free(struct ibgda_mem_object *mobject) {
    hggcError_t status;

    if (!mobject) return;

    assert(mobject->mem_type == IBGDA_MEM_TYPE_HOST);

    if (mobject->has_gpu_mapping) {
        status = hggcHostUnregister(mobject->base.cpu_ptr);
        HGGC_RUNTIME_ERROR_STRING(status);
    }

    free(mobject->base.cpu_ptr);

    free(mobject);
}

int ibgda_host_mem_alloc(struct ibgda_mem_object **pmobject, size_t size, size_t alignment,
                                bool gpu_mapping) {
    int status;

    void *ptr = NULL;

    bool did_host_reg = false;
    void *gpu_ptr;

    struct ibgda_mem_object *mobject =
        (struct ibgda_mem_object *)calloc(1, sizeof(struct ibgda_mem_object));
    NVSHMEMI_NULL_ERROR_JMP(mobject, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "Unable to allocate a new mobject.\n");

    status = posix_memalign(&ptr, alignment, size);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out, "posix_memalign failed.\n");

    memset(ptr, 0, size);

    if (gpu_mapping) {
        status = hggcHostRegister(ptr, size, hggcHostRegisterPortable | hggcHostRegisterMapped);
        NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_INTERNAL, out,
                              "hggcHostRegister failed.\n");
        did_host_reg = true;

        status = hggcHostGetDevicePointer(&gpu_ptr, ptr, 0);
        NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_INTERNAL, out,
                              "hggcHostGetDevicePointer failed.\n");

        mobject->base.gpu_ptr = gpu_ptr;
        mobject->aligned.gpu_ptr = gpu_ptr;
        mobject->has_gpu_mapping = true;
    }

    mobject->base.cpu_ptr = ptr;
    mobject->base.size = size;

    mobject->aligned.cpu_ptr = ptr;
    mobject->aligned.size = size;

    mobject->has_cpu_mapping = true;

    *pmobject = mobject;

out:
    if (status) {
        if (did_host_reg) {
            hggcError_t _status = hggcHostUnregister(ptr);
            HGGC_RUNTIME_ERROR_STRING(_status);
        }
        if (ptr) free(ptr);
        if (mobject) free(mobject);
    }
    return status;
}

int ibgda_nic_control_alloc(struct ibgda_mem_object **pmobject, size_t size,
                                          size_t alignment) {
    assert(ibgda_nic_buf_location == IBGDA_MEM_TYPE_GPU ||
           ibgda_nic_buf_location == IBGDA_MEM_TYPE_HOST);
    if (ibgda_nic_buf_location == IBGDA_MEM_TYPE_GPU)
        return ibgda_gpu_mem_alloc(pmobject, size, alignment, false);
    else
        return ibgda_host_mem_alloc(pmobject, size, alignment, true);
}

void ibgda_nic_control_free(struct ibgda_mem_object *mobject) {
    assert(ibgda_nic_buf_location == IBGDA_MEM_TYPE_GPU ||
           ibgda_nic_buf_location == IBGDA_MEM_TYPE_HOST);
    if (ibgda_nic_buf_location == IBGDA_MEM_TYPE_GPU)
        ibgda_gpu_mem_free(mobject);
    else
        ibgda_host_mem_free(mobject);
}















/* troce has no devx UAR object: the doorbell page is plain host memory that was
   registered with the GPU, so only the mapping has to be torn down. */




/* =============================================================================
 * Memory object management end
 * ============================================================================= */

/* =============================================================================
 * CQ management start
 * ============================================================================= */





int ibgda_create_cq(nvshmemt_ibgda_state_t *state, struct ibgda_cq **out,
                    struct ibgda_device *device, int cc) {
    assert(ibgda_ops && ibgda_ops->create_cq);
    return ibgda_ops->create_cq(state, out, device, cc);
}

int ibgda_destroy_cq(struct ibgda_cq *cq) {
    if (!cq) return NVSHMEMX_SUCCESS;
    assert(ibgda_ops && ibgda_ops->destroy_cq);
    return ibgda_ops->destroy_cq(cq);
}

static void ibgda_get_device_cq(nvshmemi_ibgda_device_cq_t *dev_cq, const struct ibgda_cq *gcq) {
    assert(ibgda_ops && ibgda_ops->populate_device_cq);
    dev_cq->cqn = gcq->cqn;
    dev_cq->ncqes = gcq->num_cqe;
    dev_cq->depth = gcq->num_cqe;

    assert(gcq->cq_mobject->has_gpu_mapping);
    dev_cq->cqe = (void *)((uintptr_t)gcq->cq_mobject->aligned.gpu_ptr + gcq->cq_offset);
    ibgda_ops->populate_device_cq(dev_cq, gcq);
}

static int ibgda_qp_rst2init(nvshmemt_ibgda_state_t *state, struct ibgda_ep *ep,
                             const struct ibgda_device *device, int portid) {
    assert(ibgda_ops && ibgda_ops->qp_rst2init);
    return ibgda_ops->qp_rst2init(state, ep, device, portid);
}

/* =============================================================================
 * QPair state transition functions start
 * ============================================================================= */

static int ibgda_dci_init2rtr(nvshmemt_ibgda_state_t *state, struct ibgda_ep *ep,
                               const struct ibgda_device *device, int portid) {
    assert(ibgda_ops && ibgda_ops->dci_init2rtr);
    return ibgda_ops->dci_init2rtr(state, ep, device, portid);
}

static int ibgda_rc_init2rtr(nvshmemt_ibgda_state_t *state, struct ibgda_ep *ep,
                             const struct ibgda_device *device, int portid,
                             struct ibgda_rc_handle *peer) {
    assert(ibgda_ops && ibgda_ops->rc_init2rtr);
    return ibgda_ops->rc_init2rtr(state, ep, device, portid, peer);
}

static int ibgda_qp_rtr2rts(nvshmemt_ibgda_state_t *state, struct ibgda_ep *ep,
                            const struct ibgda_device *device) {
    assert(ibgda_ops && ibgda_ops->qp_rtr2rts);
    return ibgda_ops->qp_rtr2rts(state, ep, device);
}

/* =============================================================================
 * QPair state transition functions end
 * ============================================================================= */

/* =============================================================================
 * Common qpair control structure management functionsstart
 * ============================================================================= */

int ibgda_destroy_internal_buffer(struct ibgda_internal_buffer *internal_buf,
                                         nvshmemt_ibgda_state_t *ibgda_state) {
    int status = 0;

    if (internal_buf->mem_handle) {
        nvshmemt_ib_common_release_mem_handle(&ftable,
                                              (nvshmem_mem_handle_t *)internal_buf->mem_handle,
                                              ibgda_state->common.log_level);
        free(internal_buf->mem_handle);
        internal_buf->mem_handle = nullptr;
    }

    if (internal_buf->mem_object) {
        ibgda_gpu_mem_free(internal_buf->mem_object);
        internal_buf->mem_object = nullptr;
    }

    return status;
}

int ibgda_create_internal_buffer(struct ibgda_internal_buffer *internal_buf,
                                 nvshmemt_ibgda_state_t *ibgda_state,
                                 struct ibgda_device *device, size_t size) {
    int status = 0;
    struct ibgda_mem_object *internal_buf_mobject = NULL;
    struct nvshmemt_ib_common_mem_handle *internal_buf_mhandle = NULL;

    status = ibgda_gpu_mem_alloc(&internal_buf_mobject, size, IBGDA_GPAGE_SIZE, false);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                          "cannot allocate internal buffer.\n");
    internal_buf->mem_object = internal_buf_mobject;

    internal_buf_mhandle =
        (struct nvshmemt_ib_common_mem_handle *)calloc(1, sizeof(*internal_buf_mhandle));
    NVSHMEMI_NULL_ERROR_JMP(internal_buf_mhandle, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "Unable to allocate internal_buf_mhandle.\n");
    internal_buf->mem_handle = internal_buf_mhandle;

    status = ibgda_reg_mem_handle(
        ibgda_state, device, (nvshmem_mem_handle_t *)internal_buf_mhandle,
        (void *)internal_buf_mobject->aligned.gpu_ptr,
        internal_buf_mobject->aligned.size, false);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                          "Unable to register memory for IBGDA transport.\n");

out:
    if (status) {
        ibgda_destroy_internal_buffer(internal_buf, ibgda_state);
    }
    return status;
}





static int ibgda_destroy_qp_shared_objects(struct ibgda_device *device) {
    int status = 0;

    if (device->qp_shared_object.recv_cq) {
        status = ftable.destroy_cq(device->qp_shared_object.recv_cq);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                              "ibgda_destroy_cq failed for recv_cq.\n");
    }

    if (device->qp_shared_object.srq) {
        status = ftable.destroy_srq(device->qp_shared_object.srq);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "destroy_srq failed.\n");
    }

out:
    return status;
}

static int ibgda_create_cq_shared_objects(nvshmemt_ibgda_state_t *state,
                                          struct ibgda_device *device, int n_pes,
                                          int num_rc_eps_per_pe) {
    assert(ibgda_ops);
    return ibgda_ops->create_cq_shared_objects
               ? ibgda_ops->create_cq_shared_objects(state, device, n_pes, num_rc_eps_per_pe)
               : NVSHMEMX_SUCCESS;
}

static int ibgda_create_qp_shared_objects(nvshmemt_ibgda_state_t *state,
                                          struct ibgda_device *device, int n_pes,
                                          int num_rc_eps_per_pe) {
    assert(ibgda_ops);
    return ibgda_ops->create_qp_shared_objects
               ? ibgda_ops->create_qp_shared_objects(state, device, n_pes, num_rc_eps_per_pe)
               : NVSHMEMX_SUCCESS;
}

int ibgda_rc_create_internal_buffer(struct ibgda_ep *ep, nvshmemt_ibgda_state_t *ibgda_state,
                                           struct ibgda_device *device) {
    int status = 0;
    size_t size =
        NVSHMEMI_IBGDA_IBUF_SLOT_SIZE * (ibgda_num_fetch_slots_per_rc + IBGDA_IBUF_RESERVED_SLOTS);

    status = ibgda_create_internal_buffer(&ep->qp_ctrl.internal_buf, ibgda_state, device, size);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                          "ibgda_create_internal_buffer failed.\n");

out:
    return status;
}

/**
 * Create a RC or DCI QP.
 * DCT creation is not handled by this function.
 */

static int ibgda_create_qp(nvshmemt_ibgda_state_t *state, struct ibgda_ep **out,
                           struct ibgda_device *device, int portid, uint32_t qp_idx,
                           nvshmemi_ibgda_device_qp_type_t qp_type, bool shared_rq = true) {
    assert(ibgda_ops && ibgda_ops->create_qp);
    return ibgda_ops->create_qp(state, out, device, portid, qp_idx, qp_type, shared_rq);
}

static int ibgda_get_rc_handle(struct ibgda_rc_handle *rc_handle, const struct ibgda_ep *ep,
                               const struct ibgda_device *device) {
    const struct ibv_port_attr *port_attr = &device->common_device.port_attr[ep->portid - 1];
    const union ibv_gid *gid = &device->common_device.gid_info[ep->portid - 1].local_gid;

    assert(ep->qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_RC || ep->qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_TROCE_RC);

    rc_handle->qpn = ep->qpn;
    rc_handle->lid = port_attr->lid;
    rc_handle->mtu = port_attr->active_mtu;
    /* Always store GID info so IB peers with GRH routing can exchange it. */
    rc_handle->spn = gid->global.subnet_prefix;
    rc_handle->iid = gid->global.interface_id;

    return 0;
}

static int ibgda_destroy_dct_shared_objects(struct ibgda_device *device) {
    return ibgda_ops->destroy_dct_shared_objects
               ? ibgda_ops->destroy_dct_shared_objects(device) : NVSHMEMX_SUCCESS;
}

static int ibgda_create_dct_shared_objects(nvshmemt_ibgda_state_t *state,
                                           struct ibgda_device *device, int portid) {
    assert(ibgda_ops->create_dct_shared_objects);
    return ibgda_ops->create_dct_shared_objects(state, device, portid);
}

static int ibgda_create_dct(nvshmemt_ibgda_state_t *state, struct ibgda_ep **out,
                            const struct ibgda_device *device, int portid) {
    assert(ibgda_ops->create_dct);
    return ibgda_ops->create_dct(state, out, device, portid);
}

static int ibgda_get_dct_handle(struct ibgda_dct_handle *out, const struct ibgda_ep *ep,
                                const struct ibgda_device *device) {
    assert(ibgda_ops->get_dct_handle);
    return ibgda_ops->get_dct_handle(out, ep, device);
}

/* =============================================================================
 * SHARED RESOURCE HELPER FUNCTIONS
 * ============================================================================= */

static int ibgda_get_hggc_device_attributes(HGdevice *gpu_device_id, int *warp_size, int *mtpb,
                                            int *mpc) {
    int status = 0;

    /* Get HGGC information start */
    if (HGPFN(ibgda_hggc_syms, hgCtxGetDevice(gpu_device_id))) {
        NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "hgCtxGetDevice failed.\n");
    }

    if (hggcDeviceGetAttribute(warp_size, hggcDevAttrWarpSize, *gpu_device_id)) {
        NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "querying warp size failed.");
    }

    if (hggcDeviceGetAttribute(mtpb, hggcDevAttrMaxThreadsPerBlock, *gpu_device_id)) {
        NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                           "query max threads per block fail.");
    }

    if (hggcDeviceGetAttribute(mpc, hggcDevAttrMultiProcessorCount, *gpu_device_id)) {
        NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "query mpc count fail.");
    }
    /* Get HGGC information end */

out:
    return status;
}

/* =============================================================================
 * DCT HELPER FUNCTIONS
 * ============================================================================= */

static int ibgda_validate_dct_endpoints(nvshmemt_ibgda_state_t *ibgda_state,
                                        struct ibgda_device *device, int num_selected_devs) {
    int status = 0;
    int num_dct_eps = ibgda_state->common.options->IBGDA_NUM_DCT;

    /* DCT endpoint validation start */
    if ((num_dct_eps * num_selected_devs) < 2) {
        NVSHMEMI_WARN_PRINT("NVSHMEM_IBGDA_NUM_DCT < 2 and may impact performance.");
    }

    /* Set device DCT information */
    device->dct.num_eps = num_dct_eps;
    /* DCT endpoint validation end */

    return status;
}

static int ibgda_allocate_dct_structures(struct ibgda_device *device, int n_pes) {
    int status = 0;

    /* allocate DCT device structs start */
    device->dct.dct_handles = (struct ibgda_dct_handle *)calloc(device->dct.num_eps * n_pes,
                                                                sizeof(*device->dct.dct_handles));
    NVSHMEMI_NULL_ERROR_JMP(device->dct.dct_handles, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "allocation of dct_handles failed.");

    device->dct.eps = (struct ibgda_ep **)calloc(device->dct.num_eps, sizeof(*device->dct.eps));
    NVSHMEMI_NULL_ERROR_JMP(device->dct.eps, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "allocation of dct.eps failed.");
    /* allocate DCT device structs end */

out:
    return status;
}

static int ibgda_setup_dct_endpoints(nvshmemt_ibgda_state_t *ibgda_state,
                                     struct ibgda_device *device, int portid,
                                     nvshmem_transport_t t) {
    int status = 0;
    struct ibgda_dct_handle *local_dct_handles = NULL;

    /* allocate local DCT handles start */
    local_dct_handles =
        (struct ibgda_dct_handle *)calloc(device->dct.num_eps, sizeof(*local_dct_handles));
    NVSHMEMI_NULL_ERROR_JMP(local_dct_handles, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "allocation of local_dct_handles failed.\n");
    /* allocate local DCT handles end */

    /* create DCTs start */
    for (int i = 0; i < device->dct.num_eps; ++i) {
        status = ibgda_create_dct(ibgda_state, &device->dct.eps[i], device, portid);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                              "ibgda_create_dct failed on DCT #%d.", i);

        status = ibgda_get_dct_handle(&local_dct_handles[i], device->dct.eps[i], device);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                              "ibgda_get_dct_handle failed on DCT #%d.", i);
    }
    /* create DCTs end */

    /* Gather DCT handles start */
    status =
        t->boot_handle->allgather((void *)local_dct_handles, (void *)device->dct.dct_handles,
                                  sizeof(*local_dct_handles) * device->dct.num_eps, t->boot_handle);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "allgather of dct failed.");
    /* Gather DCT handles end */

out:
    if (local_dct_handles) {
        free(local_dct_handles);
    }
    return status;
}

static int ibgda_populate_dct_gpu_data(nvshmemt_ibgda_state_t *ibgda_state,
                                       nvshmemi_ibgda_device_dct_t *dct_h, int num_dct_handles) {
    int status = 0;
    int n_devs_selected = ibgda_state->n_devs_selected;

    /* Get and store DCT information start */
    for (int i = 0; i < num_dct_handles / n_devs_selected; ++i) {
        for (int j = 0; j < n_devs_selected; j++) {
            int arr_idx = i * n_devs_selected + j;
            int dev_idx = ibgda_state->selected_dev_ids[j];
            struct ibgda_device *device =
                (struct ibgda_device *)ibgda_state->common.devices + dev_idx;
            ibgda_get_device_dct(&dct_h[arr_idx], &device->dct.dct_handles[i], device);
        }
    }
    /* Get and store DCT information end */

    return status;
}

static int ibgda_setup_dct_gpu_state(nvshmemt_ibgda_state_t *ibgda_state, nvshmem_transport_t t,
                                     int *num_dct_handles, int *num_dct_non_cache_handles,
                                     nvshmemi_ibgda_device_dct_t **dct_h,
                                     nvshmemi_ibgda_device_dct_t **dct_d) {
    int status = 0;
    int n_pes = t->n_pes;
    int n_devs_selected = ibgda_state->n_devs_selected;

    /* Calculate DCT buffer sizes start */
    *num_dct_handles = 0;
    for (int j = 0; j < n_devs_selected; j++) {
        int dev_idx = ibgda_state->selected_dev_ids[j];
        struct ibgda_device *device = (struct ibgda_device *)ibgda_state->common.devices + dev_idx;
        *num_dct_handles += device->dct.num_eps * n_pes;
    }

    if (*num_dct_handles > NVSHMEMI_IBGDA_MAX_CONST_DCTS) {
        *num_dct_non_cache_handles = *num_dct_handles - NVSHMEMI_IBGDA_MAX_CONST_DCTS;
    } else {
        *num_dct_non_cache_handles = 0;
    }
    /* Calculate DCT buffer sizes end */

    /* Allocate DCT host memory start */
    if (*dct_h == NULL) {
        *dct_h = (nvshmemi_ibgda_device_dct_t *)calloc(*num_dct_handles, sizeof(**dct_h));
        NVSHMEMI_NULL_ERROR_JMP(*dct_h, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                                "dct calloc err.");
        /* Allocate DCT host memory end */
        /* Allocate DCT device memory start */
        if (*num_dct_non_cache_handles > 0) {
            status = hggcMalloc(dct_d, *num_dct_non_cache_handles * sizeof(**dct_d));
            NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                                  "dct_d allocation failed.\n");
        }
    }
    /* Allocate DCT device memory end */

out:
    return status;
}

static int ibgda_copy_dct_gpu_data(nvshmemt_ibgda_state_t *ibgda_state,
                                   nvshmemi_ibgda_device_dct_t *dct_h,
                                   nvshmemi_ibgda_device_dct_t *dct_d, int num_dct_handles,
                                   int num_dct_non_cache_handles,
                                   nvshmemi_ibgda_device_state_t *ibgda_device_state_h) {
    int status = 0;

    /* Cache DCTs in constant memory start */
    memcpy(ibgda_device_state_h->constmem.dcts, dct_h,
           sizeof(*dct_h) * std::min(num_dct_handles, NVSHMEMI_IBGDA_MAX_CONST_DCTS));
    /* Cache DCTs in constant memory end */

    /* Copy host side structs to device side structs start */
    /* Add the rest of DCTs to global memory */
    if (num_dct_non_cache_handles > 0) {
        const void *dct_h_ptr = (const void *)&dct_h[NVSHMEMI_IBGDA_MAX_CONST_DCTS];
        status = hggcMemcpyAsync(dct_d, dct_h_ptr, sizeof(*dct_d) * num_dct_non_cache_handles,
                                 hggcMemcpyHostToDevice, ibgda_state->my_stream);
        NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_INTERNAL, out, "dct copy err.");
    }
    /* Copy host side structs to device side structs end */

out:
    return status;
}

/* =============================================================================
 * DCI HELPER FUNCTIONS
 * ============================================================================= */

static int ibgda_calculate_dci_endpoints(nvshmemt_ibgda_state_t *ibgda_state,
                                         struct ibgda_device *device, int n_pes, int warp_size,
                                         int mpc) {
    int status = 0;
    int num_dci_eps = ibgda_state->common.options->IBGDA_NUM_DCI;
    int num_shared_dci_eps = ibgda_state->common.options->IBGDA_NUM_SHARED_DCI;
    nvshmemi_ibgda_device_qp_map_type_t dc_map_type;

    /* Parse DCI mapping type start */
    status = ibgda_parse_qp_map_by(&dc_map_type, ibgda_state->common.options->IBGDA_DCI_MAP_BY);
    NVSHMEMI_NZ_ERROR_JMP(status, status, out, "IBGDA_DCI_MAP_BY is not valid.");
    INFO(ibgda_state->common.log_level, "IBGDA_DCI_MAP_BY is set to %s.",
         ibgda_state->common.options->IBGDA_DCI_MAP_BY);
    /* Parse DCI mapping type end */

    /* DCI endpoint calculation and validation start */
    if (ibgda_num_fetch_slots_per_dci < warp_size) {
        NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INVALID_VALUE, out,
                           "NVSHMEM_IBGDA_NUM_FETCH_SLOTS_PER_DCI must be at least %d.\n",
                           warp_size);
    }

    if (num_dci_eps <= 0) {
        switch (dc_map_type) {
            case NVSHMEMI_IBGDA_DEVICE_QP_MAP_TYPE_CTA:
            case NVSHMEMI_IBGDA_DEVICE_QP_MAP_TYPE_SM:
                num_dci_eps = mpc;
                break;
            case NVSHMEMI_IBGDA_DEVICE_QP_MAP_TYPE_WARP:
                num_dci_eps = mpc * warp_size;
                break;
            case NVSHMEMI_IBGDA_DEVICE_QP_MAP_TYPE_DCT:
                num_dci_eps = device->dct.num_eps * n_pes;
                break;
            default:
                NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INVALID_VALUE, out,
                                   "NVSHMEM_IBGDA_DCI_MAP_BY=%s is not supported.\n",
                                   ibgda_state->common.options->IBGDA_DCI_MAP_BY);
                break;
        }
        num_dci_eps = num_dci_eps + num_shared_dci_eps;
    }
    assert(num_dci_eps > 0);

    /* Validate DCI configuration */
    if (num_shared_dci_eps > num_dci_eps) {
        NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INVALID_VALUE, out,
                           "IBGDA_NUM_SHARED_DCI > IBGDA_NUM_DCI.");
    }

    /* Set device DCI information */
    device->dci.map_by = dc_map_type;
    device->dci.num_eps = num_dci_eps;
    device->dci.num_shared_eps = num_shared_dci_eps;
    /* DCI endpoint calculation and validation end */

out:
    return status;
}

static int ibgda_allocate_dci_structures(struct ibgda_device *device) {
    int status = 0;

    /* allocate DCI device structs start */
    device->dci.eps = (struct ibgda_ep **)calloc(device->dci.num_eps, sizeof(*device->dci.eps));
    NVSHMEMI_NULL_ERROR_JMP(device->dci.eps, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "allocation of dci.eps failed.");
    /* allocate DCI device structs end */

out:
    return status;
}

static int ibgda_setup_dci_endpoints(nvshmemt_ibgda_state_t *ibgda_state,
                                     struct ibgda_device *device, int portid) {
    int status = 0;

    /* create and assign DCIs start */
    INFO(ibgda_state->common.log_level, "Creating %d DCI QPs (shared: %d, exclusive: %d)",
         device->dci.num_eps, device->dci.num_shared_eps,
         device->dci.num_eps - device->dci.num_shared_eps);

    for (int i = 0; i < device->dci.num_eps; ++i) {
        status = ibgda_create_qp(ibgda_state, &device->dci.eps[i], device, portid, i,
                                 NVSHMEMI_IBGDA_DEVICE_QP_TYPE_DCI, ibgda_state->common.options->SHARED_RQ);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                              "ibgda_create_dci failed on DCI #%d.", i);
    }

    // Transition DCI to RTS.
    for (int i = 0; i < device->dci.num_eps; ++i) {
        status = ibgda_qp_rst2init(ibgda_state, device->dci.eps[i], device, portid);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                              "ibgda_qp_rst2init failed on DCI #%d.", i);

        status = ibgda_dci_init2rtr(ibgda_state, device->dci.eps[i], device, portid);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                              "ibgda_dci_init2rtr failed on DCI #%d.", i);

        status = ibgda_qp_rtr2rts(ibgda_state, device->dci.eps[i], device);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                              "ibgda_qp_rtr2rts failed on DCI #%d.", i);
    }
    /* create and assign DCIs end */

out:
    return status;
}

static int ibgda_destroy_dci_internal_buffer(nvshmemt_ibgda_state_t *ibgda_state,
                                             struct ibgda_device *device) {
    int status = 0;
    status = ibgda_destroy_internal_buffer(&device->dci.dci_ctrl.internal_buf, ibgda_state);
    return status;
}

static int ibgda_create_dci_internal_buffer(nvshmemt_ibgda_state_t *ibgda_state,
                                            struct ibgda_device *device) {
    int status = 0;

    size_t size_per_dci =
        NVSHMEMI_IBGDA_IBUF_SLOT_SIZE * (ibgda_num_fetch_slots_per_dci + IBGDA_IBUF_RESERVED_SLOTS);
    size_t buf_size = (size_per_dci * device->dci.num_eps);

    status = ibgda_create_internal_buffer(&device->dci.dci_ctrl.internal_buf, ibgda_state, device,
                                          buf_size);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                          "ibgda_create_internal_dci_buffer failed.\n");

out:
    if (status) {
        ibgda_destroy_internal_buffer(&device->dci.dci_ctrl.internal_buf, ibgda_state);
    }
    return status;
}

static int ibgda_destroy_dci_shared_objects(nvshmemt_ibgda_state_t *ibgda_state,
                                            struct ibgda_device *device) {
    int status = 0;
    status = ibgda_destroy_dci_internal_buffer(ibgda_state, device);

    ibgda_destroy_qp_mobjects(&device->dci.dci_ctrl);
    return status;
}

static int ibgda_create_dci_shared_objects(nvshmemt_ibgda_state_t *ibgda_state,
                                           struct ibgda_device *device) {
    int status = 0;

    status = ibgda_create_dci_internal_buffer(ibgda_state, device);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                          "ibgda_create_dci_internal_buffer failed.\n");

    status =
        ibgda_create_qp_mobjects(&device->dci.dci_ctrl, ibgda_state, device, device->dci.num_eps);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                          "ibgda_create_qp_mobjects failed.\n");

out:
    return status;
}

static int ibgda_populate_dci_gpu_data(nvshmemt_ibgda_state_t *ibgda_state,
                                       nvshmemi_ibgda_device_qp_t *dci_h,
                                       nvshmemi_ibgda_device_qp_t *dci_d,
                                       nvshmemi_ibgda_device_cq_t *cq_h,
                                       nvshmemi_ibgda_device_cq_t *cq_d, int num_dci_handles) {
    int status = 0;
    int n_devs_selected = ibgda_state->n_devs_selected;
    int cq_idx = 0;
    const size_t mvars_offset = offsetof(nvshmemi_ibgda_device_qp_t, mvars);
    const size_t prod_idx_offset = offsetof(nvshmemi_ibgda_device_qp_management_t, tx_wq.prod_idx);
    const size_t cons_t_offset = offsetof(nvshmemi_ibgda_device_qp_management_t, tx_wq.cons_idx);
    const size_t wqe_h_offset = offsetof(nvshmemi_ibgda_device_qp_management_t, tx_wq.resv_head);
    const size_t wqe_t_offset = offsetof(nvshmemi_ibgda_device_qp_management_t, tx_wq.ready_head);

    /* Get and store DCI information start */
    for (int i = 0; i < num_dci_handles / n_devs_selected; ++i) {
        for (int j = 0; j < n_devs_selected; j++) {
            int arr_idx = i * n_devs_selected + j;
            int dev_idx = ibgda_state->selected_dev_ids[j];
            struct ibgda_device *device =
                (struct ibgda_device *)ibgda_state->common.devices + dev_idx;
            uintptr_t base_mvars_d_addr = (uintptr_t)(&dci_d[arr_idx]) + mvars_offset;

            ibgda_get_device_qp(ibgda_state, &dci_h[arr_idx], device, device->dci.eps[i],
                                i - device->dci.num_eps, j);
            dci_h[arr_idx].tx_wq.cq = &cq_d[cq_idx];
            TRACE(ibgda_state->common.log_level, "Populating DCI at qp_idx #%d, cq_idx #%d",
                  arr_idx, cq_idx);

            ibgda_get_device_cq(&cq_h[cq_idx], device->dci.eps[i]->send_cq);
            cq_h[cq_idx].cons_idx = (uint64_t *)(base_mvars_d_addr + cons_t_offset);
            cq_h[cq_idx].resv_head = (uint64_t *)(base_mvars_d_addr + wqe_h_offset);
            cq_h[cq_idx].ready_head = (uint64_t *)(base_mvars_d_addr + wqe_t_offset);
            cq_h[cq_idx].qpn = dci_h[arr_idx].qpn;
            cq_h[cq_idx].qp_type = dci_h[arr_idx].qp_type;
            dci_h[arr_idx].tx_wq.prod_idx = (uint64_t *)(base_mvars_d_addr + prod_idx_offset);
            cq_h[cq_idx].prod_idx = (uint64_t *)(base_mvars_d_addr + prod_idx_offset);

            ++cq_idx;
        }
    }

    assert(cq_idx == num_dci_handles);
    /* Get and store DCI information end */

    return status;
}

static int ibgda_setup_dci_gpu_state(nvshmemt_ibgda_state_t *ibgda_state, int *num_dci_handles,
                                     int *num_shared_dci_handles,
                                     nvshmemi_ibgda_device_qp_t **dci_h,
                                     nvshmemi_ibgda_device_qp_t **dci_d) {
    int status = 0;
    int n_devs_selected = ibgda_state->n_devs_selected;

    /* Calculate DCI buffer sizes start */
    *num_dci_handles = 0;
    *num_shared_dci_handles = 0;
    for (int j = 0; j < n_devs_selected; j++) {
        int dev_idx = ibgda_state->selected_dev_ids[j];
        struct ibgda_device *device = (struct ibgda_device *)ibgda_state->common.devices + dev_idx;
        *num_dci_handles += device->dci.num_eps;
        *num_shared_dci_handles += device->dci.num_shared_eps;
    }
    assert(*num_dci_handles - *num_shared_dci_handles >= 0);
    /* Calculate DCI buffer sizes end */

    if (*dci_h == NULL) {
        /* Allocate DCI host memory start */
        *dci_h = (nvshmemi_ibgda_device_qp_t *)calloc(*num_dci_handles, sizeof(**dci_h));
        NVSHMEMI_NULL_ERROR_JMP(*dci_h, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                                "dci calloc err.");
        for (int i = 0; i < *num_dci_handles; i++) {
            nvshmemi_init_ibgda_device_qp((*dci_h)[i]);
        }
        /* Allocate DCI host memory end */

        /* Allocate DCI device memory start */
        status = hggcMalloc(dci_d, *num_dci_handles * sizeof(**dci_d));
        NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                              "dci hggcM err.");
        /* Allocate DCI device memory end */
    }

out:
    return status;
}

static int ibgda_copy_dci_gpu_data(nvshmemt_ibgda_state_t *ibgda_state,
                                   nvshmemi_ibgda_device_qp_t *dci_h,
                                   nvshmemi_ibgda_device_qp_t *dci_d, int num_dci_handles) {
    int status = 0;

    /* Copy host side structs to device side structs start */
    status = hggcMemcpyAsync(dci_d, (const void *)dci_h, sizeof(*dci_h) * num_dci_handles,
                             hggcMemcpyHostToDevice, ibgda_state->my_stream);
    NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_INTERNAL, out, "dci copy err.");
    /* Copy host side structs to device side structs end */

out:
    return status;
}

/* =============================================================================
 * RC (Reliable Connection) HELPER FUNCTIONS
 * ============================================================================= */

static int ibgda_calculate_rc_endpoints(nvshmemt_ibgda_state_t *ibgda_state,
                                        struct ibgda_device *device, int warp_size) {
    int status = 0;
    int num_rc_eps_per_pe = ibgda_state->common.options->IBGDA_NUM_RC_PER_PE;
    nvshmemi_ibgda_device_qp_map_type_t rc_map_type;

    /* RC endpoint calculation and validation start */
    if (num_rc_eps_per_pe < 0) {
        return NVSHMEMX_SUCCESS;
    } else {
        /* Parse RC mapping type start */
        status = ibgda_parse_qp_map_by(&rc_map_type, ibgda_state->common.options->IBGDA_RC_MAP_BY);
        NVSHMEMI_NZ_ERROR_JMP(status, status, out, "IBGDA_RC_MAP_BY is not valid.");
        INFO(ibgda_state->common.log_level, "IBGDA_RC_MAP_BY is set to %s.",
             ibgda_state->common.options->IBGDA_RC_MAP_BY);
        /* Parse RC mapping type end */
        if (ibgda_num_fetch_slots_per_rc < warp_size) {
            NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INVALID_VALUE, out,
                               "NVSHMEM_IBGDA_NUM_FETCH_SLOTS_PER_RC must be at least %d.\n",
                               warp_size);
        }

        switch (rc_map_type) {
            case NVSHMEMI_IBGDA_DEVICE_QP_MAP_TYPE_CTA:
            case NVSHMEMI_IBGDA_DEVICE_QP_MAP_TYPE_SM:
            case NVSHMEMI_IBGDA_DEVICE_QP_MAP_TYPE_WARP:
                break;
            default:
                NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INVALID_VALUE, out,
                                   "NVSHMEM_IBGDA_RC_MAP_BY=%s is not supported.\n",
                                   ibgda_state->common.options->IBGDA_RC_MAP_BY);
                break;
        }
    }

    /* Set device RC information */
    device->rc.map_by = rc_map_type;
    /* RC endpoint calculation and validation end */

out:
    return status;
}

static int ibgda_allocate_rc_structures(nvshmem_transport_t t, struct ibgda_device *device,
                                        int num_rc_eps) {
    int status = 0;
    int n_pes = t->n_pes;

    if (num_rc_eps <= 0) {
        return NVSHMEMX_SUCCESS;
    }

    if (device->rc.eps == NULL) {
        device->rc.eps = (struct ibgda_ep **)calloc(num_rc_eps, sizeof(*device->rc.eps));
    } else {
        size_t old_size = device->rc.num_eps_per_pe * n_pes;
        size_t new_size = old_size + num_rc_eps;
        struct ibgda_ep **eps =
            (struct ibgda_ep **)realloc(device->rc.eps, new_size * sizeof(*device->rc.eps));
        NVSHMEMI_NULL_ERROR_JMP(eps, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                                "allocation of rc.eps failed.");
        device->rc.eps = eps;
        memset(&device->rc.eps[old_size], 0, num_rc_eps * sizeof(*device->rc.eps));
    }
    NVSHMEMI_NULL_ERROR_JMP(device->rc.eps, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "allocation of rc.eps failed.");
    /* allocate RC device structs end */

out:
    return status;
}

static bool ibgda_skip_rc_peer(int pe, int mype) {
    return pe == mype && ibgda_ops->provider != NIC_PROVIDER_TROCE;
}

static int ibgda_setup_rc_endpoints(nvshmemt_ibgda_state_t *ibgda_state,
                                    struct ibgda_device *device, int portid, nvshmem_transport_t t,
                                    int num_eps_per_pe) {
    int status = 0;
    int mype = t->my_pe;
    int n_pes = t->n_pes;
    int num_rc_eps = num_eps_per_pe * n_pes;
    struct ibgda_rc_handle *local_rc_handles = NULL;
    struct ibgda_rc_handle *peer_ep_handles = NULL;
    const uint32_t masked = device->is_troce && !ibgda_state->common.options->DISABLE_IB_NATIVE_ATOMICS
                                ? troce_masked_capability(device->common_device.device_attr)
                                : 0;
    int rc_first_index = device->rc.num_eps_per_pe * n_pes;
    int global_rc_first_index = ibgda_state->cur_qp_index;

    if (num_rc_eps <= 0) {
        return NVSHMEMX_SUCCESS;
    }

    /* allocate RC handles start */
    local_rc_handles = (struct ibgda_rc_handle *)calloc(num_rc_eps, sizeof(*local_rc_handles));
    NVSHMEMI_NULL_ERROR_JMP(local_rc_handles, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "allocation of local_rc_handles failed.\n");
    peer_ep_handles = (struct ibgda_rc_handle *)calloc(num_rc_eps, sizeof(*peer_ep_handles));
    NVSHMEMI_NULL_ERROR_JMP(peer_ep_handles, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                           "allocation of peer_ep_handles failed.\n");
    /* allocate local RC handles end */

    /* create and assign RCs start */
    /* Spread RC traffic over the ports of a bonded NIC when the device advertises
       out-of-order data placement. troce does not support it, and a shared RQ
       cannot absorb the doubled receive queue. */
    if (ibgda_ops->supports_dci_dct &&
        ibgda_ops->supports_qp_ooo &&
        ibgda_ops->supports_qp_ooo(device->common_device.context) &&
        ibgda_state->common.options->IBGDA_ENABLE_MULTI_PATH &&
        !ibgda_state->common.options->SHARED_RQ) {
        device->enable_multi_path = true;
        INFO(ibgda_state->common.log_level, "Enabling DP ordering for ibgda RC QP");
    }

    INFO(ibgda_state->common.log_level, "Creating %d RC QPs", num_eps_per_pe);
    for (int i = 0; i < num_eps_per_pe; ++i) {
        for (int j = 0; j < n_pes; ++j) {
            // TROCE uses the self slot for read visibility flushes.
            int dst_pe = (i * n_pes + 1 + mype + j) % n_pes;
            if (ibgda_skip_rc_peer(dst_pe, mype)) continue;
            int mapped_i = rc_first_index + i * n_pes + dst_pe;
            int local_mapped_i = i + num_eps_per_pe * dst_pe;
            /* mapped_i indexes this device's RC array; global_mapped_i indexes rc_h/rc_d. */
            int global_mapped_i = global_rc_first_index + i * n_pes + dst_pe;

            TRACE(ibgda_state->common.log_level,
                  "dst_pe: %d, mapped_i: %d, local_mapped_i: %d, global_mapped_i: %d",
                  dst_pe, mapped_i, local_mapped_i, global_mapped_i);
            status = ibgda_create_qp(ibgda_state, &device->rc.eps[mapped_i], device, portid,
                                     global_mapped_i, NVSHMEMI_IBGDA_DEVICE_QP_TYPE_RC, ibgda_state->common.options->SHARED_RQ);
            NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                  "ibgda_create_rc failed on RC #%d.", global_mapped_i);

            local_rc_handles[local_mapped_i].troce_masked = masked;
            status = ibgda_get_rc_handle(&local_rc_handles[local_mapped_i],
                                         device->rc.eps[mapped_i], device);
            NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                  "ibgda_get_rc_handle failed on RC #%d.", global_mapped_i);
        }
    }

    status = t->boot_handle->alltoall((void *)local_rc_handles, (void *)peer_ep_handles,
                                      sizeof(*local_rc_handles) * num_eps_per_pe, t->boot_handle);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "alltoall of rc failed.");

    // All selected RC paths must agree, including later explicit QPs. Never
    // add a conditional collective that an older plugin would not enter.
    if (device->is_troce) {
        static_assert(sizeof(ibgda_rc_handle) == 32 && offsetof(ibgda_rc_handle, spn) == 16,
                      "RC handle ABI changed");
        auto *state = static_cast<nvshmemi_ibgda_device_state_t *>(t->type_specific_shared_state);
        bool enabled = masked == TROCE_MASKED_V1;
        for (int i = 0; i < num_rc_eps; ++i)
            enabled = troce_masked_agreed(enabled, peer_ep_handles[i].troce_masked);
        state->troce_masked_atomics = enabled && (!global_rc_first_index || state->troce_masked_atomics);
        INFO(ibgda_state->common.log_level, "TROCE IBGDA masked local=%d negotiated=%d",
             masked != 0, state->troce_masked_atomics);
    }

    for (int i = 0; i < num_eps_per_pe; ++i) {
        for (int j = 0; j < n_pes; ++j) {
            int ep_index = rc_first_index + i * n_pes + j;
            int peer_handle_index = num_eps_per_pe * j + i;
            // Other providers do not allocate a self endpoint.
            if (ibgda_skip_rc_peer(j, mype)) {
                continue;
            }
            TRACE(ibgda_state->common.log_level,
                  "Resetting and initializing RC #%d with qp_idx #%d QPN: %d", ep_index,
                  device->rc.eps[ep_index]->user_index, device->rc.eps[ep_index]->qpn);
            TRACE(ibgda_state->common.log_level, "local QPN: %d, remote handle QPN: %d",
                  device->rc.eps[ep_index]->qpn, peer_ep_handles[peer_handle_index].qpn);
            status = ibgda_qp_rst2init(ibgda_state, device->rc.eps[ep_index], device, portid);
            NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                  "ibgda_qp_rst2init failed on RC #%d.", ep_index);

            status = ibgda_rc_init2rtr(ibgda_state, device->rc.eps[ep_index], device, portid,
                                       &peer_ep_handles[peer_handle_index]);
            NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                  "ibgda_rc_init2rtr failed on RC #%d.", ep_index);

            status = ibgda_qp_rtr2rts(ibgda_state, device->rc.eps[ep_index], device);
            NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                  "ibgda_qp_rtr2rts failed on RC #%d.", ep_index);
        }
    }
    /* create and assign RCs end */
    device->rc.num_eps_per_pe += num_eps_per_pe;
    ibgda_state->cur_qp_index += num_rc_eps;

out:
    if (status) {
        for (int i = 0; i < num_rc_eps; ++i) {
            int ep_index = rc_first_index + i;
            if (device->rc.eps && device->rc.eps[ep_index]) {
                int destroy_status = ibgda_destroy_ep(device->rc.eps[ep_index], ibgda_state);
                if (destroy_status) {
                    NVSHMEMI_ERROR_PRINT("ibgda_destroy_ep failed while rolling back RC #%d.\n",
                                         ep_index);
                }
                device->rc.eps[ep_index] = NULL;
            }
        }
    }
    if (local_rc_handles) {
        free(local_rc_handles);
    }
    if (peer_ep_handles) {
        free(peer_ep_handles);
    }
    return status;
}

static int ibgda_populate_rc_gpu_data(nvshmemt_ibgda_state_t *ibgda_state, nvshmem_transport_t t,
                                      nvshmemi_ibgda_device_qp_t *rc_h,
                                      nvshmemi_ibgda_device_qp_t *rc_d,
                                      nvshmemi_ibgda_device_cq_t *cq_h,
                                      nvshmemi_ibgda_device_cq_t *cq_d, int num_rc_handles) {
    int status = 0;
    int n_pes = t->n_pes;
    int mype = t->my_pe;
    int n_devs_selected = ibgda_state->n_devs_selected;
    int num_rc_handles_populated = 0;
    int first_rc_cq_index = 0;
    const size_t mvars_offset = offsetof(nvshmemi_ibgda_device_qp_t, mvars);
    const size_t prod_idx_offset = offsetof(nvshmemi_ibgda_device_qp_management_t, tx_wq.prod_idx);
    const size_t cons_t_offset = offsetof(nvshmemi_ibgda_device_qp_management_t, tx_wq.cons_idx);
    const size_t cq_tail_t_offset = offsetof(nvshmemi_ibgda_device_qp_management_t, tx_wq.cq_tail);
    const size_t wqe_h_offset = offsetof(nvshmemi_ibgda_device_qp_management_t, tx_wq.resv_head);
    const size_t wqe_t_offset = offsetof(nvshmemi_ibgda_device_qp_management_t, tx_wq.ready_head);
    const size_t rx_resv_head_offset = offsetof(nvshmemi_ibgda_device_qp_management_t, rx_wq.resv_head);
    const size_t rx_cons_offset = offsetof(nvshmemi_ibgda_device_qp_management_t, rx_wq.cons_idx);

    /* CQs for all DCIs are packed before CQs for any RCs. */
    for (int i = 0; i < n_devs_selected; i++) {
        int dev_idx = ibgda_state->selected_dev_ids[i];
        struct ibgda_device *device = (struct ibgda_device *)ibgda_state->common.devices + dev_idx;
        first_rc_cq_index += device->dci.num_eps;
    }

    /* Get and store RC information start */
    if (num_rc_handles > 0) {
        for (int i = 0; i < n_devs_selected; i++) {
            int dev_idx = ibgda_state->selected_dev_ids[i];
            struct ibgda_device *device =
                (struct ibgda_device *)ibgda_state->common.devices + dev_idx;
            for (int j = 0; j < device->rc.num_eps_per_pe * n_pes; j++) {
                num_rc_handles_populated++;
                if (ibgda_skip_rc_peer(j % n_pes, mype)) {
                    continue;
                }
                int ep_index = j;
                ibgda_ep *ep = device->rc.eps[ep_index];
                int qp_index = ep->user_index;
                // Each RC owns a send CQ and a receive CQ. qp_index includes
                // loopback slots, so keep their two CQ slots disjoint too.
                int my_cq_index = first_rc_cq_index + 2 * qp_index;

                TRACE(ibgda_state->common.log_level,
                      "Populating RC at ep_index #%d, qp_idx #%d, cq_idx #%d ptr: %p", ep_index,
                      qp_index, my_cq_index, &rc_h[qp_index]);

                uintptr_t base_mvars_d_addr = (uintptr_t)(&rc_d[qp_index]) + mvars_offset;
                assert(qp_index < num_rc_handles);

                ibgda_get_device_qp(ibgda_state, &rc_h[qp_index], device, ep, ep_index, i);
                TRACE(ibgda_state->common.log_level,
                      "Populating RC at ep_index #%d, qp_idx #%d, qpn: %u, qp_type: %u", ep_index,
                      qp_index, rc_h[qp_index].qpn, rc_h[qp_index].qp_type);

                rc_h[qp_index].tx_wq.cq = &cq_d[my_cq_index];
                ibgda_get_device_cq(&cq_h[my_cq_index], ep->send_cq);
                cq_h[my_cq_index].cons_idx = (uint64_t *)(base_mvars_d_addr + cons_t_offset);
                cq_h[my_cq_index].resv_head = (uint64_t *)(base_mvars_d_addr + wqe_h_offset);
                cq_h[my_cq_index].ready_head = (uint64_t *)(base_mvars_d_addr + wqe_t_offset);
                cq_h[my_cq_index].cq_tail = (uint64_t *)(base_mvars_d_addr + cq_tail_t_offset);
                cq_h[my_cq_index].qpn = rc_h[qp_index].qpn;
                cq_h[my_cq_index].qp_type = rc_h[qp_index].qp_type;

                TRACE(ibgda_state->common.log_level,
                      "Populating cq at cq_idx #%d qpn: %u qp_type: %u", my_cq_index,
                      cq_h[my_cq_index].qpn, cq_h[my_cq_index].qp_type);
                rc_h[qp_index].tx_wq.prod_idx = (uint64_t *)(base_mvars_d_addr + prod_idx_offset);
                cq_h[my_cq_index].prod_idx = (uint64_t *)(base_mvars_d_addr + prod_idx_offset);

                my_cq_index++;

                rc_h[qp_index].rx_wq.cq = &cq_d[my_cq_index];

                ibgda_get_device_cq(&cq_h[my_cq_index], ep->recv_cq);
                cq_h[my_cq_index].resv_head = (uint64_t *)(base_mvars_d_addr + rx_resv_head_offset);
                cq_h[my_cq_index].cons_idx = (uint64_t *)(base_mvars_d_addr + rx_cons_offset);
                cq_h[my_cq_index].qpn = rc_h[qp_index].qpn;
                cq_h[my_cq_index].qp_type = rc_h[qp_index].qp_type;
            }
        }
    }
    /* Get and store RC information end */

    assert(num_rc_handles_populated == num_rc_handles);

    return status;
}

static int ibgda_copy_rc_gpu_data(nvshmemt_ibgda_state_t *ibgda_state,
                                  nvshmemi_ibgda_device_qp_t *rc_h,
                                  nvshmemi_ibgda_device_qp_t *rc_d, int num_rc_handles) {
    int status = 0;

    /* Copy host side structs to device side structs start */
    if (num_rc_handles > 0) {
        status = hggcMemcpyAsync(rc_d, (const void *)rc_h, sizeof(*rc_h) * num_rc_handles,
                                 hggcMemcpyHostToDevice, ibgda_state->my_stream);
        NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_INTERNAL, out, "rc copy err.");
    }
    /* Copy host side structs to device side structs end */
    ibgda_state->last_num_rcs = num_rc_handles;

out:
    return status;
}

static int ibgda_setup_rc_gpu_state(nvshmemt_ibgda_state_t *ibgda_state, nvshmem_transport_t t,
                                    int *num_rc_handles, nvshmemi_ibgda_device_qp_t **rc_h,
                                    nvshmemi_ibgda_device_qp_t **rc_d) {
    int status = 0;
    int n_pes = t->n_pes;
    int n_devs_selected = ibgda_state->n_devs_selected;
    nvshmemi_ibgda_device_qp_t *rc_d_temp = NULL;
    /* Calculate RC buffer sizes start */
    *num_rc_handles = 0;
    for (int j = 0; j < n_devs_selected; j++) {
        int dev_idx = ibgda_state->selected_dev_ids[j];
        struct ibgda_device *device = (struct ibgda_device *)ibgda_state->common.devices + dev_idx;
        *num_rc_handles += device->rc.num_eps_per_pe * n_pes;
    }
    INFO(ibgda_state->common.log_level, "num_rc_handles: %d", *num_rc_handles);
    /* Calculate RC buffer sizes end */

    /* Allocate RC host memory start */
    if (*num_rc_handles > 0) {
        if (*rc_h == NULL) {
            TRACE(ibgda_state->common.log_level, "Allocating RC host memory");
            *rc_h = (nvshmemi_ibgda_device_qp_t *)calloc(*num_rc_handles, sizeof(**rc_h));
        } else {
            TRACE(ibgda_state->common.log_level, "Reallocating RC host memory old: %p", *rc_h);
            *rc_h = (nvshmemi_ibgda_device_qp_t *)realloc(*rc_h, *num_rc_handles * sizeof(**rc_h));
        }
        NVSHMEMI_NULL_ERROR_JMP(*rc_h, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out, "rc calloc err.");
        for (int i = ibgda_state->last_num_rcs; i < *num_rc_handles; i++) {
            TRACE(ibgda_state->common.log_level, "Initializing RC at index #%d", i);
            nvshmemi_init_ibgda_device_qp((*rc_h)[i]);
        }
    }
    /* Allocate RC host memory end */

    /* Allocate RC device memory start */
    if (*num_rc_handles > 0) {
        if (*rc_d != NULL) {
            status = hggcMalloc(&rc_d_temp, *num_rc_handles * sizeof(**rc_d));
            NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                                  "rc_d hggcM err.");
            hggcMemcpyAsync(rc_d_temp, *rc_d, ibgda_state->last_num_rcs * sizeof(**rc_d),
                            hggcMemcpyDeviceToDevice, ibgda_state->my_stream);
            hggcMemcpyAsync(*rc_h, *rc_d, ibgda_state->last_num_rcs * sizeof(**rc_h),
                            hggcMemcpyDeviceToHost, ibgda_state->my_stream);
            hggcStreamSynchronize(ibgda_state->my_stream);
            hggcFree(*rc_d);
            *rc_d = rc_d_temp;
        } else {
            status = hggcMalloc(rc_d, *num_rc_handles * sizeof(**rc_d));
        }
        NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                              "rc_d hggcM err.\n");
    }
    /* Allocate RC device memory end */
out:
    return status;
}

/* =============================================================================
 * GPU STATE SETUP HELPER FUNCTIONS
 * ============================================================================= */

static int ibgda_setup_cq_gpu_state(nvshmemt_ibgda_state_t *ibgda_state, nvshmem_transport_t t,
                                    int *num_cq_handles, nvshmemi_ibgda_device_cq_t **cq_h,
                                    nvshmemi_ibgda_device_cq_t **cq_d) {
    int status = 0;
    int n_pes = t->n_pes;
    int n_devs_selected = ibgda_state->n_devs_selected;
    nvshmemi_ibgda_device_cq_t *cq_d_temp = NULL;
    /* Calculate CQ buffer sizes start */
    *num_cq_handles = 0;
    for (int j = 0; j < n_devs_selected; j++) {
        int dev_idx = ibgda_state->selected_dev_ids[j];
        struct ibgda_device *device = (struct ibgda_device *)ibgda_state->common.devices + dev_idx;
        // Each RC qp has one send CQ and one recv CQ.
        *num_cq_handles += device->dci.num_eps + (device->rc.num_eps_per_pe * n_pes * 2);
    }
    /* Calculate CQ buffer sizes end */

    /* Allocate CQ host memory start */
    if (*cq_h != NULL) {
        *cq_h = (nvshmemi_ibgda_device_cq_t *)realloc(*cq_h, *num_cq_handles * sizeof(**cq_h));
    } else {
        *cq_h = (nvshmemi_ibgda_device_cq_t *)calloc(*num_cq_handles, sizeof(**cq_h));
    }
    NVSHMEMI_NULL_ERROR_JMP(*cq_h, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out, "cq calloc err.");
    for (int i = ibgda_state->last_num_cqs; i < *num_cq_handles; i++) {
        nvshmemi_init_ibgda_device_cq((*cq_h)[i]);
    }
    /* Allocate CQ host memory end */

    /* Allocate CQ device memory start */
    if (*cq_d != NULL) {
        TRACE(ibgda_state->common.log_level,
              "Rellocating CQ device memory with handle count %d and size %zu last handle count %d "
              "and size %zu",
              *num_cq_handles, *num_cq_handles * sizeof(**cq_d), ibgda_state->last_num_cqs,
              ibgda_state->last_num_cqs * sizeof(**cq_d));
        status = hggcMalloc(&cq_d_temp, *num_cq_handles * sizeof(**cq_d));
        hggcMemcpyAsync(cq_d_temp, *cq_d, ibgda_state->last_num_cqs * sizeof(**cq_d),
                        hggcMemcpyDeviceToDevice, ibgda_state->my_stream);
        hggcMemcpyAsync(*cq_h, *cq_d, ibgda_state->last_num_cqs * sizeof(**cq_d),
                        hggcMemcpyDeviceToHost, ibgda_state->my_stream);
        hggcStreamSynchronize(ibgda_state->my_stream);
        hggcFree(*cq_d);
        *cq_d = cq_d_temp;
    } else {
        TRACE(ibgda_state->common.log_level,
              "Allocating CQ device memory with handle count %d and size %zu", *num_cq_handles,
              *num_cq_handles * sizeof(**cq_d));
        status = hggcMalloc(cq_d, *num_cq_handles * sizeof(**cq_d));
    }
    NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_OUT_OF_MEMORY, out, "cq hggcM err.");
    /* Allocate CQ device memory end */
out:
    return status;
}

static int ibgda_copy_cq_gpu_data(nvshmemt_ibgda_state_t *ibgda_state,
                                  nvshmemi_ibgda_device_cq_t *cq_h,
                                  nvshmemi_ibgda_device_cq_t *cq_d, int num_cq_handles) {
    int status = 0;
    /* Copy host side structs to device side structs start */
    status = hggcMemcpyAsync(cq_d, (const void *)cq_h, sizeof(*cq_h) * num_cq_handles,
                             hggcMemcpyHostToDevice, ibgda_state->my_stream);
    NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_INTERNAL, out, "cq copy err.");
    /* Copy host side structs to device side structs end */
    ibgda_state->last_num_cqs = num_cq_handles;
out:
    return status;
}

static int ibgda_setup_qp_groups_gpu_state(nvshmemt_ibgda_state_t *ibgda_state,
                                           nvshmem_transport_t t, int num_dci_handles,
                                           int num_rc_handles, int *num_qp_groups,
                                           uint8_t **qp_group_switches_d) {
    int status = 0;
    int n_devs_selected = ibgda_state->n_devs_selected;
    int n_pes = t->n_pes;

    /* Calculate QP groups start */
    if (num_rc_handles > 0) {
        *num_qp_groups = std::max(num_rc_handles / n_devs_selected / n_pes, 2);
    } else {
        *num_qp_groups = num_dci_handles / n_devs_selected;
    }
    /* Calculate QP groups end */

    /* Allocate QP group switches device memory start */
    status = hggcMalloc(qp_group_switches_d, *num_qp_groups * sizeof(**qp_group_switches_d));
    NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                          "qp_group_switches_d hggcM err.");
    /* Allocate QP group switches device memory end */

out:
    return status;
}

static int ibgda_post_gpu_device_state(
    nvshmemt_ibgda_state_t *ibgda_state, nvshmem_transport_t t,
    nvshmemi_ibgda_device_state_t *ibgda_device_state_h, nvshmemi_ibgda_device_qp_t *dci_d,
    nvshmemi_ibgda_device_qp_t *rc_d, nvshmemi_ibgda_device_dct_t *dct_d,
    nvshmemi_ibgda_device_cq_t *cq_d, uint8_t *qp_group_switches_d, int num_qp_groups,
    int num_shared_dci_handles, int num_dci_handles, int num_dct_handles, int num_rc_handles,
    int n_devs_selected, nvshmemi_ibgda_device_qp_map_type_t dc_map_type,
    nvshmemi_ibgda_device_qp_map_type_t rc_map_type, bool support_half_av_seg) {
    int status = 0;
    int n_pes = t->n_pes;

    /* Post the device state start */
    TRACE(ibgda_state->common.log_level,
          "Posting device state DCI_d: %p, RC_d: %p, DCT_d: %p, CQ_d: %p", dci_d, rc_d, dct_d,
          cq_d);
    ibgda_device_state_h->globalmem.qp_group_switches = qp_group_switches_d;
    ibgda_device_state_h->globalmem.dcis = dci_d;
    ibgda_device_state_h->globalmem.rcs = rc_d;
    ibgda_device_state_h->globalmem.dcts = dct_d;
    ibgda_device_state_h->globalmem.cqs = cq_d;

    ibgda_device_state_h->num_qp_groups = num_qp_groups;
    ibgda_device_state_h->log2_hgmem_granularity = t->log2_hgmem_granularity;
    ibgda_device_state_h->num_shared_dcis = num_shared_dci_handles;
    ibgda_device_state_h->num_exclusive_dcis = num_dci_handles - num_shared_dci_handles;
    ibgda_device_state_h->dci_map_type = dc_map_type;
    ibgda_device_state_h->ndcts_per_pe = num_dct_handles / n_devs_selected / n_pes;
    ibgda_device_state_h->num_dct_groups =
        num_dct_handles ? std::max<uint32_t>(ibgda_device_state_h->num_exclusive_dcis /
                                                 (num_dct_handles / n_devs_selected),
                                             1)
                        : 1;
    ibgda_device_state_h->num_rc_per_pe = num_rc_handles / n_devs_selected / n_pes;
    ibgda_device_state_h->rc_map_type = rc_map_type;
    ibgda_device_state_h->num_requests_in_batch = ibgda_num_requests_in_batch;
    ibgda_device_state_h->support_half_av_seg = support_half_av_seg;
    ibgda_device_state_h->may_skip_cst = ibgda_state->skip_cst;
    ibgda_device_state_h->use_async_postsend = (ibgda_nic_handler != IBGDA_NIC_HANDLER_GPU);
    ibgda_device_state_h->num_devices_initialized = n_devs_selected;
    ibgda_device_state_h->num_default_rc_per_pe = ibgda_state->common.options->IBGDA_NUM_RC_PER_PE;

    ibgda_device_state_h->device_type = ibgda_ops->device_type;
    // EIC's RC receive queues complete WRITE_IMM traffic. This is published
    // after QP metadata was populated, including on later dynamic RC calls.
    ibgda_device_state_h->has_write_imm_recv_qps =
        ibgda_ops->has_write_imm_recv_qps && num_rc_handles > 0 && n_pes > 1;
    assert(ibgda_nic_buf_location == IBGDA_MEM_TYPE_GPU ||
           ibgda_nic_buf_location == IBGDA_MEM_TYPE_HOST);
    ibgda_device_state_h->nic_buf_on_gpumem = (ibgda_nic_buf_location == IBGDA_MEM_TYPE_GPU);
    status = hggcStreamSynchronize(ibgda_state->my_stream);
    NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_INTERNAL, out, "stream sync err.");
    /* Post the device state end */

out:
    return status;
}

static int ibgda_destroy_ep(struct ibgda_ep *ep, nvshmemt_ibgda_state_t *state) {
    if (!ep) return NVSHMEMX_SUCCESS;
    assert(ibgda_ops && ibgda_ops->destroy_ep);

    int status = ibgda_ops->destroy_ep(ep);
    if (ep->qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_RC ||
        ep->qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_TROCE_RC) {
        int buffer_status = ep->eic_shared_internal_buf
                                ? NVSHMEMX_SUCCESS
                                : ibgda_destroy_internal_buffer(&ep->qp_ctrl.internal_buf, state);
        if (!status) status = buffer_status;
    }
    int cq_status = ibgda_destroy_cq(ep->send_cq);
    if (!status) status = cq_status;
    cq_status = ibgda_destroy_cq(ep->recv_cq);
    if (!status) status = cq_status;
    if (ep->ah) ftable.destroy_ah(ep->ah);
    if (ibgda_ops->supports_dci_dct &&
        ep->qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_RC)
        ibgda_destroy_qp_mobjects(&ep->qp_ctrl);
    free(ep);
    return status;
}

static void ibgda_get_device_qp_mvars(nvshmemi_ibgda_device_qp_management_t *dev_mvars) {
    memset(dev_mvars, 0, sizeof(*dev_mvars));
}

static void ibgda_get_device_qp(nvshmemt_ibgda_state_t *state,
                                nvshmemi_ibgda_device_qp_t *dev_qp, struct ibgda_device *device,
                                const struct ibgda_ep *ep, int ep_idx, int selected_dev_idx) {
    assert(ibgda_ops && ibgda_ops->populate_device_qp);
    if (dev_qp->qpn != NVSHMEMI_IBGDA_USCALAR_INVALID) {
        TRACE(state->common.log_level,
              "Not re-populating RC at ep_index #%d, qp_idx #%d, qpn: %u", ep_idx,
              ep->user_index, dev_qp->qpn);
        return;
    }
    dev_qp->qpn = ep->qpn;
    dev_qp->qp_type = ep->qp_type;
    dev_qp->dev_idx = selected_dev_idx;
    dev_qp->traffic_class = ep->tc;
    dev_qp->depth = ibgda_qp_depth;
    ibgda_ops->populate_device_qp(dev_qp, device, ep, ep_idx);
    ibgda_get_device_qp_mvars(&dev_qp->mvars);
}

static void ibgda_get_device_dct(nvshmemi_ibgda_device_dct_t *dev_dct,
                                 const struct ibgda_dct_handle *dct_handle,
                                 const struct ibgda_device *device) {
    memcpy(dev_dct, &dct_handle->dev_dct, sizeof(*dev_dct));
    if (ibgda_ops->populate_device_dct) ibgda_ops->populate_device_dct(dev_dct, device);
    dev_dct->dqp_dct =
        htobe32(((device->support_half_av_seg ? 0ULL : 1ULL) << 31) | dev_dct->dqp_dct);
}

static int ibgda_setup_gpu_state(nvshmem_transport_t t) {
    nvshmemt_ibgda_state_t *ibgda_state;
    ibgda_state = (nvshmemt_ibgda_state_t *)t->state;

    nvshmemi_ibgda_device_state_t *ibgda_device_state_h;
    ibgda_device_state_h = (nvshmemi_ibgda_device_state_t *)t->type_specific_shared_state;
    bool need_dct_setup = false;

    nvshmemi_ibgda_device_dct_t *dct_d = ibgda_device_state_h->globalmem.dcts;
    nvshmemi_ibgda_device_dct_t *dct_h = NULL;

    nvshmemi_ibgda_device_qp_t *dci_d = ibgda_device_state_h->globalmem.dcis;
    nvshmemi_ibgda_device_qp_t *dci_h = NULL;

    nvshmemi_ibgda_device_qp_t *rc_d = ibgda_device_state_h->globalmem.rcs;

    nvshmemi_ibgda_device_cq_t *cq_d = ibgda_device_state_h->globalmem.cqs;

    uint8_t *qp_group_switches_d = NULL;

    nvshmemi_ibgda_device_qp_map_type_t rc_map_type = NVSHMEMI_IBGDA_DEVICE_QP_MAP_TYPE_INVALID;
    nvshmemi_ibgda_device_qp_map_type_t dc_map_type = NVSHMEMI_IBGDA_DEVICE_QP_MAP_TYPE_INVALID;

    int n_devs_selected = ibgda_state->n_devs_selected;
    int num_qp_groups = 0;
    int num_dct_handles = 0;
    int num_dct_non_cache_handles = 0;
    int num_rc_handles = 0;
    int num_cq_handles = 0;
    int num_dci_handles = 0;
    int num_shared_dci_handles = 0;
    int status = 0;
    bool support_half_av_seg = true;

    assert(ibgda_device_state_h != 0);

    /* Setup DCT GPU state start */
    if (ibgda_state->device_state_cache->dct_is_setup) {
        dct_d = ibgda_device_state_h->globalmem.dcts;
        num_dct_handles = ibgda_device_state_h->ndcts_per_pe * n_devs_selected * t->n_pes;
    } else {
        need_dct_setup = true;
        status =
            ibgda_setup_dct_gpu_state(ibgda_state, t, &num_dct_handles, &num_dct_non_cache_handles,
                                      &ibgda_state->device_state_cache->dct_h, &dct_d);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                              "ibgda_setup_dct_gpu_state failed.");
        ibgda_state->device_state_cache->dct_is_setup = true;
    }
    dct_h = ibgda_state->device_state_cache->dct_h;
    /* Setup DCT GPU state end */

    /* Setup DCI GPU state start */
    if (ibgda_state->device_state_cache->dci_h != NULL) {
        dci_d = ibgda_device_state_h->globalmem.dcis;
    }

    status = ibgda_setup_dci_gpu_state(ibgda_state, &num_dci_handles, &num_shared_dci_handles,
                                       &ibgda_state->device_state_cache->dci_h, &dci_d);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                          "ibgda_setup_dci_gpu_state failed.");
    dci_h = ibgda_state->device_state_cache->dci_h;
    /* Setup DCI GPU state end */

    /* Setup RC GPU state start */
    status = ibgda_setup_rc_gpu_state(ibgda_state, t, &num_rc_handles,
                                      &ibgda_state->device_state_cache->rc_h, &rc_d);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "ibgda_setup_rc_gpu_state failed.");
    /* Setup RC GPU state end */

    /* Setup CQ GPU state start */
    status = ibgda_setup_cq_gpu_state(ibgda_state, t, &num_cq_handles,
                                      &ibgda_state->device_state_cache->cq_h, &cq_d);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "ibgda_setup_cq_gpu_state failed.");
    /* Setup CQ GPU state end */

    /* Setup QP groups start only set for RC QPs */
    if (num_rc_handles ==
        ibgda_state->common.options->IBGDA_NUM_RC_PER_PE * n_devs_selected * t->n_pes) {
        status = ibgda_setup_qp_groups_gpu_state(ibgda_state, t, num_dci_handles, num_rc_handles,
                                                 &num_qp_groups, &qp_group_switches_d);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                              "ibgda_setup_qp_groups_gpu_state failed.");
        hggcMemsetAsync(qp_group_switches_d, 0, num_qp_groups * sizeof(*qp_group_switches_d),
                        ibgda_state->my_stream);
        NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_INTERNAL, out,
                              "qp_group_switches_d set err.");
    } else {
        num_qp_groups = ibgda_device_state_h->num_qp_groups;
        qp_group_switches_d = ibgda_device_state_h->globalmem.qp_group_switches;
    }
    /* Setup QP groups end */

    /* Calculate remaining constants start */
    for (int j = 0; j < n_devs_selected; j++) {
        int dev_idx = ibgda_state->selected_dev_ids[j];
        struct ibgda_device *device = (struct ibgda_device *)ibgda_state->common.devices + dev_idx;
        dc_map_type = device->dci.map_by;
        rc_map_type = device->rc.map_by;
        support_half_av_seg &= device->support_half_av_seg;
    }
    /* Calculate remaining constants end */

    /* Populate and copy data start */
    if (need_dct_setup) {
        status = ibgda_populate_dct_gpu_data(ibgda_state, dct_h, num_dct_handles);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                              "ibgda_populate_dct_gpu_data failed.");
    }

    TRACE(ibgda_state->common.log_level, "Populated DCT GPU data");

    status = ibgda_populate_dci_gpu_data(
        ibgda_state, dci_h, dci_d, ibgda_state->device_state_cache->cq_h, cq_d, num_dci_handles);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                          "ibgda_populate_dci_gpu_data failed.");

    TRACE(ibgda_state->common.log_level, "Populated DCI GPU data");

    status =
        ibgda_populate_rc_gpu_data(ibgda_state, t, ibgda_state->device_state_cache->rc_h, rc_d,
                                   ibgda_state->device_state_cache->cq_h, cq_d, num_rc_handles);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                          "ibgda_populate_rc_gpu_data failed.");

    TRACE(ibgda_state->common.log_level, "Populated RC GPU data");

    TRACE(ibgda_state->common.log_level,
          "num_dci_handles: %d, num_dct_handles: %d, num_cq_handles: %d, num_rc_handles: %d",
          num_dci_handles, num_dct_handles, num_cq_handles, num_rc_handles);

    status = ibgda_copy_dct_gpu_data(ibgda_state, dct_h, dct_d, num_dct_handles,
                                     num_dct_non_cache_handles, ibgda_device_state_h);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "ibgda_copy_dct_gpu_data failed.");
    TRACE(ibgda_state->common.log_level, "Copied DCT GPU data");

    status = ibgda_copy_dci_gpu_data(ibgda_state, dci_h, dci_d, num_dci_handles);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "ibgda_copy_dci_gpu_data failed.");
    TRACE(ibgda_state->common.log_level, "Copied DCI GPU data");

    status = ibgda_copy_rc_gpu_data(ibgda_state, ibgda_state->device_state_cache->rc_h, rc_d,
                                    num_rc_handles);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "ibgda_copy_rc_gpu_data failed.");
    TRACE(ibgda_state->common.log_level, "Copied RC GPU data");

    status = ibgda_copy_cq_gpu_data(ibgda_state, ibgda_state->device_state_cache->cq_h, cq_d,
                                    num_cq_handles);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "ibgda_copy_cq_gpu_data failed.");
    TRACE(ibgda_state->common.log_level, "Copied CQ GPU data");
    /* Populate and copy data end */

    /* Post device state start */
    status = ibgda_post_gpu_device_state(
        ibgda_state, t, ibgda_device_state_h, dci_d, rc_d, dct_d, cq_d, qp_group_switches_d,
        num_qp_groups, num_shared_dci_handles, num_dci_handles, num_dct_handles, num_rc_handles,
        n_devs_selected, dc_map_type, rc_map_type, support_half_av_seg);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                          "ibgda_post_gpu_device_state failed.");
    /* Post device state end */

out:
    if (status) {
        if (dci_h) free(dci_h);
        if (dct_h) free(dct_h);
        if (ibgda_state->device_state_cache->cq_h) free(ibgda_state->device_state_cache->cq_h);
        if (ibgda_state->device_state_cache->rc_h) free(ibgda_state->device_state_cache->rc_h);
        if (dci_d) hggcFree(dci_d);
        if (dct_d) hggcFree(dct_d);
        if (cq_d) hggcFree(cq_d);
        if (rc_d) hggcFree(rc_d);
        if (qp_group_switches_d) hggcFree(qp_group_switches_d);
    }
    return status;
}

static bool ibgda_cst_is_required(struct ibgda_device *device, HGdevice dev_id) {
    bool rval = true;

    int order = 0;
    if (HGPFN(ibgda_hggc_syms,
              hgDeviceGetAttribute(
                  &order, (HGdevice_attribute)HG_DEVICE_ATTRIBUTE_GPU_DIRECT_RDMA_WRITES_ORDERING,
                  dev_id))) {
        NVSHMEMI_WARN_PRINT("Cannot query dev attr. Assuming no GDR write ordering\n");
    } else {
        // GPU guarantees incoming PCIe write ordering. No need to do CST.
        if (order >= HG_FLUSH_GPU_DIRECT_RDMA_WRITES_TO_OWNER) rval = false;
    }
    rval = rval || device->common_device.data_direct;
    return rval;
}

/* =============================================================================
 * CONNECTION ENDPOINTS HELPER FUNCTIONS (CACHED VERSIONS)
 * ============================================================================= */

// Phase 1: One-time global setup
static int ibgda_connect_global_setup(nvshmemt_ibgda_state_t *ibgda_state, int num_selected_devs,
                                      int *selected_dev_ids) {
    int status = 0;

    status = ibgda_get_hggc_device_attributes(&ibgda_state->cached_gpu_device_id,
                                              &ibgda_state->cached_warp_size,
                                              &ibgda_state->cached_mtpb, &ibgda_state->cached_mpc);
    if (status) return status;

    // Allocate global structs if not already done
    if (!ibgda_state->selected_dev_ids) {
        ibgda_state->selected_dev_ids = (int *)calloc(num_selected_devs, sizeof(*selected_dev_ids));
        if (!ibgda_state->selected_dev_ids) {
            return NVSHMEMX_ERROR_OUT_OF_MEMORY;
        }
    }

    // Validate device IDs
    for (int i = 0; i < num_selected_devs; i++) {
        if (selected_dev_ids[i] < 0 || selected_dev_ids[i] >= ibgda_state->common.n_dev_ids) {
            NVSHMEMI_ERROR_PRINT("Invalid device ID %d.\n", selected_dev_ids[i]);
            return NVSHMEMX_ERROR_INVALID_VALUE;
        }
        ibgda_state->selected_dev_ids[i] = ibgda_state->common.dev_ids[selected_dev_ids[i]];
    }

    ibgda_state->n_devs_selected = num_selected_devs;

    return status;
}

// Phase 2: Per-device calculation and validation (cached)
static int ibgda_connect_device_calculations(nvshmemt_ibgda_state_t *ibgda_state,
                                             struct ibgda_device *device, int n_pes) {
    int status = 0;

    /* EIC and TROCE use private RC QPs and do not create DCI/DCT endpoints. */
    if (!ibgda_ops->supports_dci_dct) {
        device->support_half_av_seg = false;
        return ibgda_calculate_rc_endpoints(ibgda_state, device, ibgda_state->cached_warp_size);
    }

    // Calculate and validate endpoint counts for this device
    status = ibgda_validate_dct_endpoints(ibgda_state, device, ibgda_state->n_devs_selected);
    if (status) return status;

    status = ibgda_calculate_dci_endpoints(ibgda_state, device, n_pes,
                                           ibgda_state->cached_warp_size, ibgda_state->cached_mpc);
    if (status) return status;

    status = ibgda_calculate_rc_endpoints(ibgda_state, device, ibgda_state->cached_warp_size);
    if (status) return status;

    return status;
}

// Phase 3: Per-device resource creation (cached)
static int ibgda_connect_device_resources(nvshmemt_ibgda_state_t *ibgda_state,
                                          struct ibgda_device *device, int portid,
                                          nvshmem_transport_t t) {
    int status = 0;
    int n_pes = t->n_pes;
    int num_rc_eps_per_pe = ibgda_state->common.options->IBGDA_NUM_RC_PER_PE;

    // EIC and TROCE only use RC QPs.
    if (ibgda_ops->supports_dci_dct) {
        status = ibgda_allocate_dct_structures(device, n_pes);
        if (status) return status;

        status = ibgda_allocate_dci_structures(device);
        if (status) return status;
    }

    status = ibgda_allocate_rc_structures(t, device, num_rc_eps_per_pe * n_pes);
    if (status) return status;

    status = ibgda_create_cq_shared_objects(ibgda_state, device, n_pes, num_rc_eps_per_pe);
    if (status) return status;

    status = ibgda_create_qp_shared_objects(ibgda_state, device, n_pes, num_rc_eps_per_pe);
    if (status) return status;

    if (ibgda_ops->supports_dci_dct) {
        status = ibgda_create_dct_shared_objects(ibgda_state, device, portid);
        if (status) return status;

        status = ibgda_create_dci_shared_objects(ibgda_state, device);
        if (status) return status;
    }

    return status;
}

// Phase 4: Per-device endpoint setup (cached)
static int ibgda_connect_device_endpoints(nvshmemt_ibgda_state_t *ibgda_state,
                                          struct ibgda_device *device, int portid,
                                          nvshmem_transport_t t) {
    int status = 0;
    // Setup DCT endpoints
    status = ibgda_setup_dct_endpoints(ibgda_state, device, portid, t);
    if (status) return status;

    // Setup DCI endpoints
    status = ibgda_setup_dci_endpoints(ibgda_state, device, portid);
    if (status) return status;

    // Setup RC endpoints
    status = ibgda_setup_rc_endpoints(ibgda_state, device, portid, t,
                                      ibgda_state->common.options->IBGDA_NUM_RC_PER_PE);
    if (status) return status;

    // Calculate global flags
    int n_pes = t->n_pes;
    if (ibgda_state->support_half_av_seg) {
        for (int i = 0; i < device->dct.num_eps * n_pes; ++i) {
            ibgda_state->support_half_av_seg &= device->dct.dct_handles[i].support_half_av_seg;
        }
    }

    ibgda_state->skip_cst &= (!ibgda_cst_is_required(device, ibgda_state->cached_gpu_device_id));

    // Set device flags
    device->support_half_av_seg = ibgda_state->support_half_av_seg;

    return status;
}

// Initialize cache state
static void ibgda_initialize_cache_state(nvshmemt_ibgda_state_t *ibgda_state) {
    ibgda_state->connect_endpoints_first_call = true;
    ibgda_state->last_device_index = 0;
    ibgda_state->last_num_rcs = 0;
    ibgda_state->last_num_cqs = 0;
}

// Helper function for subsequent RC-only calls
static int ibgda_connect_rc_only(nvshmemt_ibgda_state_t *ibgda_state, nvshmem_transport_t t,
                                 int *out_qp_indices, int num_qps) {
    int status = 0;
    int dev_idx;
    int portid;
    int selected_dev_idx;
    int n_pes = t->n_pes;
    int num_qps_per_device = num_qps / ibgda_state->n_devs_selected;

    num_qps_per_device += num_qps % ibgda_state->n_devs_selected ? 1 : 0;

    struct ibgda_device *device;

    std::lock_guard<std::mutex> lock(ibgda_state->rc_endpoint_lock);

    // Bail if IBGDA_NUM_RC_PER_PE < 1 (indicates DCI rather than RC)
    if (ibgda_state->common.options->IBGDA_NUM_RC_PER_PE < 1) {
        status = NVSHMEMX_SUCCESS;  // No RC endpoints to create
        goto out;
    }

    // Allocate out_qp_indices array with num_qps entries
    assert(out_qp_indices != NULL);

    for (int i = 0; i < ibgda_state->n_devs_selected; i++) {
        dev_idx = ibgda_state->selected_dev_ids[i];
        device = (struct ibgda_device *)ibgda_state->common.devices + dev_idx;
        status = ibgda_allocate_rc_structures(t, device, num_qps_per_device * n_pes);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                              "ibgda_allocate_rc_structures failed.\n");
    }
    for (int i = 0; i < num_qps; i++) {
        /* cur_qp_index is updated in ibgda_setup_rc_endpoints */
        out_qp_indices[i] = ibgda_state->cur_qp_index;
        selected_dev_idx = ibgda_state->last_device_index % ibgda_state->n_devs_selected;
        dev_idx = ibgda_state->selected_dev_ids[selected_dev_idx];
        portid = ibgda_state->common.port_ids[selected_dev_idx];
        device = (struct ibgda_device *)ibgda_state->common.devices + dev_idx;

        status = ibgda_setup_rc_endpoints(ibgda_state, device, portid, t, 1);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                              "ibgda_setup_rc_endpoints failed.\n");
        ibgda_state->last_device_index++;
    }

    status = ibgda_setup_gpu_state(t);
out:
    return status;
}

int nvshmemt_ibgda_connect_endpoints(nvshmem_transport_t t, int *selected_dev_ids,
                                     int num_selected_devs, int *out_qp_indices, int num_qps) {
    nvshmemt_ibgda_state_t *ibgda_state = (nvshmemt_ibgda_state_t *)t->state;
    struct nvshmemi_options_s *options = ibgda_state->common.options;
    nvshmemi_ibgda_device_state_t *ibgda_device_state_h =
        (nvshmemi_ibgda_device_state_t *)t->type_specific_shared_state;
    int status = 0;

    // Check if this is a subsequent call (RC-only)
    if (!ibgda_state->connect_endpoints_first_call) {
        return ibgda_connect_rc_only(ibgda_state, t, out_qp_indices, num_qps);
    }

    assert(ibgda_device_state_h != 0);
    memset(ibgda_device_state_h, 0, sizeof(*ibgda_device_state_h));

    // First call: Full initialization including DCT and DCI
    // Input validation and device count adjustment
    if (!options->IBGDA_ENABLE_MULTI_PORT && num_selected_devs > 1) {
        INFO(ibgda_state->common.log_level,
             "Multi-port for IBGDA is disabled by the env. Using 1 device instead "
             "of %d.",
             num_selected_devs);
        num_selected_devs = 1;
    }

    if (num_selected_devs > NVSHMEMI_IBGDA_MAX_DEVICES_PER_PE) {
        NVSHMEMI_WARN_PRINT("IBGDA only supports %d devices, but the lib has requested %d.\n",
                            NVSHMEMI_IBGDA_MAX_DEVICES_PER_PE, num_selected_devs);
        num_selected_devs = NVSHMEMI_IBGDA_MAX_DEVICES_PER_PE;
        NVSHMEMI_WARN_PRINT("Using %d devices.\n", num_selected_devs);
    }

    // Phase 1: Global setup (only on first call)
    status = ibgda_connect_global_setup(ibgda_state, num_selected_devs, selected_dev_ids);
    if (status) return status;

    // Phase 2-4: Per-device processing (cached per device)
    int init_dev_cnt = 0;
    int n_pes = t->n_pes;
    for (int i = 0; i < num_selected_devs; i++) {
        int dev_idx = ibgda_state->common.dev_ids[selected_dev_ids[i]];
        struct ibgda_device *device = (struct ibgda_device *)ibgda_state->common.devices + dev_idx;
        int portid = ibgda_state->common.port_ids[selected_dev_ids[i]];

        status = ibgda_resolve_traffic_class(ibgda_state, device, portid);
        if (status) return status;

        // Only process if not already done for this device
        status = ibgda_connect_device_calculations(ibgda_state, device, n_pes);
        if (status) return status;

        status = ibgda_connect_device_resources(ibgda_state, device, portid, t);
        if (status) return status;

        status = ibgda_connect_device_endpoints(ibgda_state, device, portid, t);
        if (status) return status;

        init_dev_cnt++;
    }

    // Multiple devices break our CST optimizations
    if (init_dev_cnt > 1) {
        ibgda_state->skip_cst = false;
    }

    // Set all device support_half_av_seg
    for (int i = 0; i < init_dev_cnt; i++) {
        int curr_dev_id = ibgda_state->selected_dev_ids[i];
        struct ibgda_device *device =
            (struct ibgda_device *)ibgda_state->common.devices + curr_dev_id;
        device->support_half_av_seg = ibgda_state->support_half_av_seg;
    }

    // Phase 5: GPU setup (only once)
    status = ibgda_setup_gpu_state(t);
    if (status) return status;

    if (init_dev_cnt < num_selected_devs) {
        NVSHMEMI_WARN_PRINT("Failed to initialize all selected devices. Perf may be limited.");
    }

    // Mark that first call is complete
    ibgda_state->connect_endpoints_first_call = false;

    return status;
}

int nvshmemt_ibgda_finalize(nvshmem_transport_t transport) {
    struct ibgda_device *device = NULL;
    assert(transport != NULL);
    nvshmemt_ibgda_state_t *ibgda_state = (nvshmemt_ibgda_state_t *)transport->state;
    nvshmemi_ibgda_device_state_t *ibgda_device_state_h;

    int status = 0, dev_id;
    int n_pes = transport->n_pes;
    int mype = transport->my_pe;
    int num_rc_eps;

    if (!ibgda_state) {
        goto out;
    }

    ibgda_device_lkeys.clear();
    ibgda_device_rkeys.clear();

    if (ibgda_device_lkeys_d) {
        hggcFree(ibgda_device_lkeys_d);
        ibgda_device_lkeys_d = 0;
    }
    if (ibgda_device_rkeys_d) {
        hggcFree(ibgda_device_rkeys_d);
        ibgda_device_rkeys_d = 0;
    }

    ibgda_device_state_h = (nvshmemi_ibgda_device_state_t *)transport->type_specific_shared_state;
    if (ibgda_device_state_h) {
        if (ibgda_device_state_h->globalmem.dcts) hggcFree(ibgda_device_state_h->globalmem.dcts);
        if (ibgda_device_state_h->globalmem.dcis) hggcFree(ibgda_device_state_h->globalmem.dcis);
        if (ibgda_device_state_h->globalmem.cqs) hggcFree(ibgda_device_state_h->globalmem.cqs);
        if (ibgda_device_state_h->globalmem.rcs) hggcFree(ibgda_device_state_h->globalmem.rcs);
        if (ibgda_device_state_h->globalmem.qp_group_switches)
            hggcFree(ibgda_device_state_h->globalmem.qp_group_switches);
    }

    for (int i = 0; i < ibgda_state->n_devs_selected; i++) {
        dev_id = ibgda_state->selected_dev_ids[i];
        device = ((struct ibgda_device *)ibgda_state->common.devices + dev_id);

        for (int i = 0; i < device->dci.num_eps; ++i) {
            status = ibgda_destroy_ep(device->dci.eps[i], ibgda_state);
        }

        for (int i = 0; i < device->dct.num_eps; ++i) {
            status = ibgda_destroy_ep(device->dct.eps[i], ibgda_state);
        }

        num_rc_eps = device->rc.num_eps_per_pe * n_pes;
        for (int i = 0; i < num_rc_eps; ++i) {
            if (ibgda_skip_rc_peer(i % n_pes, mype)) {
                continue;
            }
            status = ibgda_destroy_ep(device->rc.eps[i], ibgda_state);
        }

        status = ibgda_destroy_qp_shared_objects(device);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                              "ibgda_destroy_qp_shared_objects failed.\n");

        status = ibgda_destroy_dct_shared_objects(device);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                              "ibgda_destroy_dct_shared_objects failed.\n");

        status = ibgda_destroy_dci_shared_objects(ibgda_state, device);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                              "ibgda_destroy_dci_shared_objects failed.\n");

        if (ibgda_ops->destroy_shared_objects) {
            status = ibgda_ops->destroy_shared_objects(ibgda_state, device);
            NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                  "provider destroy_shared_objects failed.\n");
        }
    }

    /* Free all devices, not just ones we used. */
    for (int i = 0; i < ibgda_state->common.n_dev_ids; i++) {
        device =
            (struct ibgda_device *)ibgda_state->common.devices + ibgda_state->common.dev_ids[i];
        if (device->common_device.pd) {
            status = ftable.dealloc_pd(device->common_device.pd);
            // NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "ibv_dealloc_pd failed
            // \n"); For now, don't exit early. We need to free all the devices and zero out the
            // pointers for reinitalization.
            if (status) {
                INFO(ibgda_state->common.log_level,
                     "ibv_dealloc_pd failed for device %d Err: %d:%s.\n", i, errno,
                     strerror(errno));
            }
            device->common_device.pd = nullptr;
        }

        if (device->common_device.context) {
            status = ftable.close_device(device->common_device.context);
            // NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
            //                      "ibv_close_device failed \n");
            // For now, don't exit early. We need to free all the devices and zero out the pointers
            // for reinitalization.
            if (status) {
                NVSHMEMI_WARN_PRINT("ibv_close_device failed for device %d Err: %d:%s.\n", i, errno,
                                    strerror(errno));
            }
            device->common_device.context = nullptr;
        }
        status = 0;
        // NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
        //                      "ibv_close_device failed \n");
    }

#ifdef NVSHMEM_USE_GDRCOPY
    if (use_gdrcopy) {
        nvshmemt_gdrcopy_ftable_fini(&gdrcopy_ftable, &gdr_desc, &gdrcopy_handle);
    }
#endif

    nvshmemt_ibv_ftable_fini(&ibv_handle);

    if (ibgda_ops && ibgda_ops->fini) ibgda_ops->fini();
    ibgda_provider_runtimes(false);
    ibgda_ops = nullptr;
    ibgda_selected_provider = NIC_PROVIDER_UNKNOWN;

    free(ibgda_state->selected_dev_ids);
    ibgda_state->selected_dev_ids = NULL;

    free(ibgda_state->device_state_cache->dct_h);
    free(ibgda_state->device_state_cache->dci_h);
    free(ibgda_state->device_state_cache->cq_h);
    free(ibgda_state->device_state_cache->rc_h);
    free(ibgda_state->device_state_cache);
    ibgda_state->device_state_cache = NULL;

    delete ibgda_state;
    transport->state = NULL;

    if (transport->device_pci_paths) {
        for (int i = 0; i < transport->n_devices; i++) {
            free(transport->device_pci_paths[i]);
        }
        free(transport->device_pci_paths);
    }

out:
    free(transport);
    return status;
}

int nvshmemt_ibgda_add_device_remote_mem_handles(nvshmem_transport_t t, int transport_stride,
                                                 nvshmem_mem_handle_t *mem_handles,
                                                 uint64_t heap_offset, size_t size) {
    nvshmemt_ibgda_state_t *ibgda_state = (nvshmemt_ibgda_state_t *)t->state;
    int status = 0;
    int n_pes = t->n_pes;

    size_t num_rkeys;

    nvshmemi_ibgda_device_state_t *ibgda_device_state;

    ibgda_device_state = (nvshmemi_ibgda_device_state_t *)t->type_specific_shared_state;
    assert(ibgda_device_state != NULL);

    static_assert(sizeof(struct nvshmemt_ib_common_mem_handle) <= NVSHMEM_MEM_HANDLE_SIZE,
                  "static_assert(sizeof(T) <= NVSHMEM_MEM_HANDLE_SIZE) failed");

    size_t num_elements;
    // size must be divisible by hgmem_granularity, which is a power of 2.
    assert((size & ((1ULL << t->log2_hgmem_granularity) - 1)) == 0);

    num_elements = size >> t->log2_hgmem_granularity;

    // With user buffers being mmaped at the of the heap, incremently adding to lkeys vector
    // won't be sufficient as buffers from end of heap could be registered. So we resize
    // ibgda_device_rkeys vector to number of chunks  * n_pes * n_devs_selected and populate entries
    // as they are added.
    size_t chunk_idx = heap_offset >> t->log2_hgmem_granularity;
    size_t num_chunks =
        (heap_offset + size + t->log2_hgmem_granularity - 1) >> t->log2_hgmem_granularity;
    // assuming all PEs have same num_devs
    int num_devs = ((struct ibgda_mem_handle *)&mem_handles[t->index])->num_devs;
    if (ibgda_device_rkeys.size() < num_chunks * n_pes * num_devs) {
        ibgda_device_rkeys.resize(num_chunks * n_pes * num_devs);
    }

    while (num_elements > 0) {
        for (int i = 0; i < n_pes; ++i) {
            // sizeof(struct ibgda_mem_handle) <= sizeof(nvshmem_mem_handle_t)
            // So, we calculate the pointer with nvshmem_mem_handle_t and convert to
            // ibgda_mem_handle later.
            struct ibgda_mem_handle *gmhandle =
                (struct ibgda_mem_handle *)&mem_handles[i * transport_stride + t->index];
            assert((num_devs == gmhandle->num_devs) &&
                   "Currently, we only support same number of "
                   "devices per PE");
            for (int j = 0; j < gmhandle->num_devs; j++) {
                struct nvshmemt_ib_common_mem_handle *handle =
                    (struct nvshmemt_ib_common_mem_handle *)&gmhandle->dev_mem_handles[j];
                nvshmemi_ibgda_device_key_t device_key;
                device_key.key = ibgda_device_key(handle->rkey);
                device_key.next_addr = heap_offset + size;

                ibgda_device_rkeys.at(((chunk_idx + num_elements - 1) * n_pes * num_devs) +
                                      (i * num_devs) + j) = device_key;
            }
        }
        --num_elements;
    }

    if (ibgda_device_rkeys_d) {
        status = hggcFree(ibgda_device_rkeys_d);
        NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_INTERNAL, out,
                              "hggcFree failed.\n");
        ibgda_device_rkeys_d = 0;
    }

    num_rkeys = ibgda_device_rkeys.size();

    // For cache optimization, put rkeys in constant memory first.
    memcpy(ibgda_device_state->constmem.rkeys, ibgda_device_rkeys.data(),
           std::min<size_t>(num_rkeys, NVSHMEMI_IBGDA_MAX_CONST_RKEYS) *
               sizeof(nvshmemi_ibgda_device_key_t));

    // Put the rest that don't fit in constant memory in global memory
    if (num_rkeys > NVSHMEMI_IBGDA_MAX_CONST_RKEYS) {
        size_t rkeys_array_size =
            sizeof(nvshmemi_ibgda_device_key_t) * (num_rkeys - NVSHMEMI_IBGDA_MAX_CONST_RKEYS);

        nvshmemi_ibgda_device_key_t *data_ptr =
            &ibgda_device_rkeys.data()[NVSHMEMI_IBGDA_MAX_CONST_RKEYS];

        status = hggcMalloc(&ibgda_device_rkeys_d, rkeys_array_size);
        NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                              "hggcMalloc failed.\n");

        status = hggcMemcpyAsync(ibgda_device_rkeys_d, (const void *)data_ptr, rkeys_array_size,
                                 hggcMemcpyHostToDevice, ibgda_state->my_stream);
        NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_INTERNAL, out,
                              "Copying rkeys to GPU memory failed.\n");

        status = hggcStreamSynchronize(ibgda_state->my_stream);
        NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_INTERNAL, out,
                              "stream synchronize failed.\n");
    }

    ibgda_device_state->globalmem.rkeys = (nvshmemi_ibgda_device_key_t *)ibgda_device_rkeys_d;
out:
    if (status) {
        // Unrecoverable error
        if (ibgda_device_rkeys_d) hggcFree(ibgda_device_rkeys_d);
        ibgda_device_rkeys.clear();
    }
    return status;
}

static ibgda_nic_mapping_memtype_reqeust_t ibgda_parse_nic_mapping_memtype_request(
    const char *str) {
    std::string req = str;

    // Trim whitespace
    req.erase(std::remove_if(req.begin(), req.end(), ::isspace), req.end());

    // To lower case
    std::for_each(req.begin(), req.end(), [](decltype(*req.begin()) &c) { c = ::tolower(c); });

    if (req == "gpumem")
        return IBGDA_NIC_MAPPING_MEMTYPE_REQUEST_GPUMEM;
    else if (req == "hostmem")
        return IBGDA_NIC_MAPPING_MEMTYPE_REQUEST_HOSTMEM;
    else
        return IBGDA_NIC_MAPPING_MEMTYPE_REQUEST_AUTO;
}





int nvshmemt_init(nvshmem_transport_t *t, struct nvshmemi_hggc_fn_table *table, int api_version) {
    struct nvshmemi_options_s *options = NULL;
    nvshmemt_ibgda_device_state_cache_t device_state_cache = NULL;
    struct nvshmemt_ib_hca_filter hca_filter;

    int status = 0;
    int num_devices = 0;
    int lowest_stream_priority;
    int highest_stream_priority;
    int flag;
    uint32_t atomic_host_endian_size = 0;
    HGdevice gpu_device_id;

    struct nvshmem_transport *transport = NULL;
    nvshmemt_ibgda_state_t *ibgda_state = NULL;
    struct ibgda_device *device;
    struct ibv_device **dev_list = NULL;

    bool nic_buf_on_gpumem = true;
    bool nic_buf_on_hostmem = true;

    ibgda_selected_provider = NIC_PROVIDER_UNKNOWN;
    ibgda_ops = nullptr;

    ibgda_nic_mapping_memtype_reqeust_t nic_mapping_memtype_request;

    ibgda_nic_handler_t nic_handler_request = IBGDA_NIC_HANDLER_AUTO;
    ibgda_nic_handler_t nic_handler = IBGDA_NIC_HANDLER_GPU;

    if (NVSHMEM_TRANSPORT_MAJOR_VERSION(api_version) != NVSHMEM_TRANSPORT_PLUGIN_MAJOR_VERSION) {
        NVSHMEMI_ERROR_PRINT(
            "NVSHMEM provided an incompatible version of the transport interface. "
            "This transport supports transport API major version %d. Host has %d",
            NVSHMEM_TRANSPORT_PLUGIN_MAJOR_VERSION, NVSHMEM_TRANSPORT_MAJOR_VERSION(api_version));
        return NVSHMEMX_ERROR_INVALID_VALUE;
    }

    ibgda_hggc_syms = table;

    options = (struct nvshmemi_options_s *)calloc(1, sizeof(struct nvshmemi_options_s));
    NVSHMEMI_NULL_ERROR_JMP(options, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "Unable to allocate options stuct for ibgda transport.\n");

    device_state_cache = (nvshmemt_ibgda_device_state_cache_t)calloc(
        1, sizeof(struct nvshmemt_ibgda_device_state_cache));
    NVSHMEMI_NULL_ERROR_JMP(device_state_cache, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "Unable to allocate device state cache for ibgda transport.\n");

    status = nvshmemi_env_options_init(options);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                          "Unable to initialize NVSHMEM options.\n");

    nvshmemt_ib_common_sanitize_timeout(options);
    nvshmemt_ib_common_sanitize_retry_cnt(options);

    transport = (struct nvshmem_transport *)malloc(sizeof(struct nvshmem_transport));
    NVSHMEMI_NULL_ERROR_JMP(transport, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "Unable to allocate transport stuct for ibgda transport.\n");
    memset(transport, 0, sizeof(struct nvshmem_transport));

    ibgda_srq_depth = options->SRQ_DEPTH;
    if (ibgda_srq_depth <= 0) {
        NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INVALID_VALUE, out,
                           "NVSHMEM_SRQ_DEPTH must be a positive number.\n");
    }

    ibgda_qp_depth = options->QP_DEPTH;
    if (ibgda_qp_depth > 0) {
        ibgda_qp_depth = ibgda_round_up_pow2_or_0(ibgda_qp_depth);
    }
    if (ibgda_qp_depth <= 0) {
        NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INVALID_VALUE, out,
                           "NVSHMEM_QP_DEPTH must be a positive number.\n");
    } else if (ibgda_qp_depth < NVSHMEMI_IBGDA_MIN_QP_DEPTH) {
        NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INVALID_VALUE, out,
                           "NVSHMEM_QP_DEPTH must be at least %d.\n", NVSHMEMI_IBGDA_MIN_QP_DEPTH);
    } else if (ibgda_qp_depth > NVSHMEMI_IBGDA_MAX_QP_DEPTH) {
        NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INVALID_VALUE, out,
                           "NVSHMEM_QP_DEPTH can be at most %d.\n", NVSHMEMI_IBGDA_MAX_QP_DEPTH);
    }

    ibgda_num_requests_in_batch = options->IBGDA_NUM_REQUESTS_IN_BATCH;
    if (ibgda_num_requests_in_batch > 0) {
        ibgda_num_requests_in_batch = ibgda_round_up_pow2_or_0(ibgda_num_requests_in_batch);
    }
    if (ibgda_num_requests_in_batch <= 0) {
        NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INVALID_VALUE, out,
                           "NVSHMEM_IBGDA_NUM_REQUESTS_IN_BATCH must be a positive number.\n");
    } else if (ibgda_num_requests_in_batch > ibgda_qp_depth) {
        NVSHMEMI_ERROR_JMP(
            status, NVSHMEMX_ERROR_INVALID_VALUE, out,
            "NVSHMEM_IBGDA_NUM_REQUESTS_IN_BATCH must not be larger than QP depth.\n");
    }

    ibgda_num_fetch_slots_per_dci = options->IBGDA_NUM_FETCH_SLOTS_PER_DCI;
    if (ibgda_num_fetch_slots_per_dci > 0) {
        ibgda_num_fetch_slots_per_dci = ibgda_round_up_pow2_or_0(ibgda_num_fetch_slots_per_dci);
    }
    if (ibgda_num_fetch_slots_per_dci <= 0) {
        NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INVALID_VALUE, out,
                           "NVSHMEM_IBGDA_NUM_FETCH_SLOTS_PER_DCI must be a positive number.\n");
    }

    ibgda_num_fetch_slots_per_rc = options->IBGDA_NUM_FETCH_SLOTS_PER_RC;
    if (ibgda_num_fetch_slots_per_rc > 0) {
        ibgda_num_fetch_slots_per_rc = ibgda_round_up_pow2_or_0(ibgda_num_fetch_slots_per_rc);
    }
    if (ibgda_num_fetch_slots_per_rc <= 0) {
        NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INVALID_VALUE, out,
                           "NVSHMEM_IBGDA_NUM_FETCH_SLOTS_PER_RC must be a positive number.\n");
    }

    ibgda_state = new (std::nothrow) nvshmemt_ibgda_state_t{};
    NVSHMEMI_NULL_ERROR_JMP(ibgda_state, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "p2p state allocation failed \n");
    transport->state = (void *)ibgda_state;

    ibgda_state->common.log_level = nvshmemt_common_get_log_level(options);
    ibgda_state->common.options = options;
    ibgda_state->device_state_cache = device_state_cache;
    ibgda_state->skip_cst = true;
    ibgda_state->support_half_av_seg = true;

    if (nvshmemt_ibv_ftable_init(&ibv_handle, &ftable, ibgda_state->common.log_level)) {
        NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                           "Unable to dlopen libibverbs. Skipping IBGDA transport.\n");
    }

    ibgda_provider_runtimes(true, ibgda_state->common.log_level,
                            ibgda_state->common.options->DISABLE_DATA_DIRECT);

#ifdef NVSHMEM_USE_GDRCOPY
    if (options->DISABLE_GDRCOPY) {
        use_gdrcopy = false;
    } else {
        use_gdrcopy = nvshmemt_gdrcopy_ftable_init(&gdrcopy_ftable, &gdr_desc, &gdrcopy_handle,
                                                   ibgda_state->common.log_level);
    }
#endif


    status = ftable.fork_init();
    if (status == EINVAL) {
        NVSHMEMI_WARN_PRINT("ibv_fork_init failed with error %d (Possible cause: RDMA resources "
                           "already allocated before this call)\n", status);
        status = 0;
    } else if (status != 0) {
        NVSHMEMI_ERROR_PRINT("ibv_fork_init failed with error %d (%s)\n", status, strerror(status));
        status = NVSHMEMX_ERROR_INTERNAL;
        goto out;
    }
    status = HGPFN(ibgda_hggc_syms, hgCtxGetDevice(&gpu_device_id));
    if (status != HGGC_SUCCESS) {
        status = NVSHMEMX_ERROR_INTERNAL;
        goto out;
    }
    status =
        HGPFN(ibgda_hggc_syms,
              hgDeviceGetAttribute(&flag, (HGdevice_attribute)HG_DEVICE_ATTRIBUTE_DMA_BUF_SUPPORTED,
                                   gpu_device_id));
    if (status != HGGC_SUCCESS) {
        status = 0;
        hggcGetLastError();
        ibgda_state->hggc_support_dmabuf = false;
    } else {
        ibgda_state->hggc_support_dmabuf = (flag == 1);
    }

    ibgda_state->dmabuf_support_for_data_buffers = ibgda_state->hggc_support_dmabuf;
    if (options->IB_DISABLE_DMABUF) {
        ibgda_state->dmabuf_support_for_data_buffers = false;
    }

    if (ibgda_state->dmabuf_support_for_data_buffers == false) {
        if (nvshmemt_ib_common_nv_peer_mem_available() != NVSHMEMX_SUCCESS) {
            NVSHMEMI_ERROR_PRINT(
                "neither nv_peer_mem, or nvidia_peermem detected. Skipping transport.\n");
            status = NVSHMEMX_ERROR_INTERNAL;
            goto out;
        }
    }

    dev_list = ftable.get_device_list(&num_devices);
    NVSHMEMI_NULL_ERROR_JMP(dev_list, status, NVSHMEMX_ERROR_INTERNAL, out,
                            "get_device_list failed \n");

    ibgda_state->common.devices = calloc(MAX_NUM_HCAS, sizeof(struct ibgda_device));
    NVSHMEMI_NULL_ERROR_JMP(ibgda_state->common.devices, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "get_device_list failed \n");

    ibgda_state->common.dev_ids = (int *)malloc(MAX_NUM_PES_PER_NODE * sizeof(int));
    NVSHMEMI_NULL_ERROR_JMP(ibgda_state->common.dev_ids, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "malloc failed \n");

    ibgda_state->common.port_ids = (int *)malloc(MAX_NUM_PES_PER_NODE * sizeof(int));
    NVSHMEMI_NULL_ERROR_JMP(ibgda_state->common.port_ids, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "malloc failed \n");
    nvshmemt_ib_common_parse_hca_filter(hca_filter, ibgda_state->common);

    nic_mapping_memtype_request =
        ibgda_parse_nic_mapping_memtype_request(options->IBGDA_FORCE_NIC_BUF_MEMTYPE);
#ifdef NVSHMEM_IBGDA_SUPPORT_GPUMEM_ONLY
    if (nic_mapping_memtype_request == IBGDA_NIC_MAPPING_MEMTYPE_REQUEST_AUTO) {
        nic_mapping_memtype_request = IBGDA_NIC_MAPPING_MEMTYPE_REQUEST_GPUMEM;
    }
    if (nic_mapping_memtype_request != IBGDA_NIC_MAPPING_MEMTYPE_REQUEST_GPUMEM) {
        NVSHMEMI_ERROR_JMP(
            status, NVSHMEMX_ERROR_NOT_SUPPORTED, out,
            "GPU-initiated communication is compiled with GPU memory support only.\n");
    }
#endif

    status = ibgda_parse_nic_handler_request(&nic_handler_request, options->IBGDA_NIC_HANDLER);
    INFO(ibgda_state->common.log_level, "NVSHMEM_IBGDA_NIC_HANDLER: %s\n",
         options->IBGDA_NIC_HANDLER);
    NVSHMEMI_NZ_ERROR_JMP(status, status, out, "NVSHMEM_IBGDA_NIC_HANDLER is not valid.");

    status = nvshmemt_ib_common_enumerate_devices(&ftable, ibgda_state->common,
                                                  sizeof(struct ibgda_device), hca_filter, dev_list,
                                                  num_devices);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "Device enumeration failed.\n");

    {
        bool device_checked[MAX_NUM_HCAS] = {};
        int write_idx = 0;
        for (int i = 0; i < ibgda_state->common.n_dev_ids; i++) {
            int dev_idx = ibgda_state->common.dev_ids[i];
            struct ibgda_device *ibgda_dev =
                &((struct ibgda_device *)ibgda_state->common.devices)[dev_idx];
            struct nvshmemt_ib_common_device *dev = &ibgda_dev->common_device;

            if (!device_checked[dev_idx]) {
                device_checked[dev_idx] = true;
                const char *name = ftable.get_device_name(dev->dev);

                nic_provider_type_t provider =
                    (ibgda_state->common.options->SNIC_PREFIX &&
                     ibgda_state->common.options->SNIC_PREFIX[0] &&
                     strstr(name, ibgda_state->common.options->SNIC_PREFIX))
                        ? NIC_PROVIDER_TROCE
                        : nic_detect_provider(name, dev->context);
                ibgda_dev->is_troce = provider == NIC_PROVIDER_TROCE;
                ibgda_dev->is_eic = provider == NIC_PROVIDER_EIC;

                const ibgda_nic_ops *ops = ibgda_ops_for_provider(provider);
                bool usable = ibgda_provider_runtime_available(provider);
                if (usable && ops->check_device_caps)
                    usable = ops->check_device_caps(dev->context);
                if (usable) {
                    if (!ops->check_gpu_mapping_nic_uar) {
                        ibgda_dev->nic_handler = IBGDA_NIC_HANDLER_GPU;
                        ibgda_dev->support_nic_buf_on_gpumem = true;
                        ibgda_dev->support_nic_buf_on_hostmem = true;
                    } else if (nic_handler_request == IBGDA_NIC_HANDLER_CPU_GDRCOPY ||
                               nic_handler_request == IBGDA_NIC_HANDLER_CPU_HOST_MEMORY) {
                        ibgda_dev->nic_handler = nic_handler_request;
                    } else {
                        status = ops->check_gpu_mapping_nic_uar(ibgda_dev);
                        ibgda_dev->nic_handler = !status ? IBGDA_NIC_HANDLER_GPU :
                            use_gdrcopy ? IBGDA_NIC_HANDLER_CPU_GDRCOPY :
                                          IBGDA_NIC_HANDLER_CPU_HOST_MEMORY;
                    }
                    if (ops->check_nic_mapping_memtypes)
                        usable = !ops->check_nic_mapping_memtypes(
                            ibgda_state, ibgda_dev, nic_mapping_memtype_request);
                    if (usable && ops->check_extended_atomics)
                        usable = !ops->check_extended_atomics(dev->context);
                    if (usable && ops->query_atomic_endianness) {
                        status = ops->query_atomic_endianness(&atomic_host_endian_size, dev->context);
                        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                              "query_atomic_endianness failed\n");
                    }
                }
                if (!usable) {
                    NVSHMEMI_WARN_PRINT("IBGDA provider unavailable or capabilities unsupported for %s. Skipping.\n", name);
                    if (dev->pd) ftable.dealloc_pd(dev->pd);
                    ftable.close_device(dev->context);
                    dev->context = nullptr;
                    dev->pd = nullptr;
                    continue;
                }

            }

            if (!dev->context) continue;

            nic_provider_type_t provider = ibgda_dev->is_troce
                                               ? NIC_PROVIDER_TROCE
                                               : ibgda_dev->is_eic ? NIC_PROVIDER_EIC
                                                                   : NIC_PROVIDER_MLX5;
            if (ibgda_selected_provider == NIC_PROVIDER_UNKNOWN) {
                ibgda_selected_provider = provider;
                ibgda_ops = ibgda_ops_for_provider(provider);
                if (!ibgda_ops) {
                    NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_NOT_SUPPORTED, out,
                                       "IBGDA provider %s is unavailable.\n",
                                       nic_provider_to_string(provider));
                }
            } else if (provider != ibgda_selected_provider) {
                NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_NOT_SUPPORTED, out,
                                   "IBGDA cannot mix %s and %s providers in one PE.\n",
                                   nic_provider_to_string(ibgda_selected_provider),
                                   nic_provider_to_string(provider));
            }

            ibgda_state->common.dev_ids[write_idx] = ibgda_state->common.dev_ids[i];
            ibgda_state->common.port_ids[write_idx] = ibgda_state->common.port_ids[i];
            write_idx++;
        }
        ibgda_state->common.n_dev_ids = write_idx;

        if (!ibgda_state->common.n_dev_ids) {
            INFO(ibgda_state->common.log_level,
                 "no suitable IB device found after filtering, exiting");
            status = NVSHMEMX_ERROR_INTERNAL;
            goto out;
        }
    }

    for (int i = 0; i < ibgda_state->common.n_dev_ids; i++) {
        device =
            (struct ibgda_device *)ibgda_state->common.devices + ibgda_state->common.dev_ids[i];
        nic_buf_on_gpumem &= device->support_nic_buf_on_gpumem;
        nic_buf_on_hostmem &= device->support_nic_buf_on_hostmem;
        if (device->nic_handler == IBGDA_NIC_HANDLER_CPU_GDRCOPY)
            nic_handler = IBGDA_NIC_HANDLER_CPU_GDRCOPY;
        if (device->nic_handler == IBGDA_NIC_HANDLER_CPU_HOST_MEMORY)
            nic_handler = IBGDA_NIC_HANDLER_CPU_HOST_MEMORY;
    }

    INFO(ibgda_state->common.log_level, "IBGDA provider: %s",
         nic_provider_to_string(ibgda_selected_provider));

    nvshmemt_ib_common_log_device_assignment(ibgda_state->common);

    transport->n_devices = ibgda_state->common.n_dev_ids;
    transport->device_pci_paths = (char **)calloc(transport->n_devices, sizeof(char *));
    NVSHMEMI_NULL_ERROR_JMP(transport->device_pci_paths, status, NVSHMEMX_ERROR_OUT_OF_MEMORY,
                            out, "PCI path allocation failed.\n");
    for (int i = 0; i < transport->n_devices; i++) {
        device = (struct ibgda_device *)ibgda_state->common.devices +
                     ibgda_state->common.dev_ids[i];
        const ibgda_nic_ops *ops = ibgda_ops_for_provider(device->is_eic ? NIC_PROVIDER_EIC :
            device->is_troce ? NIC_PROVIDER_TROCE : NIC_PROVIDER_MLX5);
        status = ops->get_pci_path(device, &transport->device_pci_paths[i],
                                   ibgda_state->common.log_level);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "PCI path discovery failed.\n");
    }

    for (int i = 0; i < transport->n_devices; i++) {
        if (((struct ibgda_device *)ibgda_state->common.devices)[ibgda_state->common.dev_ids[i]]
                .common_device.data_direct &&
            !ibgda_state->common.options->IBGDA_NUM_RC_PER_PE_provided) {
            // Need 8 QPs for achieving bandwidth in data direct device
            ibgda_state->common.options->IBGDA_NUM_RC_PER_PE = 8;
            INFO(ibgda_state->common.log_level,
                 "Setting IBGDA_NUM_RC_PER_PE = 8 as data direct device is detected");
        }
    }

    assert(nic_buf_on_gpumem || nic_buf_on_hostmem);
    if (nic_buf_on_gpumem) {
        ibgda_nic_buf_location = IBGDA_MEM_TYPE_GPU;
        INFO(ibgda_state->common.log_level, "NIC buffer will be on GPU memory.\n");
    } else {
        ibgda_nic_buf_location = IBGDA_MEM_TYPE_HOST;
        INFO(ibgda_state->common.log_level, "NIC buffer will be on host memory.\n");
    }

    assert(nic_handler == IBGDA_NIC_HANDLER_GPU || nic_handler == IBGDA_NIC_HANDLER_CPU_GDRCOPY ||
           nic_handler == IBGDA_NIC_HANDLER_CPU_HOST_MEMORY);
    if (nic_handler == IBGDA_NIC_HANDLER_CPU_GDRCOPY) {
        assert(use_gdrcopy);
        INFO(ibgda_state->common.log_level, "NIC handler will be CPU with gdrcopy backend.\n");
    } else if (nic_handler == IBGDA_NIC_HANDLER_CPU_HOST_MEMORY) {
        INFO(ibgda_state->common.log_level, "NIC handler will be CPU with host memory backend.\n");
    } else {
        INFO(ibgda_state->common.log_level, "NIC handler will be GPU.\n");
    }
    ibgda_nic_handler = nic_handler;

    if (ibgda_ops->init) {
        status = ibgda_ops->init(ibgda_state->common.log_level);
        NVSHMEMI_NZ_ERROR_JMP(status, status, out, "IBGDA provider initialization failed.\n");
    }

    nvshmemt_ib_common_warn_missing_hcas(hca_filter);

    status = hggcDeviceGetStreamPriorityRange(&lowest_stream_priority, &highest_stream_priority);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "stream priority query failed. \n");
    status = hggcStreamCreateWithPriority(&ibgda_state->my_stream, hggcStreamNonBlocking,
                                          highest_stream_priority);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                          "internal stream creation failed. \n");

    ibgda_initialize_cache_state(ibgda_state);

    transport->host_ops.can_reach_peer = nvshmemt_ibgda_can_reach_peer;
    transport->host_ops.connect_endpoints = nvshmemt_ibgda_connect_endpoints;
    transport->host_ops.get_mem_handle = nvshmemt_ibgda_get_mem_handle;
    transport->host_ops.release_mem_handle = nvshmemt_ibgda_release_mem_handle;
    transport->host_ops.show_info = nvshmemt_ibgda_show_info;
    transport->host_ops.progress =
        ((nic_handler == IBGDA_NIC_HANDLER_GPU) ? NULL : nvshmemt_ibgda_progress);
    transport->host_ops.finalize = nvshmemt_ibgda_finalize;
    transport->host_ops.rma = NULL;
    transport->host_ops.amo = NULL;
    transport->host_ops.fence = NULL;
    transport->host_ops.quiet = NULL;
    transport->host_ops.enforce_cst = NULL;
    transport->host_ops.add_device_remote_mem_handles =
        nvshmemt_ibgda_add_device_remote_mem_handles;
    transport->host_ops.put_signal = NULL;

    transport->attr = NVSHMEM_TRANSPORT_ATTR_CONNECTED;
    transport->is_successfully_initialized = true;
    transport->max_op_len = 1ULL << 30;
    transport->atomic_host_endian_min_size = atomic_host_endian_size;
    transport->provider_type = static_cast<int>(ibgda_selected_provider);
    transport->max_reg_mr_length = ibgda_ops->max_reg_mr_length;
    transport->no_proxy = (nic_handler == IBGDA_NIC_HANDLER_GPU);
    transport->type = NVSHMEM_TRANSPORT_LIB_CODE_IBGDA;
    transport->api_version = api_version < NVSHMEM_TRANSPORT_INTERFACE_VERSION
                                 ? api_version
                                 : NVSHMEM_TRANSPORT_INTERFACE_VERSION;

    *t = transport;

out:
    if (status) {
        if (ibgda_ops && ibgda_ops->fini) ibgda_ops->fini();
        ibgda_provider_runtimes(false);
        ibgda_ops = nullptr;
        ibgda_selected_provider = NIC_PROVIDER_UNKNOWN;
        if (options) {
            free(options);
        }
        if (transport) {
            if (transport->device_pci_paths) {
                for (int i = 0; i < transport->n_devices; ++i) free(transport->device_pci_paths[i]);
                free(transport->device_pci_paths);
            }
            if (transport->state) {
                delete (nvshmemt_ibgda_state_t *)transport->state;
            }
            free(transport);
        }
    }
    // TODO: Implement cleanup
    return status;
}
