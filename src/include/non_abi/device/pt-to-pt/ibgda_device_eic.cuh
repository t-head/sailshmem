/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 * See LICENSE.txt for more license information
 */

#include <hggc_runtime.h>
#include <algorithm>
#include "eic_dev.h"

#define EIC_IBGDA_POLL_TIMEOUT_CYCLES 500000000ULL

__device__ __forceinline__ void eic_ibgda_memory_fence_cta() {
    asm volatile("ppu.fence.acq_rel.blk;":: : "memory");
}

__device__ __forceinline__ void eic_ibgda_st_na_relaxed(const int *ptr, int val) {
    asm volatile("ppu.st.relaxed.gpu.global.b32 [%0], %1;" : : "l"(ptr), "r"(val));
}

__device__ __forceinline__ void eic_ibgda_st_na_relaxed(const int4 *ptr, int4 val) {
    asm volatile("ppu.st.relaxed.gpu.global.v4.s32 [%0], {%1, %2, %3, %4};"
                 : : "l"(ptr), "r"(val.x), "r"(val.y), "r"(val.z), "r"(val.w));
}

__device__ static __forceinline__
void eic_ibgda_lock_acquire(int *lock) {
    while (atomicCAS(lock, 0, 1) == 1);

    // Prevent reordering before the lock is acquired
    eic_ibgda_memory_fence_cta();
}

__device__ static __forceinline__
void eic_ibgda_lock_release(int *lock) {
    eic_ibgda_memory_fence_cta();

    // Prevent reordering before lock is released
    eic_ibgda_st_na_relaxed(lock, 0);
}

__device__ static inline void eic_ibgda_update_dbr(nvshmemi_ibgda_device_qp_t *qp,
                                               uint32_t dbrec_head) {
    // DBREC contains the index of the next empty WQEBB.
    __be32 *dbrec_ptr = qp->tx_wq.dbrec;
    ibgda_store_release(dbrec_ptr, dbrec_head % qp->depth);
}

__device__ static inline void eic_ibgda_update_dbr_v1_3_8(nvshmemi_ibgda_device_qp_t *qp,
                                               uint32_t dbrec_head) {
    // DBREC contains the index of the next empty WQEBB.
    __be32 dbrec_val = (dbrec_head % qp->depth) << 16 | (uint64_t)qp->qpn ;
    __be32 *dbrec_ptr = (__be32 *)qp->tx_wq.dbrec;
    ibgda_store_release(dbrec_ptr, dbrec_val);
}



__device__ static __forceinline__ void*
eic_ibgda_get_wqe_ptr(nvshmemi_ibgda_device_qp_t* qp, uint16_t wqe_idx) {
    uint16_t cnt = qp->tx_wq.nwqes;
    uint16_t idx = wqe_idx & (cnt - 1);

    return reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(qp->tx_wq.wqe) + (idx << FIC2_SEND_WQE_SHIFT));
}


__device__ static __forceinline__ void
eic_ibgda_write_rdma_atomic_set_wqe(nvshmemi_ibgda_device_qp_t *qp, uint64_t laddr, __be32 lkey,
                           uint64_t raddr, __be32 rkey, uint32_t bytes, uint16_t wqe_idx,
                           void **out_wqes, uint32_t send_flags, int pe) {
    struct fic2_soe_hw_sqe sqe = {};
    struct fic2_soe_hw_sq_sge *sge = sqe.sge;
    auto *ctrl_sqe_ptr = reinterpret_cast<fic2_soe_hw_sqe*>(out_wqes[0]);
    sqe.sg_num = 1;
    sqe.se |= FIC2_HW_ENABLE_SE;

    sge[0].addr = laddr;
    sge[0].key_hi = (lkey >> 16) & 0x1;
    sge[0].key_lo = lkey & 0xffff;
    sge[0].len = bytes;
    sqe.ctrl = FIC2_SQE_FLAG_SGE;

    sqe.opcode = FIC2_SOE_WR_WRITE;

    sqe.remote_vir_addr = raddr;
	sqe.remote_mr_key = rkey;
    sqe.debug_order_id = wqe_idx;

    sqe.req_id = wqe_idx;
    sqe.dscp_sel = 0;
    sqe.local_cid = qp->qpn + CID_OFFSET; // QPN H_16
    (void)send_flags;
    (void)pe;

    uint32_t *dst = (uint32_t *)ctrl_sqe_ptr;
    uint32_t *src = (uint32_t *)&sqe;

    for (int i = 0; i < sizeof(*ctrl_sqe_ptr) / sizeof(uint32_t); ++i)
        ibgda_store_relaxed(&dst[i], src[i]);
}

__device__ static __forceinline__ void
eic_ibgda_write_rdma_write_inl_wqe(nvshmemi_ibgda_device_qp_t *qp, const void *val,
                                   uint64_t raddr, __be32 rkey, uint32_t bytes,
                                   uint16_t wqe_idx, void **out_wqes) {

    struct fic2_soe_hw_sqe sqe = {};
    auto *ctrl_sqe_ptr = reinterpret_cast<fic2_soe_hw_sqe*>(out_wqes[0]);
    sqe.se |= FIC2_HW_ENABLE_SE;

    assert(bytes <= MAX_INLINE_DATA);
    sqe.inline_len = static_cast<uint8_t>(bytes);
    sqe.ctrl = FIC2_SQE_FLAG_INLINE_DATA;
    memcpy(sqe.data, val, bytes);

    sqe.opcode = FIC2_SOE_WR_WRITE;

    sqe.remote_vir_addr = raddr;
    sqe.remote_mr_key = rkey;
    sqe.debug_order_id = wqe_idx;

    sqe.req_id = wqe_idx;
    sqe.dscp_sel = 0;
    sqe.local_cid = qp->qpn + CID_OFFSET; // QPN H_16

    uint32_t *dst = (uint32_t *)ctrl_sqe_ptr;
    uint32_t *src = (uint32_t *)&sqe;

    for (int i = 0; i < sizeof(*ctrl_sqe_ptr) / sizeof(uint32_t); ++i)
        ibgda_store_relaxed(&dst[i], src[i]);
}

__device__ static __forceinline__ void
eic_ibgda_write_rdma_write_imm_inl_wqe(
    nvshmemi_ibgda_device_qp_t *qp, const void *val, uint64_t raddr, __be32 rkey,
    uint32_t bytes, uint16_t wqe_idx, void **out_wqes, uint32_t imm) {

    struct fic2_soe_hw_sqe sqe = {};
    auto *ctrl_sqe_ptr = reinterpret_cast<fic2_soe_hw_sqe *>(out_wqes[0]);
    sqe.se |= FIC2_HW_ENABLE_SE;

    assert(bytes <= MAX_INLINE_DATA);
    sqe.inline_len = static_cast<uint8_t>(bytes);
    sqe.ctrl = FIC2_SQE_FLAG_INLINE_DATA;
    memcpy(sqe.data, val, bytes);

    sqe.opcode = FIC2_SOE_WR_WRITE_WITH_IMM;
    sqe.imm_data = imm;

    sqe.remote_vir_addr = raddr;
    sqe.remote_mr_key = rkey;
    sqe.debug_order_id = wqe_idx;

    sqe.req_id = wqe_idx;
    sqe.dscp_sel = 0;
    sqe.local_cid = qp->qpn + CID_OFFSET; // QPN H_16

    uint32_t *dst = reinterpret_cast<uint32_t *>(ctrl_sqe_ptr);
    uint32_t *src = reinterpret_cast<uint32_t *>(&sqe);

    for (int i = 0; i < sizeof(*ctrl_sqe_ptr) / sizeof(uint32_t); ++i)
        ibgda_store_relaxed(&dst[i], src[i]);
}

__device__ static __forceinline__ void
eic_ibgda_write_rdma_write_wqe(nvshmemi_ibgda_device_qp_t *qp, uint64_t laddr, __be32 lkey,
                           uint64_t raddr, __be32 rkey, uint32_t bytes, uint16_t wqe_idx,
                           void **out_wqes) {

    struct fic2_soe_hw_sqe sqe = {};
    struct fic2_soe_hw_sq_sge *sge = sqe.sge;
    auto *ctrl_sqe_ptr = reinterpret_cast<fic2_soe_hw_sqe*>(out_wqes[0]);
    sqe.sg_num = 1;
    sqe.se |= FIC2_HW_ENABLE_SE;

    sge[0].addr = laddr;
    sge[0].key_hi = (lkey >> 16) & 0x1;
    sge[0].key_lo = lkey & 0xffff;
    sge[0].len = bytes;
    sqe.ctrl = FIC2_SQE_FLAG_SGE;

    sqe.opcode = FIC2_SOE_WR_WRITE;

    sqe.remote_vir_addr = raddr;
    sqe.remote_mr_key = rkey;
    sqe.debug_order_id = wqe_idx;

    sqe.req_id = wqe_idx;
    sqe.dscp_sel = 0;
    sqe.local_cid = qp->qpn + CID_OFFSET; // QPN H_16
    uint32_t *dst = (uint32_t *)ctrl_sqe_ptr;
    uint32_t *src = (uint32_t *)&sqe;

    for (int i = 0; i < sizeof(*ctrl_sqe_ptr) / sizeof(uint32_t); ++i)
        ibgda_store_relaxed(&dst[i], src[i]);
}

