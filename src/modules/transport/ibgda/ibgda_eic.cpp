/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 * See LICENSE.txt for more license information
 */

#include "ibgda_internal.h"
#include "ibgda_nic_ops.h"

/*
 * EIC IBGDA provider implementation.
 */

#if IBGDA_HAVE_FIC2DV

using ibgda_eic_create_cq_fn_t = struct ibv_cq *(*)(struct ibv_context *, int,
                                                     struct eic_cq_context *,
                                                     struct ibv_comp_channel *, int);

static void *ibgda_eic_handle = nullptr;
static ibgda_eic_create_cq_fn_t ibgda_eic_create_cq_fn = nullptr;

static void ibgda_eic_ftable_fini() {
    ibgda_eic_create_cq_fn = nullptr;
    if (ibgda_eic_handle) {
        if (dlclose(ibgda_eic_handle))
            NVSHMEMI_WARN_PRINT("EIC dlclose failed: %s\n", dlerror());
        ibgda_eic_handle = nullptr;
    }
}

static int ibgda_eic_ftable_init(int log_level) {
    if (ibgda_eic_create_cq_fn) return NVSHMEMX_SUCCESS;
    ibgda_eic_handle = dlopen("libfic2.so.1", RTLD_LAZY | RTLD_LOCAL);
    if (!ibgda_eic_handle) {
        INFO(log_level, "EIC: libfic2.so.1 unavailable: %s", dlerror());
        return NVSHMEMX_ERROR_NOT_SUPPORTED;
    }
    dlerror();
    void *symbol = dlsym(ibgda_eic_handle, "eic_create_cq_custom");
    const char *error = dlerror();
    if (error || !symbol) {
        INFO(log_level, "EIC: eic_create_cq_custom unavailable: %s", error ? error : "unknown");
        ibgda_eic_ftable_fini();
        return NVSHMEMX_ERROR_NOT_SUPPORTED;
    }
    ibgda_eic_create_cq_fn = reinterpret_cast<ibgda_eic_create_cq_fn_t>(symbol);
    return NVSHMEMX_SUCCESS;
}

struct ibgda_eic_hggc_table {
    HGresult(HGGCAPI *hgEicMemAlloc)(HGdeviceptr *, size_t, uint32_t);
};

HG_DEFINE_UUID(HG_EIT_ID_EIC, 0xdaef2d48, 0xce2a, 0x4b6e, 0x8125, 0xeef148923921)

static const ibgda_eic_hggc_table *ibgda_eic_hggc_table = nullptr;

static int ibgda_eic_gpu_mem_alloc(void **ptr, size_t size) {
    if (!ibgda_eic_hggc_table) {
        const void *table = nullptr;
        HGresult result = hgGetExportTable(&table, (const HGuuid *)&HG_EIT_ID_EIC);
        ibgda_eic_hggc_table = static_cast<const struct ibgda_eic_hggc_table *>(table);
        if (result != HGGC_SUCCESS || !ibgda_eic_hggc_table ||
            !ibgda_eic_hggc_table->hgEicMemAlloc) {
            ibgda_eic_hggc_table = nullptr;
            NVSHMEMI_ERROR_PRINT("EIC contiguous GPU allocator unavailable: %d\n", result);
            return NVSHMEMX_ERROR_NOT_SUPPORTED;
        }
    }
    HGdeviceptr gpu_ptr = 0;
    /* EIC's CQ and WQ backing memory must be physically contiguous. */
    HGresult result = ibgda_eic_hggc_table->hgEicMemAlloc(&gpu_ptr, size, 1u << 1);
    if (result != HGGC_SUCCESS) return NVSHMEMX_ERROR_OUT_OF_MEMORY;
    *ptr = reinterpret_cast<void *>(static_cast<uintptr_t>(gpu_ptr));
    return NVSHMEMX_SUCCESS;
}

