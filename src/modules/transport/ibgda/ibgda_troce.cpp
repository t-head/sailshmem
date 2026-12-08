/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 * See LICENSE.txt for more license information
 */

#include "ibgda_internal.h"
#include "ibgda_nic_ops.h"

struct nvshmemt_troce_function_table troce_ftable;
static void *troce_handle = nullptr;

static bool troce_provider_runtime_available(void) {
    return troce_handle && troce_ftable.troce_create_qp_with_context &&
           troce_ftable.troce_destroy_qp_with_context &&
           troce_ftable.troce_create_cq_with_context &&
           troce_ftable.troce_destroy_cq_with_context;
}

static int troce_provider_ftable_init(int log_level) {
    if (troce_provider_runtime_available()) return NVSHMEMX_SUCCESS;
    if (troce_handle) nvshmemt_troce_ftable_fini(&troce_handle);
    memset(&troce_ftable, 0, sizeof(troce_ftable));
    return nvshmemt_troce_ftable_init(&troce_handle, &troce_ftable, log_level)
               ? NVSHMEMX_ERROR_NOT_SUPPORTED
               : NVSHMEMX_SUCCESS;
}

static void troce_provider_ftable_fini(void) {
    nvshmemt_troce_ftable_fini(&troce_handle);
    memset(&troce_ftable, 0, sizeof(troce_ftable));
}

static void troce_provider_runtime_init(int log_level, bool disable_data_direct) {
    (void)disable_data_direct;
    (void)troce_provider_ftable_init(log_level);
}

static void troce_provider_runtime_fini(void) {
    troce_provider_ftable_fini();
}

static int troce_get_pci_path(struct ibgda_device *device, char **pci_path,
                              int log_level) {
    device->common_device.data_direct = false;
    return nvshmemt_ib_iface_get_pci_path(ftable.get_device_name(device->common_device.dev),
                                          pci_path, log_level);
}

static int troce_query_atomic_endianness(uint32_t *size, struct ibv_context *) {
    *size = 8;
    return NVSHMEMX_SUCCESS;
}



/* Tracks host memory registered for the troce doorbell/CI mapping, keyed by page address. */
struct hggc_reg_entry {
    void *device_ptr;
    int refcount;
};

static std::unordered_map<void *, hggc_reg_entry> hggc_registered_map;
static std::mutex hggc_map_mutex;

int ibgda_troce_nic_mem_gpu_map(struct ibgda_mem_object **pmobject, void *addr,
                                       size_t size) {
    int status = 0;
    bool did_host_reg = false;

    void *ptr = 0;
    size_t page_size = sysconf(_SC_PAGESIZE);
    void *page_addr = (void *)((uintptr_t)addr & ~(page_size - 1));
    size_t offset_in_page = (uintptr_t)addr - (uintptr_t)page_addr;

    std::lock_guard<std::mutex> lock(hggc_map_mutex);
    auto it = hggc_registered_map.find(page_addr);

    struct ibgda_mem_object *mobject =
        (struct ibgda_mem_object *)calloc(1, sizeof(struct ibgda_mem_object));
    NVSHMEMI_NULL_ERROR_JMP(mobject, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "Unable to allocate a new mobject.\n");
    if (it != hggc_registered_map.end()) {
        it->second.refcount++;
        ptr = (void *)((uintptr_t)it->second.device_ptr + offset_in_page);
    } else {
        status = hggcHostRegister(
            page_addr, page_size,
            hggcHostRegisterPortable | hggcHostRegisterMapped | hggcHostRegisterIoMemory);
        if (status != hggcSuccess) {
            NVSHMEMI_WARN_PRINT("hggcHostRegister failed with error=%d.\n", status);
            hggcGetLastError();
            status = NVSHMEMX_ERROR_INTERNAL;
            goto out;
        }
        did_host_reg = true;

        void *page_dev_ptr;
        status = hggcHostGetDevicePointer(&page_dev_ptr, page_addr, 0);
        NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_INTERNAL, out,
                              "hggcHostGetDevicePointer failed.\n");

        hggc_registered_map[page_addr] = {page_dev_ptr, 1};
        ptr = (void *)((uintptr_t)page_dev_ptr + offset_in_page);
    }

    mobject->mem_type = IBGDA_MEM_TYPE_NIC;

    mobject->base.cpu_ptr = addr;
    mobject->base.gpu_ptr = ptr;
    mobject->base.size = size;

    mobject->aligned.cpu_ptr = addr;
    mobject->aligned.gpu_ptr = ptr;
    mobject->aligned.size = size;

    mobject->has_cpu_mapping = true;
    mobject->has_gpu_mapping = true;
    mobject->has_nic_mapping = true;
    mobject->troce_reg = addr;

    *pmobject = mobject;