__device__ static __forceinline__
void eic_ibgda_write_rdma_read_wqe(nvshmemi_ibgda_device_qp_t *qp, uint64_t laddr, __be32 lkey, uint64_t raddr,
                                __be32 rkey, uint32_t bytes, uint16_t wqe_idx, void **out_wqes) {

    struct fic2_soe_hw_sqe sqe = {};
    struct fic2_soe_hw_sq_sge *sge = sqe.sge;
    auto *ctrl_sqe_ptr = reinterpret_cast<fic2_soe_hw_sqe*>(out_wqes[0]);
    sqe.sg_num = 1;
    sqe.se |= FIC2_HW_ENABLE_SE;

    sge[0].addr = laddr;
    sge[0].key_hi = (lkey >> 16) & 0x1;
    sge[0].key_lo = lkey & 0xffff;
    sge[0].len = bytes;
    sqe.ctrl = FIC2_SQE_FLAG_SGE;

    sqe.opcode = FIC2_SOE_WR_READ;

    sqe.remote_vir_addr = raddr;
    sqe.remote_mr_key = rkey;
    sqe.debug_order_id = wqe_idx;

    sqe.req_id = wqe_idx;
    sqe.dscp_sel = 0;
    sqe.local_cid = qp->qpn + CID_OFFSET;
    uint32_t *dst = (uint32_t *)ctrl_sqe_ptr;
    uint32_t *src = (uint32_t *)&sqe;

    for (int i = 0; i < sizeof(*ctrl_sqe_ptr) / sizeof(uint32_t); ++i)
        ibgda_store_relaxed(&dst[i], src[i]);
}


__forceinline__ __device__ int eic_ibgda_get_lane_id() {
    int lane_id;
    asm("ppu.mov.s32 %0, %laneid;" : "=r"(lane_id));
    return lane_id;
}
#define MAX_MSG_SIZE 0x2000000