static int ibgda_eic_map_doorbell(struct ibgda_mem_object **out, void *reg, size_t size) {
    if (!reg) return NVSHMEMX_ERROR_INTERNAL;
    auto *mem = static_cast<struct ibgda_mem_object *>(calloc(1, sizeof(struct ibgda_mem_object)));
    if (!mem) return NVSHMEMX_ERROR_OUT_OF_MEMORY;
    mem->mem_type = IBGDA_MEM_TYPE_NIC;
    mem->base.cpu_ptr = mem->aligned.cpu_ptr = reg;
    mem->base.size = mem->aligned.size = size;
    mem->has_cpu_mapping = true;
    int status = hggcHostRegister(reg, size,
                                  hggcHostRegisterPortable | hggcHostRegisterIoMemory |
                                      hggcHostRegisterMapped);
    if (status != hggcSuccess) {
        free(mem);
        return NVSHMEMX_ERROR_INTERNAL;
    }
    mem->has_gpu_mapping = true;
    status = hggcHostGetDevicePointer(&mem->base.gpu_ptr, reg, 0);
    if (status != hggcSuccess || !mem->base.gpu_ptr) {
        hggcHostUnregister(reg);
        free(mem);
        return NVSHMEMX_ERROR_INTERNAL;
    }
    mem->aligned.gpu_ptr = mem->base.gpu_ptr;
    *out = mem;
    return NVSHMEMX_SUCCESS;
}

static int ibgda_eic_unmap_doorbell(struct ibgda_mem_object *mem) {
    if (!mem) return NVSHMEMX_SUCCESS;
    int status = NVSHMEMX_SUCCESS;
    if (mem->has_gpu_mapping && hggcHostUnregister(mem->base.cpu_ptr) != hggcSuccess) {
        NVSHMEMI_ERROR_PRINT("EIC doorbell unregister failed.\n");
        status = NVSHMEMX_ERROR_INTERNAL;
    }
    free(mem);
    return status;
}

static int ibgda_eic_destroy_shared_objects(nvshmemt_ibgda_state_t *state,
                                             struct ibgda_device *device) {
    int status = ibgda_destroy_internal_buffer(&device->qp_shared_object.internal_buf, state);
    if (device->qp_shared_object.wq_mobject) {
        ibgda_nic_control_free(device->qp_shared_object.wq_mobject);
        device->qp_shared_object.wq_mobject = nullptr;
    }
    if (device->cq_shared_object.cq_mobject) {
        ibgda_nic_control_free(device->cq_shared_object.cq_mobject);
        device->cq_shared_object.cq_mobject = nullptr;
    }
    return status;
}

static int ibgda_eic_create_cq_shared_objects(nvshmemt_ibgda_state_t *,
                                                struct ibgda_device *device, int n_pes,
                                                int num_rc_eps_per_pe) {
    if (num_rc_eps_per_pe <= 0) return NVSHMEMX_SUCCESS;
    size_t num_cqs = static_cast<size_t>(num_rc_eps_per_pe) * n_pes * 2;
    size_t num_cqe = ibgda_round_up_pow2_or_0(ibgda_qp_depth * 2);
    size_t bytes_per_cq = num_cqe * NVSHMEMI_IBGDA_CQE_SIZE;
    if (num_cqs > SIZE_MAX / bytes_per_cq) return NVSHMEMX_ERROR_INVALID_VALUE;
    auto &shared = device->cq_shared_object;
    int status = ibgda_nic_control_alloc(&shared.cq_mobject, num_cqs * bytes_per_cq,
                                         IBGDA_GPAGE_SIZE);
    if (status) return status;
    status = hggcMemset(shared.cq_mobject->aligned.gpu_ptr, 0xff,
                        shared.cq_mobject->aligned.size);
    if (status != hggcSuccess) {
        ibgda_nic_control_free(shared.cq_mobject);
        shared.cq_mobject = nullptr;
        return NVSHMEMX_ERROR_INTERNAL;
    }
    shared.cq_buf_size_per_cq = bytes_per_cq;
    return NVSHMEMX_SUCCESS;
}