out:
    if (status) {
        if (did_host_reg) {
            hggcError_t _status = hggcHostUnregister(page_addr);
            HGGC_RUNTIME_ERROR_STRING(_status);
        }
        if (mobject) free(mobject);
    }
    return status;
}

static void ibgda_nic_mem_cpu_unmap(struct ibgda_mem_object *mobject) {
    assert(mobject->mem_type == IBGDA_MEM_TYPE_NIC);

    free(mobject);
}

static void ibgda_troce_nic_mem_gpu_unmap(struct ibgda_mem_object *mobject) {
    hggcError_t status;

    if (!mobject) return;

    assert(mobject->mem_type == IBGDA_MEM_TYPE_NIC);

    size_t page_size = sysconf(_SC_PAGESIZE);
    void *page_addr = (void *)((uintptr_t)mobject->troce_reg & ~(page_size - 1));

    std::lock_guard<std::mutex> lock(hggc_map_mutex);
    auto it = hggc_registered_map.find(page_addr);
    if (it != hggc_registered_map.end()) {
        it->second.refcount--;
        if (it->second.refcount == 0) {
            status = hggcHostUnregister(page_addr);
            HGGC_RUNTIME_ERROR_STRING(status);
            hggc_registered_map.erase(it);
        }
    }

    free(mobject);
}

void ibgda_troce_unmap_and_free_qp_uar(struct ibgda_mem_object *mobject) {
    if (!mobject) return;

    if (mobject->has_gpu_mapping)
        ibgda_troce_nic_mem_gpu_unmap(mobject);
    else
        ibgda_nic_mem_cpu_unmap(mobject);
}

static int ibgda_troce_create_cq(struct ibgda_cq **pgcq, struct ibgda_device *device, int cc = 0) {
    int status = 0;

    struct ibgda_cq *gcq = NULL;

    struct ibv_pd *pd = device->common_device.pd;
    struct ibv_context *context = pd->context;
    size_t num_cqe = 1;  /* single-slot CQ: counter-only poll, no owner/cq_tail tracking */

    struct troce_cq_context *cq_ctx = NULL;
    off_t cq_offset = device->cq_shared_object.cur_cq_off;

    gcq = (struct ibgda_cq *)calloc(1, sizeof(struct ibgda_cq));
    NVSHMEMI_NULL_ERROR_JMP(gcq, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "Unable to allocate mem for cq.\n");

    cq_ctx = (struct troce_cq_context *)calloc(1, sizeof(struct troce_cq_context));
    NVSHMEMI_NULL_ERROR_JMP(cq_ctx, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "Unable to allocate mem for cq_ctx.\n");

    cq_ctx->addr = (void *)((uintptr_t)device->cq_shared_object.cq_mobject->aligned.gpu_ptr + cq_offset);
    cq_ctx->len = device->cq_shared_object.cq_buf_size_per_cq;
    cq_ctx->alloc_type = TROCE_ALLOC_GPU;
    cq_ctx->flags = IBV_CREATE_CQ_ATTR_IGNORE_OVERRUN;

    gcq->troce_cq = troce_ftable.troce_create_cq_with_context(context, num_cqe, NULL, 0, cq_ctx);
    NVSHMEMI_NULL_ERROR_JMP(gcq->troce_cq, status, NVSHMEMX_ERROR_INTERNAL, out,
                            "Unable to create CQ.\n");

    gcq->cqn = cq_ctx->cqn;
    gcq->num_cqe = num_cqe;
    gcq->cq_mobject = device->cq_shared_object.cq_mobject;
    gcq->cq_offset = cq_offset;
    gcq->cq_ctx = cq_ctx;

    device->cq_shared_object.cur_cq_off += device->cq_shared_object.cq_buf_size_per_cq;

    gcq->device_type = IBGDA_TROCE;

    *pgcq = gcq;

out:
    if (status) {
        if (cq_ctx) free(cq_ctx);
        if (gcq) free(gcq);
    }
    return status;
}