/* forward declaration */
template <bool need_strong_flush>
__device__ NVSHMEMI_STATIC void eic_ibgda_submit_requests(
    nvshmemi_ibgda_device_qp_t *qp, uint64_t base_wqe_idx, uint16_t num_wqes);

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void eic_ibgda_update_cq_dbr(
    nvshmemi_ibgda_device_cq_t *cq, uint32_t dbrec_head) {
    __be32 dbrec_val = (dbrec_head % (cq->depth * 2)) << 16 | cq->cqn;
    __be32 *dbrec_ptr = (__be32 *)cq->dbrec;

    ibgda_store_release(dbrec_ptr, dbrec_val);
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE bool eic_ibgda_cqe_is_single_ep(
    uint8_t opcode) {
    return opcode == FIC2_SOE_WC_SEND || opcode == FIC2_SOE_WC_SEND_WITH_IMM ||
           opcode == FIC2_SOE_WC_WRITE || opcode == FIC2_SOE_WC_WRITE_WITH_IMM;
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE uint16_t eic_ibgda_cqe_req_id(
    struct fic2_soe_hw_cqe *cqe) {
    uint8_t *raw = (uint8_t *)cqe;
    uint16_t lo = ibgda_atomic_read(raw + 4);
    uint16_t hi = ibgda_atomic_read(raw + 5);
    return lo | (hi << 8);
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE bool eic_ibgda_cqe_ready(
    nvshmemi_ibgda_device_cq_t *cq, uint64_t cqe_idx, uint32_t cq_capacity,
    struct fic2_soe_hw_cqe **out_cqe) {
    struct fic2_soe_hw_cqe *cqe =
        (struct fic2_soe_hw_cqe *)cq->cqe + (cqe_idx % cq_capacity);
    if (unlikely(ibgda_atomic_read(&cqe->own) == 255)) return false;

    uint8_t phase = (cqe_idx / cq_capacity) & 1;
    uint8_t sw_own = !phase;
    if (ibgda_atomic_read(&cqe->own) != sw_own) return false;

    if (!eic_ibgda_cqe_is_single_ep(ibgda_atomic_read(&cqe->opcode))) {
        struct fic2_soe_hw_cqe *cqe1 = cqe + 1;
        if (ibgda_atomic_read(&cqe1->own) != sw_own) return false;
    }

    *out_cqe = cqe;
    return true;
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void eic_ibgda_advance_cq_cons(
    nvshmemi_ibgda_device_cq_t *cq, uint64_t new_cons_idx) {
    atomicMax((unsigned long long int *)cq->cons_idx, (unsigned long long int)new_cons_idx);
    IBGDA_MEMBAR();
    // TODO(EIC): confirm hardware accepts concurrent monotonic CQ consumer DB writes.
    eic_ibgda_update_cq_dbr(cq, ibgda_atomic_read(cq->cons_idx));
    IBGDA_MEMBAR();
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE int eic_ibgda_drain_cq_backward_once(
    nvshmemi_ibgda_device_cq_t *cq, uint64_t target_prod_idx, bool check_target,
    uint16_t target_req_id, bool *target_found, int *error) {
    if (target_found) *target_found = false;
    if (target_prod_idx == 0) return 0;

    const uint32_t cq_capacity = cq->depth * EIC_EP_NUM;
    const uint64_t target_idx = target_prod_idx * EIC_EP_NUM;
    const uint64_t cons_idx = ibgda_atomic_read(cq->cons_idx);
    struct fic2_soe_hw_cqe *cqe64 = NULL;

    if (cons_idx >= target_idx) {
        if (target_found) *target_found = true;
        return 0;
    }

    uint64_t scan_end = target_idx > cq_capacity ? target_idx - cq_capacity : 0;
    if (scan_end < cons_idx) scan_end = cons_idx;
    scan_end = ((scan_end + EIC_EP_NUM - 1) / EIC_EP_NUM) * EIC_EP_NUM;

    bool saw_ready = false;
    uint64_t newest_ready_cons = cons_idx;
    bool found_target = false;

    uint64_t scan_idx = target_idx;
    while (scan_idx > scan_end) {
        scan_idx -= EIC_EP_NUM;

        if (!eic_ibgda_cqe_ready(cq, scan_idx, cq_capacity, &cqe64)) continue;

        uint8_t opown = ibgda_atomic_read((uint8_t *)&cqe64->raw);
        if (unlikely(opown != EIC_SOE_CQE_SUCCESS)) {
            if (error) *error = opown;
            printf(
                "[%d] EIC CQ err: req_id=%#x, status=%#x,\n"
                "   cons_idx=%#lx, prod_idx=%#lx, target_idx=%#lx, scan_idx=%#lx\n",
                nvshmemi_device_state_d.mype, eic_ibgda_cqe_req_id(cqe64), opown, cons_idx,
                ibgda_atomic_read(cq->prod_idx), target_idx, scan_idx);
            __trap();
            return -1;
        }

        if (!saw_ready) {
            newest_ready_cons = scan_idx + EIC_EP_NUM;
            saw_ready = true;
        }

        uint16_t req_id = eic_ibgda_cqe_req_id(cqe64);
        if (check_target && req_id == target_req_id) {
            found_target = true;
            break;
        }

        if (!check_target) break;
    }

    // TODO(EIC): confirm CQE slot visibility is ordered; otherwise validate contiguous ready slots.
    if (saw_ready && newest_ready_cons > cons_idx) eic_ibgda_advance_cq_cons(cq, newest_ready_cons);
    if (target_found) *target_found = found_target;
    return 0;
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE bool eic_ibgda_has_send_window(
    nvshmemi_ibgda_device_qp_t *qp, uint64_t old_prod_idx, uint64_t need_wqes) {
    nvshmemi_ibgda_device_cq_t *cq = qp->tx_wq.cq;
    uint64_t completed_wqes = ibgda_atomic_read(cq->cons_idx) / EIC_EP_NUM;
    uint64_t sq_capacity = qp->tx_wq.nwqes;
    uint64_t cq_capacity = cq->depth;
    uint64_t capacity = sq_capacity < cq_capacity ? sq_capacity : cq_capacity;
    uint64_t outstanding = old_prod_idx > completed_wqes ? old_prod_idx - completed_wqes : 0;
    uint64_t limit = capacity > 1 ? capacity - 1 : capacity;

    return need_wqes <= limit && outstanding <= limit - need_wqes;
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void eic_ibgda_wait_for_send_window(
    nvshmemi_ibgda_device_qp_t *qp, uint64_t old_prod_idx, uint64_t need_wqes) {
    nvshmemi_ibgda_device_cq_t *cq = qp->tx_wq.cq;
    int err = 0;

    if (eic_ibgda_has_send_window(qp, old_prod_idx, need_wqes)) return;

    eic_ibgda_drain_cq_backward_once(cq, old_prod_idx, false, 0, NULL, &err);
    if (eic_ibgda_has_send_window(qp, old_prod_idx, need_wqes)) return;

    uint64_t start = clock64();
    while (!eic_ibgda_has_send_window(qp, old_prod_idx, need_wqes)) {
        if (clock64() - start > EIC_IBGDA_POLL_TIMEOUT_CYCLES) {
            uint64_t cons_idx = ibgda_atomic_read(cq->cons_idx);
            uint64_t completed_wqes = cons_idx / EIC_EP_NUM;
            uint64_t cq_prod = ibgda_atomic_read(cq->prod_idx);

            nvshmemi_timeout_t *timeout_d = nvshmemi_device_state_d.timeout;
            if (timeout_d) {
                timeout_d->caller = NVSHMEMI_CALL_SITE_BARRIER_THREADBLOCK;
                timeout_d->signal_addr = ((uint64_t)cq->qpn << 32) | (uint64_t)cq->cqn;
                timeout_d->signal_val_found =
                    ((old_prod_idx & 0xffffffffULL) << 32) | (completed_wqes & 0xffffffffULL);
                timeout_d->signal_val_expected =
                    ((need_wqes & 0xffffffffULL) << 32) | (cq_prod & 0xffffffffULL);
                *((volatile uint64_t *)(&timeout_d->signal)) = 1;
            }

            printf("[%d] EIC send window timeout: qpn=%u cqn=%u old_prod=%#lx need=%#lx "
                   "cons=%#lx cq_prod=%#lx depth=%u nwqes=%u\n",
                   nvshmemi_device_state_d.mype, cq->qpn, cq->cqn, old_prod_idx, need_wqes,
                   cons_idx, cq_prod, cq->depth, qp->tx_wq.nwqes);
            __trap();
        }

        eic_ibgda_drain_cq_backward_once(cq, old_prod_idx, false, 0, NULL, &err);
    }
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE int eic_ibgda_poll_cq(
    nvshmemi_ibgda_device_cq_t *cq, uint64_t idx, int *error) {
    int status = 0;

    if (idx == 0) return status;
    uint64_t target_idx = idx * EIC_EP_NUM;
    uint16_t target_req_id = (uint16_t)(idx - 1);

    uint64_t _poll_t0 = clock64();
    uint64_t _poll_spins = 0;
    bool target_found = false;
    while (!target_found) {
        _poll_spins++;
        if (clock64() - _poll_t0 > EIC_IBGDA_POLL_TIMEOUT_CYCLES) {
            uint64_t new_cons_idx = ibgda_atomic_read(cq->cons_idx);
            uint64_t cq_prod = ibgda_atomic_read(cq->prod_idx);

            nvshmemi_timeout_t *timeout_d = nvshmemi_device_state_d.timeout;
            if (timeout_d) {
                timeout_d->caller = NVSHMEMI_CALL_SITE_BARRIER_THREADBLOCK;
                timeout_d->signal_addr = ((uint64_t)cq->qpn << 32) | (uint64_t)cq->cqn;
                timeout_d->signal_val_found =
                    ((new_cons_idx & 0xffffffffULL) << 32) | (cq_prod & 0xffffffffULL);
                timeout_d->signal_val_expected =
                    ((target_idx & 0xffffffffULL) << 32) | target_req_id;
                *((volatile uint64_t *)(&timeout_d->signal)) = 1;
            }

            __trap();
        }

        status =
            eic_ibgda_drain_cq_backward_once(cq, idx, true, target_req_id, &target_found, error);
        if (status != 0) break;
    }

    return status;
}

__device__ static __forceinline__ void
eic_ibgda_put_nbi_warp(uint64_t req_rptr, uint64_t req_lptr, size_t bytes, int dst_pe, int qp_id, int lane_id, int message_idx) {
    // Get lkey and rkey, store them into lanes
    uint32_t num_wqes = 0;
    __be32 my_lkey = 0;
    uint64_t my_laddr = 0;
    __be32 my_rkey = 0;
    uint64_t my_raddr = 0;
    uint64_t my_chunk_size = 0;

    // Decide how many messages (theoretically 3 for maximum)
    auto remaining_bytes = bytes;
    size_t max_msg_size = MAX_MSG_SIZE;

    // Process QP first
    bool out_shared_among_ctas;
    auto qp = ibgda_get_rc(dst_pe, &out_shared_among_ctas);

    // Get lkey and rkey
    {
        size_t lchunk_size, rchunk_size;
        bool is_data_buf_in_sysmem;
        ibgda_get_lkey(req_lptr, &my_lkey, &lchunk_size, &is_data_buf_in_sysmem, qp->dev_idx);
        ibgda_get_raddr_rkey(req_rptr, dst_pe, dst_pe, &my_raddr, &my_rkey, &rchunk_size, qp->dev_idx);
        my_laddr = req_lptr;
    }

    while (remaining_bytes > 0) {

        if (lane_id == num_wqes)
            my_chunk_size = min(remaining_bytes, max_msg_size);

        // Move one more message
        auto chunk_size = __shfl_sync(0xffffffff, my_chunk_size, static_cast<int>(num_wqes));
        remaining_bytes -= chunk_size;
        req_lptr += chunk_size;
        req_rptr += chunk_size;
        ++ num_wqes;
    }
    EP_DEVICE_ASSERT(num_wqes <= 32);

    uint64_t base_wqe_idx = 0;
    if (lane_id == 0)
        base_wqe_idx = ibgda_reserve_wqe_slots(qp, num_wqes, out_shared_among_ctas);
    base_wqe_idx = __shfl_sync(0xffffffff, base_wqe_idx, 0);
    if (lane_id < num_wqes) {
        auto wqe_ptr = eic_ibgda_get_wqe_ptr(qp, base_wqe_idx + lane_id);
        eic_ibgda_write_rdma_write_wqe(qp, my_laddr, my_lkey, my_raddr, my_rkey, my_chunk_size, // 2G
            base_wqe_idx + lane_id, &wqe_ptr);//base_wqe_idx, &wqe_ptr);
    }
    __syncwarp();

    // Submit
    if (lane_id == 0)
        eic_ibgda_submit_requests<true>(qp, base_wqe_idx, num_wqes);
    __syncwarp();
}

template <bool need_strong_flush>
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void eic_ibgda_post_send(
    nvshmemi_ibgda_device_qp_t *qp, uint64_t new_prod_idx) {
    nvshmemi_ibgda_device_qp_management_t *mvars = &qp->mvars;
    uint64_t old_prod_idx;

    // Reclaim CQ space before advancing the posted producer index and ringing the DB.
    ibgda_lock_acquire<NVSHMEMI_THREADGROUP_THREAD>(&mvars->post_send_lock);

    old_prod_idx = ibgda_atomic_read(&mvars->tx_wq.prod_idx);
    if (likely(new_prod_idx > old_prod_idx))
        eic_ibgda_wait_for_send_window(qp, old_prod_idx, new_prod_idx - old_prod_idx);

    if (need_strong_flush)
        old_prod_idx = atomicMax((unsigned long long int *)&mvars->tx_wq.prod_idx,
                                 (unsigned long long int)new_prod_idx);
    else
        old_prod_idx = atomicMax_block((unsigned long long int *)&mvars->tx_wq.prod_idx,
                                       (unsigned long long int)new_prod_idx);

    if (likely(new_prod_idx > old_prod_idx)) {
        IBGDA_MEMBAR();
        eic_ibgda_update_dbr_v1_3_8(qp, new_prod_idx);
        IBGDA_MEMBAR();
    }

    ibgda_lock_release<NVSHMEMI_THREADGROUP_THREAD>(&mvars->post_send_lock);
}

// If `qp` is shared among CTAs, need_strong_flush must be set to true because
// we must push prior writes from this CTA to L2 before coalescing DB.
template <bool need_strong_flush>
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void eic_ibgda_submit_requests(
    nvshmemi_ibgda_device_qp_t *qp, uint64_t base_wqe_idx, uint16_t num_wqes) {
    CONSTANT_ADDRESS_SPACE nvshmemi_ibgda_device_state_t *state = ibgda_get_state();
    nvshmemi_ibgda_device_qp_management_t *mvars = &qp->mvars;
    uint64_t mask = ~((uint64_t)(state->num_requests_in_batch - 1));

    uint64_t new_wqe_idx = base_wqe_idx + num_wqes;

    unsigned long long int *ready_idx =
        (unsigned long long int *)(state->use_async_postsend ? qp->tx_wq.prod_idx
                                                             : &mvars->tx_wq.ready_head);

    // WQE writes must be finished first.
    if (need_strong_flush)
        // membar from a different CTA does not push prior writes of this CTA.
        // We must push them out first because a different CTA might post-send for us.
        IBGDA_MEMBAR_NO_OPTIMIZATION();
    else
        // It is ok for those wqes to not be visible to the GPU scope yet.
        // ibgda_post_send will take care of that (if we choose to call it).
        IBGDA_MFENCE();

    // Wait for prior WQE slots to be filled first.
    // They might not be post-sent yet.
    if (need_strong_flush)
        while (atomicCAS(ready_idx, (unsigned long long int)base_wqe_idx,
                         (unsigned long long int)new_wqe_idx) != base_wqe_idx)
            ;  // wait here
    else
        while (atomicCAS_block(ready_idx, (unsigned long long int)base_wqe_idx,
                               (unsigned long long int)new_wqe_idx) != base_wqe_idx)
            ;  // wait here

    IBGDA_MFENCE();

    if (!state->use_async_postsend) {
        bool do_post_send =
            (new_wqe_idx ==
             ibgda_atomic_read(&mvars->tx_wq.resv_head))  // No concurrent submissions
            || ((base_wqe_idx & mask) !=
                (new_wqe_idx & mask))  // Num of not-yet-posted wqes is beyond the threshold.
            || (num_wqes >= state->num_requests_in_batch);  // The number of wqes in this submission
                                                            // reaches the threshold.

        if (do_post_send) eic_ibgda_post_send<need_strong_flush>(qp, new_wqe_idx);
    }
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE uint64_t
eic_ibgda_quiet(nvshmemi_ibgda_device_qp_t *qp) {
    CONSTANT_ADDRESS_SPACE nvshmemi_ibgda_device_state_t *state = ibgda_get_state();
    uint64_t prod_idx = state->use_async_postsend ? ibgda_atomic_read(qp->tx_wq.prod_idx)
                                                  : ibgda_atomic_read(&qp->mvars.tx_wq.ready_head);
    if (!state->use_async_postsend) eic_ibgda_post_send<true>(qp, prod_idx);
    nvshmemi_ibgda_device_cq_t cq = *qp->tx_wq.cq;

    int err = 0;
    int status = eic_ibgda_poll_cq(&cq, prod_idx, &err);
    // TODO: Integrate the error handler with the core NVSHMEM
#ifdef NVSHMEM_IBGDA_DEBUG
    if (status) {
        printf("eic_ibgda_poll_cq failed with error=%d.\n", err);
    }
#endif
    assert(likely(status == 0));
    return prod_idx;
}

template <nvshmemi_op_t channel_op, bool nbi, bool support_half_av_seg>
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE
void eic_ibgda_rma_thread(uint64_t rptr, uint64_t lptr, size_t remaining_size, int dst_pe,
                          int proxy_pe, nvshmemx_qp_handle_t qp_index) {
    CONSTANT_ADDRESS_SPACE nvshmemi_ibgda_device_state_t *state = ibgda_get_state();
    unsigned int amask = __activemask();
    bool can_coalesce_warp = ibgda_can_coalesce_warp_pe(amask, proxy_pe);
    int my_tid;
    int tg_size;

    const bool need_cst = (channel_op == NVSHMEMI_OP_GET) && !state->may_skip_cst;
    const bool need_immediate_cst = !nbi && need_cst;

    int is_qp_shared_among_ctas;
    nvshmemi_ibgda_device_qp_t *qp;

    if (can_coalesce_warp) {
        my_tid = nvshmemi_thread_id_in_threadgroup<NVSHMEMI_THREADGROUP_WARP>();
        tg_size = nvshmemi_threadgroup_size<NVSHMEMI_THREADGROUP_WARP>();
        if (my_tid == 0) {
            // Using the ibgda_get_qp interface causes a performance degradation.
            qp = ibgda_get_qp(proxy_pe, (bool *)&is_qp_shared_among_ctas, qp_index);
        }
        qp = (nvshmemi_ibgda_device_qp_t *)__shfl_sync(IBGDA_FULL_WARP, (uintptr_t)qp, 0);
        is_qp_shared_among_ctas = __shfl_sync(IBGDA_FULL_WARP, is_qp_shared_among_ctas, 0);
    } else {
        //Using the ibgda_get_qp interface causes a performance degradation.
        qp = ibgda_get_qp(proxy_pe, (bool *)&is_qp_shared_among_ctas, qp_index);
        my_tid = nvshmemi_thread_id_in_threadgroup<NVSHMEMI_THREADGROUP_THREAD>();
        tg_size = nvshmemi_threadgroup_size<NVSHMEMI_THREADGROUP_THREAD>();
    }

    const bool need_additional_wqe =
        need_immediate_cst ||
        ((qp->qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_DCI) && !support_half_av_seg);
    int num_wqes_per_cmd = 1;

    bool did_quiet = false;

    if (unlikely(remaining_size == 0)) return;

    while (remaining_size > 0) {
        amask = __activemask();

        bool is_data_buf_in_sysmem = false;

        __be32 lkey = 0;
        size_t lchunk_size = remaining_size;
        if constexpr (channel_op != NVSHMEMI_OP_P) {
            ibgda_get_lkey(lptr, &lkey, &lchunk_size, &is_data_buf_in_sysmem,
                           qp->dev_idx);
        }

        __be32 rkey;
        uint64_t raddr;
        size_t rchunk_size;
        ibgda_get_raddr_rkey(rptr, dst_pe, proxy_pe, &raddr, &rkey, &rchunk_size, qp->dev_idx);

        size_t transfer_size = ibgda_cal_transfer_size(remaining_size, lchunk_size, rchunk_size);

        can_coalesce_warp = ibgda_can_coalesce_warp(amask, qp);
        if (can_coalesce_warp) {
            my_tid = nvshmemi_thread_id_in_threadgroup<NVSHMEMI_THREADGROUP_WARP>();
            tg_size = nvshmemi_threadgroup_size<NVSHMEMI_THREADGROUP_WARP>();
        } else {
            my_tid = nvshmemi_thread_id_in_threadgroup<NVSHMEMI_THREADGROUP_THREAD>();
            tg_size = nvshmemi_threadgroup_size<NVSHMEMI_THREADGROUP_THREAD>();
        }

        int num_wqes = num_wqes_per_cmd * tg_size ;//(need_additional_wqe ? 1 : 0);

        uint64_t base_wqe_idx;

        if (my_tid == 0) {

            base_wqe_idx = ibgda_reserve_wqe_slots(qp, num_wqes, is_qp_shared_among_ctas);
        }

        if (can_coalesce_warp) {
            base_wqe_idx = __shfl_sync(amask, base_wqe_idx, 0);
        }

        uint64_t my_wqe_idx = base_wqe_idx + (my_tid * num_wqes_per_cmd);

        void *wqe_ptrs[2];
        wqe_ptrs[0] = eic_ibgda_get_wqe_ptr(qp, my_wqe_idx);
        wqe_ptrs[1] = eic_ibgda_get_wqe_ptr(qp, my_wqe_idx + 1);

        switch (channel_op) {
            case NVSHMEMI_OP_PUT: //<support_half_av_seg>
                IBGDA_MFENCE();
                eic_ibgda_write_rdma_write_wqe(qp, lptr, lkey, raddr, rkey, transfer_size,
                                               my_wqe_idx, wqe_ptrs);
                break;
            case NVSHMEMI_OP_GET:
                eic_ibgda_write_rdma_read_wqe(qp, lptr, lkey, raddr, rkey, transfer_size,
                                              my_wqe_idx, wqe_ptrs);
                break;
            case NVSHMEMI_OP_P:
                eic_ibgda_write_rdma_write_inl_wqe(
                    qp, reinterpret_cast<const void *>(lptr), raddr, rkey,
                    static_cast<uint32_t>(transfer_size), my_wqe_idx, wqe_ptrs);
                break;
            default:
#ifdef NVSHMEM_IBGDA_DEBUG
                printf("Unsupported channel_op.\n");
#endif
                assert(0);
        }

        if (can_coalesce_warp) {
            nvshmemi_warp_sync();
        }

        if (my_tid == tg_size - 1) {
            if (need_immediate_cst) {
#ifdef NVSHMEM_IBGDA_DEBUG
                printf("need_immediate_cst is true, but do nothing\n");
#endif
            } else {
                if (need_additional_wqe) {
#ifdef NVSHMEM_IBGDA_DEBUG
                    printf("need_additional_wqe is true, but do nothing\n");
#endif
                }

                if (need_cst) {
                    // For nbi, we will do CST in QUIET.
                    // GET index must be visible before the new cons index.
                    ibgda_update_get_head(qp, base_wqe_idx + num_wqes);
                }
            }

            // Require membar.sys to push data buffer to the point of consistency.
            if (channel_op == NVSHMEMI_OP_PUT && is_data_buf_in_sysmem) __threadfence_system();

            if (is_qp_shared_among_ctas)
                eic_ibgda_submit_requests<true>(qp, base_wqe_idx, num_wqes);
            else
                eic_ibgda_submit_requests<false>(qp, base_wqe_idx, num_wqes);
        }

        remaining_size -= transfer_size;

        rptr += transfer_size;
        lptr += transfer_size;

        if (can_coalesce_warp) {
            if (!nbi) {
                bool do_coalesce_quiet = __all_sync(amask, remaining_size == 0);
                if (do_coalesce_quiet && my_tid == tg_size - 1) {
                    // CST, if required, has already been enqueued. We simply need to
                    // do ibgda_quiet here.
                    eic_ibgda_quiet(qp);
                }
                did_quiet |= do_coalesce_quiet;
            }
            nvshmemi_warp_sync();
        }
    }

    if (!nbi && !did_quiet) {
        // CST, if required, has already been enqueued. We simply need to
        // do ibgda_quiet here.
        eic_ibgda_quiet(qp);
    }
}

template <threadgroup_t SCOPE, nvshmemi_op_t channel_op, bool nbi, bool support_half_av_seg>
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void eic_ibgda_issue_rma(
    uint64_t req_rptr, uint64_t req_lptr, size_t bytes, int dst_pe, int proxy_pe,
    nvshmemx_qp_handle_t qp_index) {
    assert(SCOPE == NVSHMEMI_THREADGROUP_WARP || SCOPE == NVSHMEMI_THREADGROUP_BLOCK);

    // Use only warp 0
    int my_tid = nvshmemi_thread_id_in_threadgroup<SCOPE>();
    int tg_size = nvshmemi_threadgroup_size<NVSHMEMI_THREADGROUP_WARP>();
    CONSTANT_ADDRESS_SPACE nvshmemi_ibgda_device_state_t *state = ibgda_get_state();

    const bool need_cst = (channel_op == NVSHMEMI_OP_GET) && !state->may_skip_cst;
    const bool need_immediate_cst = !nbi && need_cst;
    bool need_additional_wqe;

    int is_qp_shared_among_ctas = 0;
    nvshmemi_ibgda_device_qp_t *qp;

    int num_wqes;
    int num_wqes_per_cmd;

    uint64_t base_wqe_idx;
    uint64_t my_wqe_idx;

    void *wqe_ptrs[2];

    size_t remaining_size = bytes;

    size_t transfer_size;
    size_t my_transfer_size = 0;

    uint64_t rptr = req_rptr;
    uint64_t lptr = req_lptr;

    __be32 lkey;
    __be32 my_lkey = 0;
    uint64_t my_laddr;
    size_t lchunk_size;

    __be32 rkey;
    __be32 my_rkey = 0;
    uint64_t raddr;
    uint64_t my_raddr;
    size_t rchunk_size;

    int chunk_idx = 0;

    bool is_data_buf_in_sysmem;

    if (unlikely(remaining_size == 0)) return;

    // Only warp 0 issues requests.
    if (my_tid >= tg_size) {
        return;
    }
    my_tid = nvshmemi_thread_id_in_threadgroup<NVSHMEMI_THREADGROUP_WARP>();

    if (my_tid == 0) {
        qp = ibgda_get_qp(proxy_pe, (bool *)&is_qp_shared_among_ctas, qp_index);
    }
    qp = (nvshmemi_ibgda_device_qp_t *)__shfl_sync(IBGDA_FULL_WARP, (uintptr_t)qp, 0);
    is_qp_shared_among_ctas = __shfl_sync(IBGDA_FULL_WARP, is_qp_shared_among_ctas, 0);

    need_additional_wqe =
        need_immediate_cst ||
        ((qp->qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_DCI) && !support_half_av_seg);

    num_wqes_per_cmd = 1;

    // Calculate how many chunks we need to send.
    while (remaining_size > 0) {
        ibgda_get_lkey(lptr, &lkey, &lchunk_size, &is_data_buf_in_sysmem, qp->dev_idx);
        ibgda_get_raddr_rkey(rptr, dst_pe, proxy_pe, &raddr, &rkey, &rchunk_size, qp->dev_idx);
        transfer_size = ibgda_cal_transfer_size(remaining_size, lchunk_size, rchunk_size);
        if (my_tid == chunk_idx) {
            my_lkey = lkey;
            my_laddr = lptr;
            my_rkey = rkey;
            my_raddr = raddr;
            my_transfer_size = transfer_size;
        }

        remaining_size -= transfer_size;
        rptr += transfer_size;
        lptr += transfer_size;

        ++chunk_idx;
    }

    // Too many chunks. Use ibgda_rma_thread to handle it instead.
    if (unlikely(chunk_idx > tg_size)) {
        if (my_tid == 0) {
            eic_ibgda_rma_thread<channel_op, nbi, support_half_av_seg>(req_rptr, req_lptr, bytes,
                                                                      dst_pe, proxy_pe, qp_index);
        }
        return;
    }

    num_wqes = num_wqes_per_cmd * chunk_idx;

    if (my_tid == 0) {
        base_wqe_idx = ibgda_reserve_wqe_slots(qp, num_wqes, is_qp_shared_among_ctas);
    }

    base_wqe_idx = __shfl_sync(IBGDA_FULL_WARP, base_wqe_idx, 0);
    my_wqe_idx = base_wqe_idx + (my_tid * num_wqes_per_cmd);

    if (my_tid < chunk_idx) {
        wqe_ptrs[0] = eic_ibgda_get_wqe_ptr(qp, my_wqe_idx);
        wqe_ptrs[1] = eic_ibgda_get_wqe_ptr(qp, my_wqe_idx + 1);

        switch (channel_op) {
            case NVSHMEMI_OP_PUT:
                IBGDA_MFENCE();
                eic_ibgda_write_rdma_write_wqe(qp, my_laddr, my_lkey, my_raddr, my_rkey,
                                               my_transfer_size, my_wqe_idx, wqe_ptrs);
                break;
            case NVSHMEMI_OP_GET:
                eic_ibgda_write_rdma_read_wqe(qp, my_laddr, my_lkey, my_raddr, my_rkey,
                                              my_transfer_size, my_wqe_idx, wqe_ptrs);
                break;
            default:
#ifdef NVSHMEM_IBGDA_DEBUG
                printf("Unsupported channel_op.\n");
#endif
                assert(0);
        }
    }

    nvshmemi_warp_sync();

    if (my_tid == chunk_idx - 1) {
        if (need_immediate_cst) {
#ifdef NVSHMEM_IBGDA_DEBUG
            printf("need_immediate_cst is true, but do nothing\n");
#endif
        } else {
            if (need_additional_wqe) {
#ifdef NVSHMEM_IBGDA_DEBUG
                printf("need_additional_wqe is true, but do nothing\n");
#endif
            }

            if (need_cst) {
                // For nbi, we will do CST in QUIET.
                // GET index must be visible before the new cons index.
                // ibgda_submit_requests has fence, which guarantees the ordering.
                ibgda_update_get_head(qp, base_wqe_idx + num_wqes);
            }
        }

        // Require membar.sys to push data buffer to the point of consistency.
        if (channel_op == NVSHMEMI_OP_PUT && is_data_buf_in_sysmem) __threadfence_system();

        if (is_qp_shared_among_ctas)
            eic_ibgda_submit_requests<true>(qp, base_wqe_idx, num_wqes);
        else
            eic_ibgda_submit_requests<false>(qp, base_wqe_idx, num_wqes);

        if (!nbi) {
            // CST, if required, has already been enqueued. We simply need to
            // do ibgda_quiet here.
            eic_ibgda_quiet(qp);
        }
    }
}

template <threadgroup_t SCOPE, nvshmemi_op_t channel_op, bool nbi, bool support_half_av_seg>
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void eic_ibgda_rma(
    uint64_t req_rptr, uint64_t req_lptr, size_t bytes, int dst_pe, int proxy_pe,
    nvshmemx_qp_handle_t qp_index) {
    eic_ibgda_issue_rma<SCOPE, channel_op, nbi, support_half_av_seg>(
        req_rptr, req_lptr, bytes, dst_pe, proxy_pe, qp_index);
    nvshmemi_threadgroup_sync<SCOPE>();
}

__device__ static __forceinline__
void eic_ibgda_write_amo_wqe_common(nvshmemi_ibgda_device_qp_t *qp, struct fic2_soe_hw_sqe *sqe,
                                 uint64_t laddr, __be32 lkey, uint64_t raddr, __be32 rkey, uint64_t idx)
{
    sqe->inline_len = MAX_INLINE_DATA;
    sqe->ctrl = FIC2_SQE_FLAG_INLINE_DATA;
    sqe->atomic.inline_mode.resp.len = 8;
    sqe->atomic.inline_mode.resp.addr = laddr;
    sqe->atomic.inline_mode.resp.key_hi = (lkey >> 16) & 0x1;
    sqe->atomic.inline_mode.resp.key_lo = lkey & 0xffff;
    sqe->remote_vir_addr = raddr;
    sqe->remote_mr_key = rkey;
    sqe->req_id = idx;
    sqe->debug_order_id = idx;
    sqe->local_cid = qp->qpn + CID_OFFSET;
    sqe->se |= FIC2_HW_ENABLE_SE;
}

#define CHECK_AMO_SIZE() do {                               \
    if (sizeof(T) != 8) {                                   \
        printf("Unsupported AMO size: %zu\n", sizeof(T));   \
        __trap();                                       \
    }                                                       \
} while(0)                                                  \

template <typename T, bool support_half_av_seg>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE T eic_ibgda_amo_impl(void *rptr, const T value, const T compare, int pe,
                                                                    nvshmemi_amo_t op,
                                                                    nvshmemx_qp_handle_t qp_index) {
    unsigned int amask = __activemask();
    int my_tid;
    int tg_size;

    CONSTANT_ADDRESS_SPACE nvshmemi_ibgda_device_state_t *state = ibgda_get_state();
    const bool need_cst = !state->may_skip_cst;

    T ret;

    int is_qp_shared_among_ctas;
    nvshmemi_ibgda_device_qp_t *qp;
    nvshmemi_ibgda_device_dct_t *dct;

    __be32 rkey;
    uint64_t raddr;
    size_t rchunk_size;

    bool can_coalesce_warp = ibgda_can_coalesce_warp_pe(amask, pe);

    if (can_coalesce_warp) {
        my_tid = nvshmemi_thread_id_in_threadgroup<NVSHMEMI_THREADGROUP_WARP>();
        tg_size = nvshmemi_threadgroup_size<NVSHMEMI_THREADGROUP_WARP>();
        if (my_tid == 0) {
            qp = ibgda_get_qp(pe, (bool *)&is_qp_shared_among_ctas, qp_index);
        }
        qp = (nvshmemi_ibgda_device_qp_t *)__shfl_sync(IBGDA_FULL_WARP, (uintptr_t)qp, 0);
        is_qp_shared_among_ctas = __shfl_sync(IBGDA_FULL_WARP, is_qp_shared_among_ctas, 0);
    } else {
        my_tid = nvshmemi_thread_id_in_threadgroup<NVSHMEMI_THREADGROUP_THREAD>();
        tg_size = nvshmemi_threadgroup_size<NVSHMEMI_THREADGROUP_THREAD>();
        qp = ibgda_get_qp(pe, (bool *)&is_qp_shared_among_ctas, qp_index);
    }
    ibgda_get_raddr_rkey((uint64_t)rptr, pe, pe, &raddr, &rkey, &rchunk_size, qp->dev_idx);

    uint64_t base_wqe_idx;
    uint64_t base_ibuf_idx;

    if (my_tid == 0) {
        base_ibuf_idx = ibgda_reserve_ibuf_slots(qp, tg_size);
        base_wqe_idx =
            ibgda_reserve_wqe_slots(qp, tg_size, is_qp_shared_among_ctas);
    }

    if (can_coalesce_warp) {
        base_wqe_idx = __shfl_sync(amask, base_wqe_idx, 0);
        base_ibuf_idx = __shfl_sync(amask, base_ibuf_idx, 0);
    }

    uint64_t my_wqe_idx = base_wqe_idx + my_tid;
    uint64_t my_ibuf_idx = base_ibuf_idx + my_tid;

    uint64_t laddr = ibgda_get_ibuf_addr(qp, my_ibuf_idx);
    __be32 lkey = qp->ibuf.lkey;

    void *wqe_ptrs;
    wqe_ptrs = eic_ibgda_get_wqe_ptr(qp, my_wqe_idx);

    struct fic2_soe_hw_sqe sqe = {};
    auto *ctrl_sqe_ptr = reinterpret_cast<fic2_soe_hw_sqe *>(wqe_ptrs);

    switch (op) {
    case NVSHMEMI_AMO_ADD:
    case NVSHMEMI_AMO_SIGNAL_ADD:
        CHECK_AMO_SIZE();
        sqe.opcode = FIC2_SOE_WR_NOFETCH_ADD;
        sqe.atomic.inline_mode.data.atomic_8B.swap_and = value;
        eic_ibgda_write_amo_wqe_common(qp, &sqe, laddr, lkey, raddr, rkey, my_wqe_idx);
        break;
    case NVSHMEMI_AMO_INC:
        CHECK_AMO_SIZE();
        sqe.opcode = FIC2_SOE_WR_NOFETCH_ADD;
        sqe.atomic.inline_mode.data.atomic_8B.swap_and = 1;
        eic_ibgda_write_amo_wqe_common(qp, &sqe, laddr, lkey, raddr, rkey, my_wqe_idx);
        break;
    case NVSHMEMI_AMO_FETCH_ADD:
        CHECK_AMO_SIZE();
        sqe.opcode = FIC2_SOE_WR_FETCH_ADD;
        sqe.atomic.inline_mode.data.atomic_8B.swap_and = value;
        eic_ibgda_write_amo_wqe_common(qp, &sqe, laddr, lkey, raddr, rkey, my_wqe_idx);
        break;
    case NVSHMEMI_AMO_FETCH:
        CHECK_AMO_SIZE();
        sqe.opcode = FIC2_SOE_WR_FETCH_ADD;
        sqe.atomic.inline_mode.data.atomic_8B.swap_and = 0;
        eic_ibgda_write_amo_wqe_common(qp, &sqe, laddr, lkey, raddr, rkey, my_wqe_idx);
        break;
    case NVSHMEMI_AMO_FETCH_INC:
        CHECK_AMO_SIZE();
        sqe.opcode = FIC2_SOE_WR_FETCH_ADD;
        sqe.atomic.inline_mode.data.atomic_8B.swap_and = 1;
        eic_ibgda_write_amo_wqe_common(qp, &sqe, laddr, lkey, raddr, rkey, my_wqe_idx);
        break;
    case NVSHMEMI_AMO_COMPARE_SWAP:
        CHECK_AMO_SIZE();
        sqe.opcode = FIC2_SOE_WR_COMP_AND_SWAP;
        sqe.atomic.inline_mode.data.atomic_8B.swap_and = value;
        sqe.atomic.inline_mode.data.atomic_8B.comp = compare;
        eic_ibgda_write_amo_wqe_common(qp, &sqe, laddr, lkey, raddr, rkey, my_wqe_idx);
        break;
    case NVSHMEMI_AMO_SWAP:
        printf("NVSHMEMI_AMO_SWAP is not supported on EIC IBGDA\n");
        __trap();
        break;
    case NVSHMEMI_AMO_SIGNAL:
    case NVSHMEMI_AMO_SIGNAL_SET:
    case NVSHMEMI_AMO_SET:
        sqe.sg_num = 1;
        sqe.se |= FIC2_HW_ENABLE_SE;
        *(T *)sqe.data = value;
        sqe.inline_len = sizeof(T);
        sqe.ctrl = FIC2_SQE_FLAG_INLINE_DATA;
        sqe.opcode = FIC2_SOE_WR_WRITE;
        sqe.remote_vir_addr = raddr;
        sqe.remote_mr_key = rkey;
        sqe.debug_order_id = my_wqe_idx;
        sqe.req_id = my_wqe_idx;
        sqe.dscp_sel = 0;
        sqe.local_cid = qp->qpn + CID_OFFSET;
        break;
    default:
        printf("Unsupported AMO OP: %d\n", op);
        __trap();
    }

    eic_ibgda_st_na_relaxed(reinterpret_cast<int4*>(ctrl_sqe_ptr), *reinterpret_cast<const int4*>(&sqe));
    eic_ibgda_st_na_relaxed(reinterpret_cast<int4*>(ctrl_sqe_ptr) + 1, *(reinterpret_cast<const int4*>(&sqe) + 1));
    eic_ibgda_st_na_relaxed(reinterpret_cast<int4*>(ctrl_sqe_ptr) + 2, *(reinterpret_cast<const int4*>(&sqe) + 2));
    eic_ibgda_st_na_relaxed(reinterpret_cast<int4*>(ctrl_sqe_ptr) + 3, *(reinterpret_cast<const int4*>(&sqe) + 3));
    eic_ibgda_st_na_relaxed(reinterpret_cast<int4*>(ctrl_sqe_ptr) + 4, *(reinterpret_cast<const int4*>(&sqe) + 4));
    eic_ibgda_st_na_relaxed(reinterpret_cast<int4*>(ctrl_sqe_ptr) + 5, *(reinterpret_cast<const int4*>(&sqe) + 5));
    eic_ibgda_st_na_relaxed(reinterpret_cast<int4*>(ctrl_sqe_ptr) + 6, *(reinterpret_cast<const int4*>(&sqe) + 6));
    eic_ibgda_st_na_relaxed(reinterpret_cast<int4*>(ctrl_sqe_ptr) + 7, *(reinterpret_cast<const int4*>(&sqe) + 7));

    if (can_coalesce_warp) nvshmemi_warp_sync();

    if (my_tid == tg_size - 1) {
        if (is_qp_shared_among_ctas)
            eic_ibgda_submit_requests<true>(qp, base_wqe_idx, tg_size);
        else
            eic_ibgda_submit_requests<false>(qp, base_wqe_idx, tg_size);

        eic_ibgda_quiet(qp);
    }

    if (can_coalesce_warp) nvshmemi_warp_sync();

    if (op > NVSHMEMI_AMO_END_OF_NONFETCH)
        ret = READ_ONCE(*(T *)laddr);

    if (can_coalesce_warp) nvshmemi_warp_sync();

    if (my_tid == tg_size - 1) ibgda_release_ibuf(qp, base_ibuf_idx, tg_size);

    if (can_coalesce_warp) nvshmemi_warp_sync();

    return ret;
}

/**
 * RMA G base
 */
template <typename T, bool support_half_av_seg>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE T eic_ibgda_rma_g_impl(
    void *rptr, int dst_pe, int proxy_pe, nvshmemx_qp_handle_t qp_index) {
    unsigned int amask = __activemask();
    int my_tid;
    int tg_size;

    CONSTANT_ADDRESS_SPACE nvshmemi_ibgda_device_state_t *state = ibgda_get_state();
    const bool need_cst = !state->may_skip_cst;

    uint64_t base_wqe_idx;
    uint64_t base_ibuf_idx;

    T ret;

    int is_qp_shared_among_ctas;
    nvshmemi_ibgda_device_dct_t *dct;
    nvshmemi_ibgda_device_qp_t *qp;

    __be32 rkey;
    uint64_t raddr;
    size_t rchunk_size;

    bool can_coalesce_warp = ibgda_can_coalesce_warp_pe(amask, proxy_pe);
    bool can_combine_data = false;
    int pred_contiguous = 0;
    int pred_rkey = 0;

    if (can_coalesce_warp) {
        my_tid = nvshmemi_thread_id_in_threadgroup<NVSHMEMI_THREADGROUP_WARP>();
        tg_size = nvshmemi_threadgroup_size<NVSHMEMI_THREADGROUP_WARP>();
        if (my_tid == 0) {
            qp = ibgda_get_qp(proxy_pe, (bool *)&is_qp_shared_among_ctas, qp_index);
        }
        qp = (nvshmemi_ibgda_device_qp_t *)__shfl_sync(IBGDA_FULL_WARP, (uintptr_t)qp, 0);
        is_qp_shared_among_ctas = __shfl_sync(IBGDA_FULL_WARP, is_qp_shared_among_ctas, 0);
        ibgda_get_raddr_rkey((uint64_t)rptr, dst_pe, proxy_pe, &raddr, &rkey, &rchunk_size, qp->dev_idx);

        __match_all_sync(IBGDA_FULL_WARP, (uintptr_t)(rptr) - (my_tid * sizeof(T)), &pred_contiguous);
        __match_all_sync(IBGDA_FULL_WARP, rkey, &pred_rkey);
        can_combine_data = (pred_contiguous && pred_rkey);
    } else {
        my_tid = nvshmemi_thread_id_in_threadgroup<NVSHMEMI_THREADGROUP_THREAD>();
        tg_size = nvshmemi_threadgroup_size<NVSHMEMI_THREADGROUP_THREAD>();
        qp = ibgda_get_qp(proxy_pe, (bool *)&is_qp_shared_among_ctas, qp_index);
        ibgda_get_raddr_rkey((uint64_t)rptr, dst_pe, proxy_pe, &raddr, &rkey, &rchunk_size, qp->dev_idx);
    }

    const bool need_additional_wqe = false;

    int num_wqes_per_cmd = 1;

    int num_wqes = (can_combine_data ? num_wqes_per_cmd : num_wqes_per_cmd * tg_size) +
                   (need_additional_wqe ? 1 : 0);

    int num_ibuf_slots = can_coalesce_warp ? 1 : tg_size;

    if (my_tid == 0) {
        base_ibuf_idx = ibgda_reserve_ibuf_slots(qp, num_ibuf_slots);
        base_wqe_idx = ibgda_reserve_wqe_slots(qp, num_wqes, is_qp_shared_among_ctas);
    }

    if (can_coalesce_warp) {
        base_wqe_idx = __shfl_sync(amask, base_wqe_idx, 0);
        base_ibuf_idx = __shfl_sync(amask, base_ibuf_idx, 0);
    }

    uint64_t my_wqe_idx = can_combine_data ? base_wqe_idx : base_wqe_idx + (my_tid * num_wqes_per_cmd);
    uint64_t my_ibuf_idx = can_coalesce_warp ? base_ibuf_idx : base_ibuf_idx + my_tid;

    void *wqe_ptrs[2];
    wqe_ptrs[0] = eic_ibgda_get_wqe_ptr(qp, my_wqe_idx);
    wqe_ptrs[1] = eic_ibgda_get_wqe_ptr(qp, my_wqe_idx + 1);

    uint64_t laddr = ibgda_get_ibuf_addr(qp, my_ibuf_idx) + (can_coalesce_warp ? my_tid * sizeof(T) : 0);
    __be32 lkey = qp->ibuf.lkey;

    if (!can_combine_data) {
        eic_ibgda_write_rdma_read_wqe(qp, laddr, lkey, raddr, rkey, sizeof(T), my_wqe_idx, wqe_ptrs);
    } else if (my_tid == 0) {
        eic_ibgda_write_rdma_read_wqe(qp, laddr, lkey, raddr, rkey, sizeof(T) * tg_size, my_wqe_idx, wqe_ptrs);
    }

    if (can_coalesce_warp) nvshmemi_warp_sync();

    if ((can_combine_data && (my_tid == 0)) || (!can_combine_data && (my_tid == tg_size - 1))) {
        if (is_qp_shared_among_ctas)
            eic_ibgda_submit_requests<true>(qp, base_wqe_idx, num_wqes);
        else
            eic_ibgda_submit_requests<false>(qp, base_wqe_idx, num_wqes);

        eic_ibgda_quiet(qp);
    }

    if (can_coalesce_warp) nvshmemi_warp_sync();

    ret = READ_ONCE(*(T *)laddr);

    if (can_coalesce_warp) nvshmemi_warp_sync();

    if (my_tid == tg_size - 1) ibgda_release_ibuf(qp, base_ibuf_idx, num_ibuf_slots);

    if (can_coalesce_warp) nvshmemi_warp_sync();

    return ret;
}

template <typename T>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void eic_nvshmemi_ibgda_rma_p(
    void *rptr, const T value, int pe, nvshmemx_qp_handle_t qp_index) {
    CONSTANT_ADDRESS_SPACE nvshmemi_ibgda_device_state_t *state = ibgda_get_state();

    if (state->support_half_av_seg)
        eic_ibgda_rma_thread<NVSHMEMI_OP_P, false, true>((uint64_t)rptr, (uint64_t)&value, sizeof(T), pe, pe, qp_index);
    else
        eic_ibgda_rma_thread<NVSHMEMI_OP_P, false, false>((uint64_t)rptr, (uint64_t)&value, sizeof(T), pe, pe, qp_index);
}

template <typename T>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE T eic_nvshmemi_ibgda_rma_g(
    void *rptr, int pe, nvshmemx_qp_handle_t qp_index) {
    CONSTANT_ADDRESS_SPACE nvshmemi_ibgda_device_state_t *state = ibgda_get_state();

    if (state->support_half_av_seg)
        return eic_ibgda_rma_g_impl<T, true>(rptr, pe, pe, qp_index);
    else
        return eic_ibgda_rma_g_impl<T, false>(rptr, pe, pe, qp_index);
}

template <threadgroup_t SCOPE, nvshmemi_op_t channel_op>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void eic_nvshmemi_ibgda_rma(void *rptr, void *lptr, size_t bytes,
                                                                     int dst_pe, nvshmemx_qp_handle_t qp_index) {
    CONSTANT_ADDRESS_SPACE nvshmemi_ibgda_device_state_t *state = ibgda_get_state();
    int proxy_pe = ibgda_get_proxy_pe(dst_pe);

    if (SCOPE == NVSHMEMI_THREADGROUP_THREAD) {
        if (state->support_half_av_seg)
            eic_ibgda_rma_thread<channel_op, false, true>((uint64_t)rptr, (uint64_t)lptr, bytes, dst_pe, proxy_pe, qp_index);
        else
            eic_ibgda_rma_thread<channel_op, false, false>((uint64_t)rptr, (uint64_t)lptr, bytes, dst_pe, proxy_pe, qp_index);
    } else {
        if (state->support_half_av_seg)
            eic_ibgda_rma<SCOPE, channel_op, false, true>((uint64_t)rptr, (uint64_t)lptr, bytes, dst_pe, proxy_pe, qp_index);
        else
            eic_ibgda_rma<SCOPE, channel_op, false, false>((uint64_t)rptr, (uint64_t)lptr, bytes, dst_pe, proxy_pe, qp_index);
    }
}

template <nvshmemi_op_t channel_op>
__device__ static __noinline__ void eic_post_nbi_warp(void *rptr, void *lptr, size_t bytes,
                                                      int dst_pe, nvshmemx_qp_handle_t qp_index) {
    int proxy_pe = ibgda_get_proxy_pe(dst_pe);
    if (ibgda_get_state()->support_half_av_seg)
        eic_ibgda_issue_rma<NVSHMEMI_THREADGROUP_WARP, channel_op, true, true>(
            (uint64_t)rptr, (uint64_t)lptr, bytes, dst_pe, proxy_pe, qp_index);
    else
        eic_ibgda_issue_rma<NVSHMEMI_THREADGROUP_WARP, channel_op, true, false>(
            (uint64_t)rptr, (uint64_t)lptr, bytes, dst_pe, proxy_pe, qp_index);
}

template <threadgroup_t SCOPE, nvshmemi_op_t channel_op>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void eic_nvshmemi_ibgda_rma_nbi(void *rptr, void *lptr, size_t bytes,
                                                                         int dst_pe, nvshmemx_qp_handle_t qp_index) {
    if constexpr (SCOPE == NVSHMEMI_THREADGROUP_BLOCK)
        return ibgda_block_rma_nbi<eic_post_nbi_warp<channel_op>>(rptr, lptr, bytes, dst_pe, qp_index);
    CONSTANT_ADDRESS_SPACE nvshmemi_ibgda_device_state_t *state = ibgda_get_state();
    int proxy_pe = ibgda_get_proxy_pe(dst_pe);

    if (SCOPE == NVSHMEMI_THREADGROUP_THREAD) {
        if (state->support_half_av_seg)
            eic_ibgda_rma_thread<channel_op, true, true>((uint64_t)rptr, (uint64_t)lptr, bytes, dst_pe, proxy_pe, qp_index);
        else
            eic_ibgda_rma_thread<channel_op, true, false>((uint64_t)rptr, (uint64_t)lptr, bytes, dst_pe, proxy_pe, qp_index);
    } else {
        if (state->support_half_av_seg)
            eic_ibgda_rma<SCOPE, channel_op, true, true>((uint64_t)rptr, (uint64_t)lptr, bytes, dst_pe, proxy_pe, qp_index);
        else
            eic_ibgda_rma<SCOPE, channel_op, true, false>((uint64_t)rptr, (uint64_t)lptr, bytes, dst_pe, proxy_pe, qp_index);
    }
}

template <threadgroup_t SCOPE>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void eic_nvshmemi_ibgda_quiet() {
    CONSTANT_ADDRESS_SPACE nvshmemi_ibgda_device_state_t *state = ibgda_get_state();
    int npes = nvshmemi_device_state_d.npes;
    int mype = nvshmemi_device_state_d.mype;
    int num_rc_per_pe = state->num_rc_per_pe;
    int num_devs = state->num_devices_initialized;
    int myIdx = nvshmemi_thread_id_in_threadgroup<SCOPE>();
    int groupSize = nvshmemi_threadgroup_size<SCOPE>();
    int nrcs = num_rc_per_pe * npes * num_devs;

    for (int i = myIdx; i < nrcs; i += groupSize) {
        // RC entries are QP-major: rc_index * npes + pe.
        int pe = i % npes;
        if (pe == mype) continue;
        nvshmemi_ibgda_device_qp_t *qp = &state->globalmem.rcs[i];
        eic_ibgda_quiet(qp);
    }
    nvshmemi_threadgroup_sync<SCOPE>();
}

template <threadgroup_t SCOPE>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void eic_nvshmemi_ibgda_fence() {
    eic_nvshmemi_ibgda_quiet<SCOPE>();
}

template <typename T>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void eic_nvshmemi_ibgda_amo_nonfetch(void *rptr, const T value, int pe,
                                                                              nvshmemi_amo_t amo_op,
                                                                              nvshmemx_qp_handle_t qp_index) {
    CONSTANT_ADDRESS_SPACE nvshmemi_ibgda_device_state_t *state = ibgda_get_state();
    nvshmemi_amo_t eic_op =
        amo_op == NVSHMEMI_AMO_SIGNAL_ADD ? NVSHMEMI_AMO_FETCH_ADD : amo_op;

    if (state->support_half_av_seg)
        eic_ibgda_amo_impl<T, true>(rptr, value, (T)0, pe, eic_op, qp_index);
    else
        eic_ibgda_amo_impl<T, false>(rptr, value, (T)0, pe, eic_op, qp_index);
}

template <typename T>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE T eic_nvshmemi_ibgda_amo_fetch(void *rptr, const T value, const T compare,
                                                                        int pe, nvshmemi_amo_t amo_op,
                                                                        nvshmemx_qp_handle_t qp_index) {
    CONSTANT_ADDRESS_SPACE nvshmemi_ibgda_device_state_t *state = ibgda_get_state();

    if (state->support_half_av_seg)
        return eic_ibgda_amo_impl<T, true>(rptr, value, compare, pe, amo_op, qp_index);
    else
        return eic_ibgda_amo_impl<T, false>(rptr, value, compare, pe, amo_op, qp_index);
}

template <threadgroup_t SCOPE>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void eic_nvshmemi_ibgda_put_signal(
    void *rptr, void *lptr, size_t bytes, void *sig_addr, uint64_t signal,
    nvshmemi_amo_t sig_op, int pe, bool is_nbi, nvshmemx_qp_handle_t qp_index) {
    CONSTANT_ADDRESS_SPACE nvshmemi_ibgda_device_state_t *state = ibgda_get_state();
    (void)is_nbi;

    if (SCOPE == NVSHMEMI_THREADGROUP_THREAD) {
        if (state->support_half_av_seg)
            eic_ibgda_rma_thread<NVSHMEMI_OP_PUT, false, true>((uint64_t)rptr, (uint64_t)lptr, bytes, pe, pe, qp_index);
        else
            eic_ibgda_rma_thread<NVSHMEMI_OP_PUT, false, false>((uint64_t)rptr, (uint64_t)lptr, bytes, pe, pe, qp_index);
    } else {
        if (state->support_half_av_seg)
            eic_ibgda_rma<SCOPE, NVSHMEMI_OP_PUT, false, true>((uint64_t)rptr, (uint64_t)lptr, bytes, pe, pe, qp_index);
        else
            eic_ibgda_rma<SCOPE, NVSHMEMI_OP_PUT, false, false>((uint64_t)rptr, (uint64_t)lptr, bytes, pe, pe, qp_index);
    }
    // A collective put publishes one signal for the whole threadgroup.
    if (nvshmemi_thread_id_in_threadgroup<SCOPE>() == 0) {
        eic_nvshmemi_ibgda_amo_nonfetch(sig_addr, signal, pe, sig_op, qp_index);
    }
    nvshmemi_threadgroup_sync<SCOPE>();
}

__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void eic_nvshmemi_ibgda_enforce_consistency_at_target(bool use_membar) {
    (void)use_membar;
    __threadfence_system();
}