static int ibgda_eic_create_qp_shared_objects(nvshmemt_ibgda_state_t *state,
                                                struct ibgda_device *device, int n_pes,
                                                int num_rc_eps_per_pe) {
    if (num_rc_eps_per_pe <= 0) return NVSHMEMX_SUCCESS;
    size_t num_eps = static_cast<size_t>(num_rc_eps_per_pe) * n_pes;
    size_t num_wqebb = ibgda_round_up_pow2_or_0(ibgda_qp_depth);
    size_t rq_size = ibgda_round_up(32 * num_wqebb, 4096);
    size_t bytes_per_qp = num_wqebb * 128 + rq_size;
    size_t ibuf_per_qp = NVSHMEMI_IBGDA_IBUF_SLOT_SIZE *
                            (ibgda_num_fetch_slots_per_rc + IBGDA_IBUF_RESERVED_SLOTS);
    if (num_eps > SIZE_MAX / bytes_per_qp || num_eps > SIZE_MAX / ibuf_per_qp)
        return NVSHMEMX_ERROR_INVALID_VALUE;
    auto &shared = device->qp_shared_object;
    int status = ibgda_create_internal_buffer(&shared.internal_buf, state, device,
                                              num_eps * ibuf_per_qp);
    if (status) {
        ibgda_eic_destroy_shared_objects(state, device);
        return status;
    }
    shared.internal_buf_size_per_qp = ibuf_per_qp;
    status = ibgda_nic_control_alloc(&shared.wq_mobject, num_eps * bytes_per_qp,
                                     IBGDA_GPAGE_SIZE);
    if (status) {
        ibgda_eic_destroy_shared_objects(state, device);
        return status;
    }
    shared.wq_buf_size_per_qp = bytes_per_qp;
    return NVSHMEMX_SUCCESS;
}

static int ibgda_eic_destroy_cq(struct ibgda_cq *cq) {
    if (!cq) return NVSHMEMX_SUCCESS;
    int status = ibgda_eic_unmap_doorbell(cq->dbr_mobject);
    if (cq->eic_cq && ftable.destroy_cq(cq->eic_cq)) {
        NVSHMEMI_ERROR_PRINT("EIC destroy_cq failed.\n");
        status = NVSHMEMX_ERROR_INTERNAL;
    }
    if (cq->eic_owns_cq_mobject) ibgda_nic_control_free(cq->cq_mobject);
    free(cq);
    return status;
}

static int ibgda_eic_create_cq(struct ibgda_cq **out, struct ibgda_device *device) {
    if (!ibgda_eic_create_cq_fn) return NVSHMEMX_ERROR_NOT_SUPPORTED;
    int status = NVSHMEMX_SUCCESS;
    auto *cq = static_cast<struct ibgda_cq *>(calloc(1, sizeof(struct ibgda_cq)));
    if (!cq) return NVSHMEMX_ERROR_OUT_OF_MEMORY;
    cq->device_type = IBGDA_EIC;
    cq->num_cqe = ibgda_round_up_pow2_or_0(ibgda_qp_depth);
    // fic2 needs two CQE slots of backing storage per advertised entry.
    size_t size = 2 * cq->num_cqe * NVSHMEMI_IBGDA_CQE_SIZE;
    auto &shared = device->cq_shared_object;
    if (shared.cq_mobject && shared.cur_cq_off >= 0 &&
        static_cast<size_t>(shared.cur_cq_off) <= shared.cq_mobject->aligned.size &&
        size <= shared.cq_mobject->aligned.size - static_cast<size_t>(shared.cur_cq_off)) {
        cq->cq_mobject = shared.cq_mobject;
        cq->cq_offset = shared.cur_cq_off;
    } else {
        status = ibgda_nic_control_alloc(&cq->cq_mobject, size, IBGDA_GPAGE_SIZE);
        if (status) goto out;
        cq->eic_owns_cq_mobject = true;
        status = hggcMemset(cq->cq_mobject->aligned.gpu_ptr, 0xff, size);
        if (status != hggcSuccess) {
            status = NVSHMEMX_ERROR_INTERNAL;
            goto out;
        }
    }
    {
        struct eic_cq_context context = {};
        context.addr = reinterpret_cast<void *>(
            reinterpret_cast<uintptr_t>(cq->cq_mobject->aligned.gpu_ptr) + cq->cq_offset);
        context.len = size;
        context.alloc_type = 4;
        cq->eic_cq = ibgda_eic_create_cq_fn(device->common_device.context, cq->num_cqe,
                                             &context, nullptr, 0);
        if (!cq->eic_cq) {
            NVSHMEMI_ERROR_PRINT("EIC create CQ failed: cqe=%u bytes=%zu errno=%d (%s)\n",
                                 cq->num_cqe, size, errno, strerror(errno));
            status = NVSHMEMX_ERROR_INTERNAL;
            goto out;
        }
        cq->cqn = context.cq_id;
        status = ibgda_eic_map_doorbell(&cq->dbr_mobject, context.cq_tail_reg, 4);
        if (status) goto out;
    }
    if (!cq->eic_owns_cq_mobject) shared.cur_cq_off += shared.cq_buf_size_per_cq;
    *out = cq;
    return NVSHMEMX_SUCCESS;
out:
    ibgda_eic_destroy_cq(cq);
    return status;
}