static int ibgda_troce_qp_rst2init(struct ibgda_ep *ep, const struct ibgda_device *device,
                                   int portid) {
    int status = 0;
    struct ibv_qp_attr attr;
    int flags;

    memset(&attr, 0, sizeof(attr));
    attr.qp_state = IBV_QPS_INIT;
    attr.port_num = portid;
    attr.pkey_index = 0;
    attr.qp_access_flags =
        IBV_ACCESS_REMOTE_WRITE | IBV_ACCESS_REMOTE_READ | IBV_ACCESS_REMOTE_ATOMIC;
    flags = IBV_QP_STATE | IBV_QP_PKEY_INDEX | IBV_QP_PORT | IBV_QP_ACCESS_FLAGS;
    status = ftable.modify_qp(ep->troce_qp, &attr, flags);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                          "Error in ibv_modify_qp for RST2INIT_QP with status %x\n", status);

    ep->portid = portid;
out:
    return status;
}

static int ibgda_troce_rc_init2rtr(nvshmemt_ibgda_state_t *ibgda_state, struct ibgda_ep *ep,
                             const struct ibgda_device *device, int portid,
                             struct ibgda_rc_handle *peer_ep_handle) {
    int status = 0;
    struct ibv_qp_attr qp_attr;
    int attr_mask;

    const struct ibv_port_attr *port_attr =
        device->common_device.port_attr + (portid - 1);

    assert(ep->qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_TROCE_RC);

    memset(&qp_attr, 0, sizeof(qp_attr));

    /* RC INIT -> RTR required fields */
    qp_attr.qp_state           = IBV_QPS_RTR;
    qp_attr.path_mtu           = std::min(port_attr->active_mtu, peer_ep_handle->mtu);
    qp_attr.dest_qp_num        = peer_ep_handle->qpn;
    qp_attr.rq_psn             = 0;
    qp_attr.max_dest_rd_atomic =
        device->common_device.device_attr.max_qp_rd_atom;
    qp_attr.min_rnr_timer      = IBGDA_MIN_RNR_NAK;

    /* Address vector (no ibv_ah needed; ah_attr is consumed inline) */
    qp_attr.ah_attr.port_num      = portid;
    qp_attr.ah_attr.sl            = ibgda_state->common.options->IB_SL;
    qp_attr.ah_attr.src_path_bits = 0;

    if (port_attr->link_layer == IBV_LINK_LAYER_INFINIBAND) {
        qp_attr.ah_attr.is_global = 0;
        qp_attr.ah_attr.dlid      = peer_ep_handle->lid;
    } else if (port_attr->link_layer == IBV_LINK_LAYER_ETHERNET) {
        /* RoCE: must use GRH, resolve local GID index first */
        ib_get_gid_index(&ftable, device->common_device.context, portid, port_attr,
                         (int *)&device->common_device.gid_info[portid - 1].local_gid_index,
                         ibgda_state->common.log_level, ibgda_state->common.options);
        ftable.query_gid(device->common_device.context, portid,
                         device->common_device.gid_info[portid - 1].local_gid_index,
                         (ibv_gid *)&device->common_device.gid_info[portid - 1].local_gid);

        qp_attr.ah_attr.is_global = 1;
        qp_attr.ah_attr.dlid      = 0;  /* not used on RoCE */
        qp_attr.ah_attr.grh.dgid.global.subnet_prefix = peer_ep_handle->spn;
        qp_attr.ah_attr.grh.dgid.global.interface_id  = peer_ep_handle->iid;
        qp_attr.ah_attr.grh.sgid_index    = device->common_device.gid_info[portid - 1].local_gid_index;
        qp_attr.ah_attr.grh.hop_limit     = IBGDA_GRH_HOP_LIMIT;
        qp_attr.ah_attr.grh.traffic_class = ibgda_state->common.options->IB_TRAFFIC_CLASS;
        qp_attr.ah_attr.grh.flow_label    = 0;
    } else {
        status = NVSHMEMX_ERROR_INTERNAL;
        NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                           "Unsupported link_layer %d\n", port_attr->link_layer);
    }

    attr_mask = IBV_QP_STATE              |
                IBV_QP_AV                 |
                IBV_QP_PATH_MTU           |
                IBV_QP_DEST_QPN           |
                IBV_QP_RQ_PSN             |
                IBV_QP_MAX_DEST_RD_ATOMIC |
                IBV_QP_MIN_RNR_TIMER;

    status = ftable.modify_qp(ep->troce_qp, &qp_attr, attr_mask);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                          "ibv_modify_qp(INIT2RTR) failed: %d (%s)\n",
                          status, strerror(status));

    if (troce_ftable.trocedv_query_qp_attr) {
        struct trocedv_qp_attr tc_attr = {};
        tc_attr.attr_mask = TROCEDV_QP_ATTR_TC;
        status = troce_ftable.trocedv_query_qp_attr(ep->troce_qp, &tc_attr);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                              "trocedv_query_qp_attr failed: %d\n", status);
        if (!(tc_attr.actual_mask & TROCEDV_QP_ATTR_TC)) {
            status = NVSHMEMX_ERROR_INTERNAL;
            NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                  "trocedv_query_qp_attr: TC attr not filled\n");
        }
        ep->tc = tc_attr.tc;
    }