static int ibgda_eic_create_qp(nvshmemt_ibgda_state_t *ibgda_state,
                               struct ibgda_ep **out, struct ibgda_device *device,
                               int portid, uint32_t qp_idx) {
    int status = NVSHMEMX_SUCCESS;
    auto &shared = device->qp_shared_object;
    auto *ep = static_cast<struct ibgda_ep *>(calloc(1, sizeof(struct ibgda_ep)));
    if (!ep) return NVSHMEMX_ERROR_OUT_OF_MEMORY;
    ep->qp_type = NVSHMEMI_IBGDA_DEVICE_QP_TYPE_RC;
    ep->portid = portid;
    ep->user_index = qp_idx;
    ep->sq_cnt = ibgda_round_up_pow2_or_0(ibgda_qp_depth);
    ep->rq_cnt = ibgda_qp_depth;
    ep->rq_buf_offset = 0;
    ep->sq_buf_offset = ibgda_round_up(32 * ep->sq_cnt, 4096);

    status = ibgda_eic_create_cq(&ep->send_cq, device);
    if (status) goto out;
    status = ibgda_eic_create_cq(&ep->recv_cq, device);
    if (status) goto out;

    if (shared.internal_buf.mem_object &&
        shared.cur_internal_buf_off <= shared.internal_buf.mem_object->aligned.size &&
        shared.internal_buf_size_per_qp <=
            shared.internal_buf.mem_object->aligned.size - shared.cur_internal_buf_off) {
        ep->qp_ctrl.internal_buf = shared.internal_buf;
        ep->eic_shared_internal_buf = true;
        ep->eic_internal_buf_offset = shared.cur_internal_buf_off;
    } else {
        status = ibgda_rc_create_internal_buffer(ep, ibgda_state, device);
        if (status) goto out;
    }

    {
        size_t size = ep->sq_buf_offset + ep->sq_cnt * 128;
        if (shared.wq_mobject && shared.cur_wq_off >= 0 &&
            static_cast<size_t>(shared.cur_wq_off) <= shared.wq_mobject->aligned.size &&
            size <= shared.wq_mobject->aligned.size - static_cast<size_t>(shared.cur_wq_off)) {
            ep->qp_ctrl.wq_mobject = shared.wq_mobject;
            ep->qp_ctrl.wq_offset = shared.cur_wq_off;
        } else {
            status = ibgda_nic_control_alloc(&ep->qp_ctrl.wq_mobject, size, IBGDA_GPAGE_SIZE);
            if (status) goto out;
            ep->eic_owns_wq_mobject = true;
        }
        struct eic_qp_context context = {};
        uintptr_t wq = reinterpret_cast<uintptr_t>(ep->qp_ctrl.wq_mobject->aligned.gpu_ptr) +
                       ep->qp_ctrl.wq_offset;
        context.rq_addr = reinterpret_cast<void *>(wq);
        context.rq_len = ep->sq_buf_offset;
        context.sq_addr = reinterpret_cast<void *>(wq + ep->sq_buf_offset);
        context.sq_len = ep->sq_cnt * 128;
        context.alloc_type = EIC_ALLOC_GPU;

        struct ibv_qp_init_attr attr = {};
        attr.send_cq = ep->send_cq->eic_cq;
        attr.recv_cq = ep->recv_cq->eic_cq;
        attr.qp_type = IBV_QPT_RC;
        attr.cap.max_send_wr = ep->sq_cnt;
        attr.cap.max_recv_wr = ep->rq_cnt;
        attr.cap.max_send_sge = 1;
        attr.cap.max_recv_sge = 1;
        attr.qp_context = &context;
        ep->ib_qp = ftable.create_qp(device->common_device.pd, &attr);
        if (!ep->ib_qp) {
            NVSHMEMI_ERROR_PRINT("EIC create RC QP failed: port=%d index=%u errno=%d (%s)\n",
                                 portid, qp_idx, errno, strerror(errno));
            status = NVSHMEMX_ERROR_INTERNAL;
            goto out;
        }
        ep->qpn = ep->ib_qp->qp_num;
        status = ibgda_eic_map_doorbell(&ep->uar_mobject, context.sq_tail_reg, 4096);
        if (status) goto out;
        /* The receive tail register shares the SQ MMIO page at offset 0x40. */
        ep->qp_ctrl.dbr_offset = 0x40;
    }
    if (ep->eic_shared_internal_buf)
        shared.cur_internal_buf_off += shared.internal_buf_size_per_qp;
    if (!ep->eic_owns_wq_mobject) shared.cur_wq_off += shared.wq_buf_size_per_qp;
    *out = ep;
    return NVSHMEMX_SUCCESS;
out:
    ibgda_eic_unmap_doorbell(ep->uar_mobject);
    if (ep->ib_qp) ftable.destroy_qp(ep->ib_qp);
    if (!ep->eic_shared_internal_buf)
        ibgda_destroy_internal_buffer(&ep->qp_ctrl.internal_buf, ibgda_state);
    if (ep->eic_owns_wq_mobject) ibgda_nic_control_free(ep->qp_ctrl.wq_mobject);
    ibgda_eic_destroy_cq(ep->recv_cq);
    ibgda_eic_destroy_cq(ep->send_cq);
    free(ep);
    return status;
}

static int ibgda_eic_qp_rst2init(nvshmemt_ibgda_state_t *state, struct ibgda_ep *ep,
                                 const struct ibgda_device *device, int portid) {
    struct ibv_qp_attr attr = {};
    const int mask = IBV_QP_STATE | IBV_QP_PKEY_INDEX | IBV_QP_PORT | IBV_QP_ACCESS_FLAGS;
    const auto &port_attr = device->common_device.port_attr[portid - 1];
    const int pkey_index = state->common.options->IB_PKEY_INDEX;

    int status = ibgda_resolve_qp_pkey_index(port_attr, pkey_index, &attr.pkey_index);
    NVSHMEMI_NZ_ERROR_JMP(
        status, status, out,
        "Invalid SAILSHMEM_IB_PKEY_INDEX %d for IBGDA EIC device %s port %d (P_Key table length %hu)",
        pkey_index, device->common_device.dev->name, portid, port_attr.pkey_tbl_len);

    attr.qp_state = IBV_QPS_INIT;
    attr.port_num = portid;
    attr.qp_access_flags = IBV_ACCESS_REMOTE_WRITE | IBV_ACCESS_REMOTE_READ | IBV_ACCESS_LOCAL_WRITE;
    status = ftable.modify_qp(ep->ib_qp, &attr, mask);
    NVSHMEMT_ERRNO_NZ_ERROR_JMP(
        status, NVSHMEMX_ERROR_INTERNAL, out,
        "IBGDA EIC QP modify RESET->INIT failed: device %s port %d local_qpn %u pkey_index %hu",
        device->common_device.dev->name, portid, ep->qpn, attr.pkey_index);
    ep->portid = portid;
out:
    return status;
}

static int ibgda_eic_rc_init2rtr(nvshmemt_ibgda_state_t *state, struct ibgda_ep *ep,
                                 const struct ibgda_device *device, int portid,
                                 const struct ibgda_rc_handle *peer) {
    const auto &common = device->common_device;
    uint32_t mtu = ibgda_common_mtu_bytes(common.port_attr[portid - 1].active_mtu,
                                           peer->mtu);
    uint32_t supported_mtu = 8192;
    while (supported_mtu > mtu) supported_mtu >>= 1;
    if (supported_mtu < 1024) return NVSHMEMX_ERROR_NOT_SUPPORTED;
    struct ibv_qp_attr attr = {};
    attr.qp_state = IBV_QPS_RTR;
    attr.port_num = portid;
    attr.path_mtu = static_cast<enum ibv_mtu>(ibgda_mtu_from_bytes(supported_mtu));
    attr.dest_qp_num = peer->qpn;
    attr.rq_psn = 0;
    attr.max_dest_rd_atomic = 1;
    attr.min_rnr_timer = 12;
    attr.ah_attr.is_global = 1;
    attr.ah_attr.port_num = portid;
    attr.ah_attr.grh.dgid.global.subnet_prefix = peer->spn;
    attr.ah_attr.grh.dgid.global.interface_id = peer->iid;
    attr.ah_attr.grh.sgid_index = common.gid_info[portid - 1].local_gid_index;
    attr.ah_attr.grh.traffic_class = state->common.options->IB_TRAFFIC_CLASS;
    int mask = IBV_QP_STATE | IBV_QP_AV | IBV_QP_PATH_MTU | IBV_QP_DEST_QPN |
               IBV_QP_RQ_PSN | IBV_QP_MAX_DEST_RD_ATOMIC | IBV_QP_MIN_RNR_TIMER;
    return ftable.modify_qp(ep->ib_qp, &attr, mask) ? NVSHMEMX_ERROR_INTERNAL : NVSHMEMX_SUCCESS;
}