out:
    return status;
}

static int ibgda_troce_qp_rtr2rts(struct ibgda_ep *ep, const struct ibgda_device *device,
                                  int portid) {
    int status = 0;
    struct ibv_qp_attr qp_attr;
    int attr_mask;

    memset(&qp_attr, 0, sizeof(qp_attr));

    /* RC RTR -> RTS required fields */
    qp_attr.qp_state = IBV_QPS_RTS;
    qp_attr.timeout = 20; /* primary_address_path.ack_timeout */
    qp_attr.retry_cnt = 7;
    qp_attr.rnr_retry = 7;
    qp_attr.sq_psn = 0;                                          /* next_send_psn */
    qp_attr.max_rd_atomic = device->common_device.device_attr.max_qp_rd_atom;  /* log_sra_max */

    attr_mask = IBV_QP_STATE | IBV_QP_TIMEOUT | IBV_QP_RETRY_CNT | IBV_QP_RNR_RETRY |
                IBV_QP_SQ_PSN | IBV_QP_MAX_QP_RD_ATOMIC;

    status = ftable.modify_qp(ep->troce_qp, &qp_attr, attr_mask);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                          "ibv_modify_qp(RTR2RTS) failed: %d (%s)\n", status, strerror(status));

out:
    return status;
}

static int ibgda_troce_create_cq_shared_objects(nvshmemt_ibgda_state_t *ibgda_state,
                                                struct ibgda_device *device, int n_pes,
                                                int num_rc_eps_per_pe) {
    int status = 0;

    /* device->rc.num_eps_per_pe is only accumulated once the endpoints are created, so
       the buffer has to be sized from the endpoint count the caller is about to ask
       for. Sizing it from the device counter allocates a zero-length buffer and every
       CQ then rings outside of it. */
    unsigned int num_cqs = num_rc_eps_per_pe * n_pes * 2;

    assert(ibgda_qp_depth > 0);
    size_t num_cqe = 1;  /* single-slot CQ: counter-only poll, no owner/cq_tail tracking */
    size_t cq_buf_size_per_cq = std::max<size_t>(num_cqe * NVSHMEMI_IBGDA_CQE_SIZE, (size_t)4096);  /* provider requires page-aligned len */
    size_t cq_buf_size = num_cqs * cq_buf_size_per_cq;

    struct ibgda_mem_object *cq_mobject = NULL;

    // Allocate and map CQ buffer for all CQs.
    status = ibgda_nic_control_alloc(&cq_mobject, cq_buf_size, IBGDA_GPAGE_SIZE);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "cannot allocate cq buf.\n");

    status = hggcMemset(cq_mobject->base.gpu_ptr, 0xff, cq_mobject->base.size);
    NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_INTERNAL, out,
                          "hggcMemset failed.\n");

    // Output
    device->cq_shared_object.cq_buf_size_per_cq = cq_buf_size_per_cq;
    device->cq_shared_object.cq_mobject = cq_mobject;

out:
    if (status) {
        if (cq_mobject) {
            ibgda_nic_control_free(cq_mobject);
        }
    }
    return status;
}