static int ibgda_eic_qp_rtr2rts(nvshmemt_ibgda_state_t *state, struct ibgda_ep *ep,
                                const struct ibgda_device *device) {
    auto attr = ibgda_rc_rts_attr(*state->common.options, device->common_device.device_attr);
    int status = ftable.modify_qp(ep->ib_qp, &attr, IBGDA_RC_RTS_ATTR_MASK);
    NVSHMEMT_ERRNO_NZ_ERROR_JMP(
        status, NVSHMEMX_ERROR_INTERNAL, out,
        "IBGDA EIC QP modify RTR->RTS failed: device %s port %d local_qpn %u timeout %hhu "
        "retry_cnt %hhu",
        device->common_device.dev->name, ep->portid, ep->qpn, attr.timeout, attr.retry_cnt);
out:
    return status;
}

static int ibgda_eic_create_cq_adapter(nvshmemt_ibgda_state_t *, struct ibgda_cq **out,
                                       struct ibgda_device *device, int) {
    return ibgda_eic_create_cq(out, device);
}

static int ibgda_eic_create_qp_adapter(nvshmemt_ibgda_state_t *state, struct ibgda_ep **out,
                                       struct ibgda_device *device, int portid,
                                       uint32_t qp_idx, nvshmemi_ibgda_device_qp_type_t,
                                       bool) {
    return ibgda_eic_create_qp(state, out, device, portid, qp_idx);
}

static int ibgda_eic_rc_init2rtr_adapter(nvshmemt_ibgda_state_t *state, struct ibgda_ep *ep,
                                         const struct ibgda_device *device, int portid,
                                         struct ibgda_rc_handle *peer) {
    return ibgda_eic_rc_init2rtr(state, ep, device, portid, peer);
}

static int ibgda_eic_destroy_ep(struct ibgda_ep *ep) {
    int status = ibgda_eic_unmap_doorbell(ep->uar_mobject);
    if (ep->ib_qp && ftable.destroy_qp(ep->ib_qp)) {
        NVSHMEMI_ERROR_PRINT("EIC destroy_qp failed.\n");
        status = NVSHMEMX_ERROR_INTERNAL;
    }
    if (ep->eic_owns_wq_mobject) ibgda_nic_control_free(ep->qp_ctrl.wq_mobject);
    return status;
}

static void ibgda_eic_populate_device_qp(nvshmemi_ibgda_device_qp_t *dev_qp,
                                         const struct ibgda_device *, const struct ibgda_ep *ep,
                                         int) {
    const struct ibgda_qp_control_structures *qp_ctrl = &ep->qp_ctrl;
    assert(qp_ctrl->wq_mobject->has_gpu_mapping);
    dev_qp->data_path_type = QP_DATA_PATH_EIC;
    dev_qp->tx_wq.wqe = (void *)((uintptr_t)qp_ctrl->wq_mobject->aligned.gpu_ptr +
                                    qp_ctrl->wq_offset + ep->sq_buf_offset);
    dev_qp->tx_wq.nwqes = ep->sq_cnt;
    dev_qp->tx_wq.dbrec = (__be32 *)ep->uar_mobject->aligned.gpu_ptr;
    dev_qp->tx_wq.bf = ep->uar_mobject->aligned.gpu_ptr;
    dev_qp->rx_wq.wqe = (void *)((uintptr_t)qp_ctrl->wq_mobject->aligned.gpu_ptr +
                                    qp_ctrl->wq_offset + ep->rq_buf_offset);
    dev_qp->rx_wq.nwqes = ep->rq_cnt;
    dev_qp->rx_wq.dbrec = (__be32 *)((uintptr_t)ep->uar_mobject->aligned.gpu_ptr +
                                        qp_ctrl->dbr_offset);
    dev_qp->rx_wq.bf = nullptr;
    dev_qp->ibuf.buf = reinterpret_cast<void *>(
        reinterpret_cast<uintptr_t>(ep->qp_ctrl.internal_buf.mem_object->aligned.gpu_ptr) +
        ep->eic_internal_buf_offset);
    dev_qp->ibuf.nslots = ibgda_num_fetch_slots_per_rc;
    // fic2 uses host-endian memory keys.
    dev_qp->ibuf.lkey = ep->qp_ctrl.internal_buf.mem_handle->lkey;
    dev_qp->ibuf.rkey = ep->qp_ctrl.internal_buf.mem_handle->rkey;
}