static int ibgda_troce_create_qp_shared_objects(nvshmemt_ibgda_state_t *ibgda_state,
                                                struct ibgda_device *device, int n_pes,
                                                int num_rc_eps_per_pe) {
    int status = 0;

    struct ibv_cq *recv_cq = NULL;

    struct ibgda_mem_object *prod_idx_mobject = NULL;
    uint64_t *prod_idx_cache = NULL;
    uint64_t *prod_idx_snapshot = NULL;
    /* Sized from the requested endpoint count for the same reason as the CQ buffer. */
    unsigned int num_eps = num_rc_eps_per_pe * n_pes;

    assert(ibgda_qp_depth > 0);
    size_t num_wqebb = ibgda_round_up_pow2_or_0(ibgda_qp_depth);
    num_wqebb = std::max<size_t>(ibgda_qp_depth, TROCE_SQ_MIN_WQEBB / TROCE_SEND_WQE_BB_FACTOR);

    size_t sq_buf_size_per_qp;
    size_t sq_buf_size;
    size_t rq_buf_size_per_qp;
    size_t rq_buf_size;
    struct ibgda_mem_object *sq_mobject = NULL;
    struct ibgda_mem_object *rq_mobject = NULL;

#if 0
    if (ibgda_nic_handler == IBGDA_NIC_HANDLER_CPU_GDRCOPY ||
        ibgda_nic_handler == IBGDA_NIC_HANDLER_CPU_HOST_MEMORY) {
        if (ibgda_nic_handler == IBGDA_NIC_HANDLER_CPU_GDRCOPY) {
            status = ibgda_gpu_mem_alloc(&prod_idx_mobject, sizeof(uint64_t) * num_eps,
                                         IBGDA_GPAGE_SIZE, true);
            NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                  "cannot allocate prod_idx_mobject.\n");
        } else {
            status = ibgda_host_mem_alloc(&prod_idx_mobject, sizeof(uint64_t) * num_eps,
                                          IBGDA_GPAGE_SIZE, true);
            NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                  "cannot allocate prod_idx_mobject.\n");
        }

        prod_idx_cache = (uint64_t *)calloc(num_eps, sizeof(uint64_t));
        NVSHMEMI_NULL_ERROR_JMP(prod_idx_cache, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                                "Unable to allocate mem for prod_idx_cache.\n");

        prod_idx_snapshot = (uint64_t *)calloc(num_eps, sizeof(uint64_t));
        NVSHMEMI_NULL_ERROR_JMP(prod_idx_snapshot, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                                "Unable to allocate mem for prod_idx_snapshot.\n");
    }
#endif

    // Allocate and map WQ buffer for all QPs.
    // Todo: reduce the size of wq buffer.
    sq_buf_size_per_qp = ROUNDUP(num_wqebb * TROCE_SEND_WQE_BB * TROCE_SEND_WQE_BB_FACTOR, TROCE_SQ_ALIGN);
    sq_buf_size = sq_buf_size_per_qp * num_eps;
    status = ibgda_nic_control_alloc(&sq_mobject, sq_buf_size, IBGDA_GPAGE_SIZE);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "cannot allocate sq buf.\n");

    rq_buf_size_per_qp = ROUNDUP(num_wqebb * TROCE_RECV_WQE_BB, TROCE_RQ_ALIGN);
    rq_buf_size = rq_buf_size_per_qp * num_eps;
    status = ibgda_nic_control_alloc(&rq_mobject, rq_buf_size, IBGDA_GPAGE_SIZE);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "cannot allocate rq buf.\n");

    // Output
#if 0
    device->qp_shared_object.prod_idx_mobject = prod_idx_mobject;
    device->qp_shared_object.prod_idx_cache = prod_idx_cache;
    device->qp_shared_object.prod_idx_snapshot = prod_idx_snapshot;
#endif
    device->qp_shared_object.sq_buf_size_per_qp = sq_buf_size_per_qp;
    device->qp_shared_object.sq_mobject = sq_mobject;
    device->qp_shared_object.rq_buf_size_per_qp = rq_buf_size_per_qp;
    device->qp_shared_object.rq_mobject = rq_mobject;

out:
    if (status) {
        if (sq_mobject) {
            ibgda_nic_control_free(sq_mobject);
        }
        if (rq_mobject) {
            ibgda_nic_control_free(rq_mobject);
        }
#if 0
        if (prod_idx_mobject) {
            if (ibgda_nic_handler == IBGDA_NIC_HANDLER_CPU_GDRCOPY)
                ibgda_gpu_mem_free(prod_idx_mobject);
            else
                ibgda_host_mem_free(prod_idx_mobject);
        }
        if (prod_idx_cache) free(prod_idx_cache);
        if (prod_idx_snapshot) free(prod_idx_snapshot);
#endif
    }
    return status;
}

static int ibgda_troce_create_qp(nvshmemt_ibgda_state_t *ibgda_state, struct ibgda_ep **ep_ptr,
                                 struct ibgda_device *device, int portid, uint32_t qp_idx,
                                 nvshmemi_ibgda_device_qp_type_t qp_type, bool shared_rq = true) {
    struct ibv_pd *pd = device->common_device.pd;
    struct ibv_context *context = pd->context;
    struct ibgda_ep *ep = NULL;

    struct ibgda_mem_object *uar_mobject = NULL;

    struct ibgda_cq *send_cq = NULL;
    struct ibgda_cq *recv_cq = NULL;

    size_t num_wqebb = ibgda_round_up_pow2_or_0(ibgda_qp_depth);
    num_wqebb = std::max<size_t>(ibgda_qp_depth, TROCE_SQ_MIN_WQEBB / TROCE_SEND_WQE_BB_FACTOR);
    size_t num_recv_wqe = ibgda_qp_depth;
    size_t recv_wqe_size = 16;

    int status = 0;

    struct ibv_qp_init_attr qp_init_attr = {};

    struct troce_qp_context *qp_ctx = NULL;

    off_t sq_offset = 0;
    off_t rq_offset = 0;

    assert(qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_TROCE_RC);

    // Create send_cq on GPU memory.
    status = ibgda_troce_create_cq(&send_cq, device, 0);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "ibgda_create_cq failed.\n");

    status = ibgda_troce_create_cq(&recv_cq, device, 0);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "ibgda_create_cq failed.\n");

    ep = (struct ibgda_ep *)calloc(1, sizeof(struct ibgda_ep));
    NVSHMEMI_NULL_ERROR_JMP(ep, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "Unable to allocate mem for ep.\n");

    /* Like the mlx5 RC path, each troce QP owns its internal fetch buffer. */
    status = ibgda_rc_create_internal_buffer(ep, ibgda_state, device);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                          "ibgda_rc_create_internal_buffer failed.\n");

    qp_ctx = (struct troce_qp_context *)calloc(1, sizeof(struct troce_qp_context));
    NVSHMEMI_NULL_ERROR_JMP(qp_ctx, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "Unable to allocate mem for qp_ctx.\n");

    memset(&qp_init_attr, 0, sizeof(qp_init_attr));
    qp_init_attr.send_cq = send_cq->troce_cq;
    qp_init_attr.recv_cq = recv_cq->troce_cq;
    qp_init_attr.qp_type = IBV_QPT_RC;
    qp_init_attr.cap.max_send_wr = num_wqebb;
    qp_init_attr.cap.max_recv_wr = num_wqebb;
    qp_init_attr.cap.max_send_sge = 1;
    qp_init_attr.cap.max_recv_sge = 1;

    sq_offset = device->qp_shared_object.cur_sq_off;
    rq_offset = device->qp_shared_object.cur_rq_off;

    qp_ctx->alloc_type = TROCE_ALLOC_GPU;
    qp_ctx->sq_addr = (void *)((uintptr_t)device->qp_shared_object.sq_mobject->aligned.gpu_ptr + sq_offset);
    qp_ctx->sq_len = device->qp_shared_object.sq_buf_size_per_qp;
    qp_ctx->rq_addr = (void *)((uintptr_t)device->qp_shared_object.rq_mobject->aligned.gpu_ptr + rq_offset);
    qp_ctx->rq_len = device->qp_shared_object.rq_buf_size_per_qp;

    ep->troce_qp = troce_ftable.troce_create_qp_with_context(pd, &qp_init_attr, qp_ctx);
    NVSHMEMI_NULL_ERROR_JMP(ep->troce_qp, status, NVSHMEMX_ERROR_INTERNAL, out,
                            "Unable to create QP for EP.\n");

    // Map UAR. This will be used as a DB/BF register.
    status = ibgda_troce_nic_mem_gpu_map(&uar_mobject, qp_ctx->sq_tail_reg, TROCE_SQ_UAR_SIZE);
    if (status) {
        NVSHMEMI_WARN_PRINT(
            "ibgda_troce_nic_mem_gpu_map failed. We may need to use the CPU fallback path.\n");
        status = NVSHMEMX_ERROR_INTERNAL;
        goto out;
    }

    ep->qpn = ep->troce_qp->qp_num;
    ep->portid = portid;
    ep->sq_cnt = qp_ctx->sq_len / TROCE_SEND_WQE_BB;
    ep->sq_buf_offset = 0;
    ep->rq_cnt = qp_ctx->rq_len / TROCE_RECV_WQE_BB;
    ep->rq_buf_offset = 0;
    ep->qp_ctrl.qp_ctx = qp_ctx;

    ep->qp_ctrl.sq_mobject = device->qp_shared_object.sq_mobject;
    ep->qp_ctrl.sq_offset = sq_offset;
    device->qp_shared_object.cur_sq_off += device->qp_shared_object.sq_buf_size_per_qp;

    ep->qp_ctrl.rq_mobject = device->qp_shared_object.rq_mobject;
    ep->qp_ctrl.rq_offset = rq_offset;
    device->qp_shared_object.cur_rq_off += device->qp_shared_object.rq_buf_size_per_qp;

    ep->uar_mobject = uar_mobject;

    ep->send_cq = send_cq;
    ep->recv_cq = recv_cq;

    ep->qp_type = qp_type;

    ep->user_index = qp_idx;

    *ep_ptr = ep;