static int ibgda_eic_reg_mem_handle(nvshmemt_ibgda_state_t *state,
                                      struct ibgda_device *device,
                                      nvshmem_mem_handle_t *handle, void *buf, size_t length,
                                      bool local_only, void *alias_va_ptr) {
    int status = 0;
    const int access = IBV_ACCESS_LOCAL_WRITE | IBV_ACCESS_REMOTE_WRITE |
                       IBV_ACCESS_REMOTE_READ;
    void *reg_addr = alias_va_ptr ? alias_va_ptr : buf;
    struct ibv_mr *mr = ftable.reg_mr(device->common_device.pd, reg_addr, length, access);
    auto *mem_handle = reinterpret_cast<struct nvshmemt_ib_common_mem_handle *>(handle);

    (void)state;
    NVSHMEMI_NULL_ERROR_JMP(mr, status, NVSHMEMX_ERROR_INTERNAL, out,
                            "EIC ibv_reg_mr failed for %p (%zu bytes): %s.\n",
                            reg_addr, length, strerror(errno));

    mem_handle->buf = buf;
    mem_handle->mr = mr;
    mem_handle->lkey = mr->lkey;
    mem_handle->rkey = mr->rkey;
    mem_handle->local_only = local_only;

out:
    return status;
}

static __be32 ibgda_eic_device_key(uint32_t key) { return key; }

static void ibgda_eic_populate_device_cq(nvshmemi_ibgda_device_cq_t *out,
                                         const struct ibgda_cq *cq) {
    assert(cq->dbr_mobject->has_gpu_mapping);
    out->dbrec = (__be32 *)((uintptr_t)cq->dbr_mobject->aligned.gpu_ptr + cq->dbr_offset);
}

static int eic_get_pci_path(struct ibgda_device *device, char **pci_path, int log_level) {
    device->common_device.data_direct = false;
    return nvshmemt_ib_iface_get_pci_path(ftable.get_device_name(device->common_device.dev), pci_path, log_level);
}
#endif  // IBGDA_HAVE_FIC2DV

const ibgda_nic_ops *ibgda_get_eic_ops() {
#if IBGDA_HAVE_FIC2DV
    static const ibgda_nic_ops ops = {
        NIC_PROVIDER_EIC, ibgda_eic_ftable_init, ibgda_eic_ftable_fini,
        ibgda_eic_gpu_mem_alloc, ibgda_eic_create_cq_adapter, ibgda_eic_destroy_cq,
        ibgda_eic_create_cq_shared_objects, ibgda_eic_create_qp_shared_objects,
        ibgda_eic_create_qp_adapter, ibgda_eic_qp_rst2init,
        nullptr, ibgda_eic_rc_init2rtr_adapter, ibgda_eic_qp_rtr2rts,
        ibgda_eic_destroy_ep, ibgda_eic_reg_mem_handle, ibgda_eic_device_key,
        ibgda_eic_populate_device_qp, false, ibgda_eic_populate_device_cq,
        nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
        NVSHMEMI_IBGDA_DEVICE_EIC, true, NIC_PROVIDER_EIC_MAX_REG_MR_LENGTH,
        nullptr, nullptr, ibgda_eic_destroy_shared_objects,
        nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
        eic_get_pci_path};
    return &ops;
#else
    return nullptr;
#endif
}