out:
    if (status) {
        if (uar_mobject) ibgda_troce_unmap_and_free_qp_uar(uar_mobject);
        if (ep && ep->troce_qp && qp_ctx)
            troce_ftable.troce_destroy_qp_with_context(ep->troce_qp, qp_ctx);
        if (send_cq) ibgda_destroy_cq(send_cq);
        if (recv_cq) ibgda_destroy_cq(recv_cq);
        if (qp_ctx) free(qp_ctx);
        if (ep) free(ep);
    }

    return status;
}


static int ibgda_troce_destroy_cq(struct ibgda_cq *cq) {
    int status = troce_ftable.troce_destroy_cq_with_context(cq->troce_cq, cq->cq_ctx);
    if (status) NVSHMEMI_ERROR_PRINT("troce destroy_cq failed.\n");
    free(cq->cq_ctx);
    free(cq);
    return status ? NVSHMEMX_ERROR_INTERNAL : NVSHMEMX_SUCCESS;
}

static int ibgda_troce_create_cq_adapter(nvshmemt_ibgda_state_t *, struct ibgda_cq **out,
                                         struct ibgda_device *device, int) {
    return ibgda_troce_create_cq(out, device, 0);
}

static int ibgda_troce_create_qp_adapter(nvshmemt_ibgda_state_t *state, struct ibgda_ep **out,
                                         struct ibgda_device *device, int portid,
                                         uint32_t qp_idx, nvshmemi_ibgda_device_qp_type_t,
                                         bool) {
    return ibgda_troce_create_qp(state, out, device, portid, qp_idx,
                                 NVSHMEMI_IBGDA_DEVICE_QP_TYPE_TROCE_RC, false);
}

static int ibgda_troce_qp_rst2init_adapter(nvshmemt_ibgda_state_t *, struct ibgda_ep *ep,
                                            const struct ibgda_device *device, int portid) {
    return ibgda_troce_qp_rst2init(ep, device, portid);
}

static int ibgda_troce_qp_rtr2rts_adapter(nvshmemt_ibgda_state_t *, struct ibgda_ep *ep,
                                           const struct ibgda_device *device) {
    return ibgda_troce_qp_rtr2rts(ep, device, ep->portid);
}

static int ibgda_troce_destroy_ep(struct ibgda_ep *ep) {
    if (ep->troce_qp && ep->qp_ctrl.qp_ctx)
        troce_ftable.troce_destroy_qp_with_context(ep->troce_qp, ep->qp_ctrl.qp_ctx);
    free(ep->qp_ctrl.qp_ctx);
    ibgda_troce_unmap_and_free_qp_uar(ep->uar_mobject);
    return NVSHMEMX_SUCCESS;
}

static void ibgda_troce_populate_device_qp(nvshmemi_ibgda_device_qp_t *dev_qp,
                                         const struct ibgda_device *device,
                                         const struct ibgda_ep *ep, int ep_idx) {
    const struct ibgda_qp_control_structures *qp_ctrl = &ep->qp_ctrl;
    dev_qp->data_path_type = QP_DATA_PATH_TROCE;
    /* troce keeps the SQ and RQ in separate mobjects and has no DBR record:
        the producer index is rung through the mapped UAR CI page instead. */
    dev_qp->tx_wq.wqe = (void *)((uintptr_t)qp_ctrl->sq_mobject->aligned.gpu_ptr +
                                    qp_ctrl->sq_offset + ep->sq_buf_offset);
    if (ibgda_nic_handler == IBGDA_NIC_HANDLER_GPU) {
        assert(ep->uar_mobject->has_gpu_mapping);
        dev_qp->tx_wq.bf = (void *)ep->uar_mobject->aligned.gpu_ptr;
    } else {
        NVSHMEMI_ERROR_PRINT("troce requires the GPU NIC handler.\n");
        assert(0);
    }

    dev_qp->tx_wq.nwqes = ep->sq_cnt;
    dev_qp->rx_wq.nwqes = ep->rq_cnt;
    dev_qp->rx_wq.wqe = (void *)((uintptr_t)qp_ctrl->rq_mobject->aligned.gpu_ptr +
                                    qp_ctrl->rq_offset + ep->rq_buf_offset);
    dev_qp->rx_wq.bf = NULL;

    dev_qp->ibuf.buf = (void *)(ep->qp_ctrl.internal_buf.mem_object->aligned.gpu_ptr);
    dev_qp->ibuf.nslots = ibgda_num_fetch_slots_per_rc;
    dev_qp->ibuf.lkey = htobe32(ep->qp_ctrl.internal_buf.mem_handle->lkey);
    dev_qp->ibuf.rkey = htobe32(ep->qp_ctrl.internal_buf.mem_handle->rkey);

}

static int ibgda_troce_reg_mem_handle(nvshmemt_ibgda_state_t *state,
                                       struct ibgda_device *device,
                                       nvshmem_mem_handle_t *handle, void *buf, size_t length,
                                       bool local_only, void *alias_va_ptr) {
    return nvshmemt_ib_common_reg_mem_handle(
        &ftable, device->common_device.pd, handle, buf, length, local_only,
        state->dmabuf_support_for_data_buffers, ibgda_hggc_syms, state->common.log_level,
        state->common.options->IB_ENABLE_RELAXED_ORDERING, alias_va_ptr);
}

static __be32 ibgda_troce_device_key(uint32_t key) { return htobe32(key); }

static void ibgda_troce_populate_device_cq(nvshmemi_ibgda_device_cq_t *out,
                                           const struct ibgda_cq *) {
    out->dbrec = nullptr;
}

const ibgda_nic_ops *ibgda_get_troce_ops() {
    static const ibgda_nic_ops ops = {
        NIC_PROVIDER_TROCE, nullptr, nullptr, nullptr,
        ibgda_troce_create_cq_adapter, ibgda_troce_destroy_cq,
        ibgda_troce_create_cq_shared_objects, ibgda_troce_create_qp_shared_objects,
        ibgda_troce_create_qp_adapter, ibgda_troce_qp_rst2init_adapter, nullptr,
        ibgda_troce_rc_init2rtr, ibgda_troce_qp_rtr2rts_adapter, ibgda_troce_destroy_ep,
        ibgda_troce_reg_mem_handle, ibgda_troce_device_key,
        ibgda_troce_populate_device_qp, false, ibgda_troce_populate_device_cq,
        nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
        NVSHMEMI_IBGDA_DEVICE_TROCE, false, 0,
        nullptr, nullptr, nullptr,
        troce_provider_runtime_init, troce_provider_runtime_fini, troce_provider_runtime_available,
        nullptr, nullptr, troce_query_atomic_endianness, nullptr, nullptr, troce_get_pci_path};
    return &ops;
}
