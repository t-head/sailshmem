/*
 * SPDX-FileCopyrightText: Copyright (c) 2016-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef _NVSHMEMI_IBGDA_DEVICE_TROCE_H_
#define _NVSHMEMI_IBGDA_DEVICE_TROCE_H_

#include "ibgda_troce_device.h"
#include "device_host_transport/troce_masked_atomic.h"

/* Atomic support checks shared by all TROCE AMO entry points. */
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE const char *troce_ibgda_atomic_op_name(
    nvshmemi_amo_t op) {
    switch (op) {
        case NVSHMEMI_AMO_INC: return "inc";
        case NVSHMEMI_AMO_SET: return "set";
        case NVSHMEMI_AMO_ADD: return "add";
        case NVSHMEMI_AMO_AND: return "and";
        case NVSHMEMI_AMO_OR: return "or";
        case NVSHMEMI_AMO_XOR: return "xor";
        case NVSHMEMI_AMO_SIGNAL: return "signal";
        case NVSHMEMI_AMO_SIGNAL_SET: return "signal_set";
        case NVSHMEMI_AMO_SIGNAL_ADD: return "signal_add";
        case NVSHMEMI_AMO_FETCH: return "fetch";
        case NVSHMEMI_AMO_FETCH_INC: return "fetch_inc";
        case NVSHMEMI_AMO_FETCH_ADD: return "fetch_add";
        case NVSHMEMI_AMO_FETCH_AND: return "fetch_and";
        case NVSHMEMI_AMO_FETCH_OR: return "fetch_or";
        case NVSHMEMI_AMO_FETCH_XOR: return "fetch_xor";
        case NVSHMEMI_AMO_SWAP: return "swap";
        case NVSHMEMI_AMO_COMPARE_SWAP: return "compare_swap";
        default: return "unknown";
    }
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE bool troce_ibgda_atomic_is_supported(
    nvshmemi_amo_t op, size_t bytes, bool is_fetch, bool is_floating) {
    if (is_fetch) {
        return bytes == 8 && !is_floating &&
               (op == NVSHMEMI_AMO_FETCH || op == NVSHMEMI_AMO_FETCH_INC ||
                op == NVSHMEMI_AMO_FETCH_ADD || op == NVSHMEMI_AMO_COMPARE_SWAP);
    }
    switch (op) {
        case NVSHMEMI_AMO_SET:
        case NVSHMEMI_AMO_SIGNAL:
        case NVSHMEMI_AMO_SIGNAL_SET: return bytes == 4 || bytes == 8;
        case NVSHMEMI_AMO_INC:
        case NVSHMEMI_AMO_ADD:
        case NVSHMEMI_AMO_SIGNAL_ADD: return bytes == 8 && !is_floating;
        default: return false;
    }
}

template <typename T>
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE nvshmemi_amo_t troce_ibgda_fetch_op(
    nvshmemi_amo_t op, T value) {
    // The public FETCH API is lowered to FETCH_OR with a zero mask.
    if (sizeof(T) == 8 && op == NVSHMEMI_AMO_FETCH_OR && value == T{})
        return NVSHMEMI_AMO_FETCH;
    return op;
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void troce_ibgda_unsupported_atomic(
    nvshmemi_amo_t op, size_t bytes, bool is_fetch, bool is_floating) {
    printf("TROCE IBGDA unsupported atomic: op=%s(%d) bytes=%zu fetch=%d floating=%d\n",
           troce_ibgda_atomic_op_name(op), (int)op, bytes, (int)is_fetch, (int)is_floating);
    asm volatile("trap;");
}

template <typename T, bool is_fetch>
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE bool troce_ibgda_prepare_atomic(
    nvshmemi_amo_t op, T value, T compare, uint64_t raddr, size_t remaining,
    troce_masked_atomic &args, bool &masked) {
    constexpr bool fp = nvshmemi_is_float_type<T>();
    masked = false;
    if (likely(troce_amo_aligned(raddr, sizeof(T)) &&
               remaining >= sizeof(T) && is_fetch == (op >= NVSHMEMI_AMO_FETCH))) {
        if (ibgda_get_state()->troce_masked_atomics && op != NVSHMEMI_AMO_SIGNAL &&
            op != NVSHMEMI_AMO_SIGNAL_SET && op != NVSHMEMI_AMO_SIGNAL_ADD) {
            uint64_t val = 0, cmp = 0;
            memcpy(&val, &value, sizeof(T));
            memcpy(&cmp, &compare, sizeof(T));
            masked = troce_masked_operands(args, op, sizeof(T), fp, val, cmp);
        }
        if (masked || troce_ibgda_atomic_is_supported(op, sizeof(T), is_fetch, fp)) return true;
    }
    troce_ibgda_unsupported_atomic(op, sizeof(T), is_fetch, fp);
    return false;
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void *troce_ibgda_get_wqe_ptr(
    nvshmemi_ibgda_device_qp_t *qp, uint16_t wqe_idx) {
    uint16_t cnt = qp->tx_wq.nwqes;
    uint16_t idx = wqe_idx & (cnt - 1);
    return (void *)((uintptr_t)qp->tx_wq.wqe + (idx * TROCE_SEND_WQE_BB));
}

/* Troce single-slot CQ poll (ncqes=1 + IGNORE_OVERRUN).
 * Hardware overwrites CQE #0 on every completion; we spin on
 * the wqe_idx field in dw14 like mlx5 collapsed CQ. */
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE int troce_ibgda_poll_cq(
    nvshmemi_ibgda_device_cq_t *cq, uint64_t idx, int *error, uint16_t nwqes) {
    int status = 0;
    /* CQE #0: read wqe_idx from dw14, opcode from dw15 */
    struct troce_be_cqe *cqe0 = (struct troce_be_cqe *)cq->cqe;
    uint16_t wqe_counter;
    uint64_t new_cons_idx;

#ifdef NVSHMEM_TIMEOUT_DEVICE_POLLING
    uint64_t start = ibgda_query_globaltimer();
    uint64_t now;
#endif

    uint64_t cons_idx = ibgda_atomic_read(cq->cons_idx);
    if (unlikely(cons_idx >= idx)) goto out;

    while (unlikely(ibgda_atomic_read(cq->prod_idx) < idx))

    IBGDA_MFENCE();

    do {
        uint32_t dw14 = __ldcv((const uint32_t *)&cqe0->dw14.value);
        wqe_counter = BSWAP16((uint16_t)((dw14 & TROCE_CQE_WQE_IDX_MASK) >> TROCE_CQE_WQE_IDX_SHIFT));
#ifdef NVSHMEM_TIMEOUT_DEVICE_POLLING
        now = ibgda_query_globaltimer();
        if (unlikely(now - start > IBGDA_POLL_TIMEOUT)) {
            *error = -ETIME;
            printf("[%d] troce_poll_cq timeout: cqn=%#x idx=%lu wc=%u cons=%lu prod=%lu\n",
                   nvshmemi_device_state_d.mype, cq->cqn, (unsigned long)idx, wqe_counter,
                   (unsigned long)ibgda_atomic_read(cq->cons_idx),
                   (unsigned long)ibgda_atomic_read(cq->prod_idx));
            status = -1;
            goto out;
        }
#endif
        cons_idx = ibgda_atomic_read(cq->cons_idx);
        if (likely(cons_idx >= idx)) goto out;
    }
    while (unlikely(((uint16_t)((uint16_t)idx - wqe_counter - (uint16_t)2) < nwqes)));

    ++wqe_counter;
    new_cons_idx =
        (idx & ~(0xffffULL) | wqe_counter) + (((uint16_t)idx > wqe_counter) ? 0x10000ULL : 0x0);
    atomicMax((unsigned long long int *)cq->cons_idx, (unsigned long long int)new_cons_idx);

    {
        uint32_t dw15 = __ldcv((const uint32_t *)&cqe0->dw15.value);
        uint8_t opcode = (dw15 & TROCE_CQE_OPCODE_MASK) >> TROCE_CQE_OPCODE_SHIFT;
        if (unlikely(opcode != TROCE_CQE_REQ)) {
            printf("[%d] troce_poll_cq error opcode=%u\n",
                   nvshmemi_device_state_d.mype, opcode);
            status = -1;
        }
    }

out:
    IBGDA_MFENCE();
    return status;
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void troce_ibgda_write_rdma_wqe(
    nvshmemi_ibgda_device_qp_t *qp, uint64_t laddr, __be32 lkey,
    uint64_t raddr, __be32 rkey, uint32_t bytes, uint16_t wqe_idx, bool need_cqe,
    void **out_wqes, bool isWrite = true) {
    ibgda_troce_ctrl_seg_t ctrl_seg = {0};
    ibgda_troce_wqe_raddr_seg_t raddr_seg = {0};
    ibgda_troce_wqe_data_seg_t data_seg = {0};

    ibgda_troce_ctrl_seg_t *ctrl_seg_ptr = (ibgda_troce_ctrl_seg_t *)out_wqes[0];
    ibgda_troce_wqe_raddr_seg_t *raddr_seg_ptr = (ibgda_troce_wqe_raddr_seg_t *)((uintptr_t)ctrl_seg_ptr + sizeof(ibgda_troce_ctrl_seg_t));
    void *wqe = (void *)((uintptr_t)raddr_seg_ptr + sizeof(ibgda_troce_wqe_raddr_seg_t));

    size_t wqe_size = sizeof(ibgda_troce_ctrl_seg_t) + sizeof(ibgda_troce_wqe_raddr_seg_t);
    wqe += CALC_16B_PADDING_LEN(wqe_size);
    ibgda_troce_wqe_data_seg_t *data_seg_ptr = (ibgda_troce_wqe_data_seg_t *)wqe;
    int ds;

    raddr_seg.raddr = HTOBE64(raddr);
    raddr_seg.rkey = rkey;
    raddr_seg.len = HTOBE32(bytes);

    if (bytes > 0) {
        data_seg.len = HTOBE32(bytes);
        data_seg.dw3.bs.lkey = BSWAP32(lkey);
        data_seg.dw3.value = HTOBE32(data_seg.dw3.value);
        data_seg.addr = HTOBE64(laddr);
    }

    wqe_size += sizeof(ibgda_troce_wqe_data_seg_t);
    wqe_size = DIV_ROUND_UP(wqe_size, TROCE_SEND_WQE_BB);

    ctrl_seg.dw0.bs.qpn = (uint16_t)qp->qpn;
    ctrl_seg.dw0.bs.q_type = PAU_QTYPE_ROCE_SQ;
    ctrl_seg.dw0.bs.tc = qp->traffic_class;
    ctrl_seg.dw0.bs.wqe_size = (uint8_t)(wqe_size - 1);
    ctrl_seg.dw0.value = HTOBE32(ctrl_seg.dw0.value);

    ctrl_seg.dw1.bs.ce = need_cqe ? 2 : 0;
    ctrl_seg.dw1.bs.opc = isWrite ? TROCE_OPCODE_RDMA_WRITE : TROCE_OPCODE_RDMA_READ;
    ctrl_seg.dw1.bs.wqe_idx = wqe_idx;
    if (bytes == 0) ctrl_seg.dw1.bs.in_dat = 1;
    ctrl_seg.dw1.value = HTOBE32(ctrl_seg.dw1.value);

    ctrl_seg.dw2.bs.local_sge_num = bytes > 0 ? 1 : 0;
    ctrl_seg.dw2.value = HTOBE32(ctrl_seg.dw2.value);
    ctrl_seg.pld_len = HTOBE32(bytes);

    uint32_t *dst = (uint32_t *)ctrl_seg_ptr;
    uint32_t *src = (uint32_t *)&ctrl_seg;
    for (int i = 0; i < sizeof(*ctrl_seg_ptr) / sizeof(uint32_t); ++i)
        ibgda_store_relaxed(&dst[i], src[i]);

    dst = (uint32_t *)raddr_seg_ptr;
    src = (uint32_t *)&raddr_seg;
    for (int i = 0; i < sizeof(*raddr_seg_ptr) / sizeof(uint32_t); ++i)
        ibgda_store_relaxed(&dst[i], src[i]);

    dst = (uint32_t *)data_seg_ptr;
    src = (uint32_t *)&data_seg;
    for (int i = 0; i < sizeof(*data_seg_ptr) / sizeof(uint32_t); ++i)
        ibgda_store_relaxed(&dst[i], src[i]);
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void troce_ibgda_write_rdma_write_inl_wqe(
    nvshmemi_ibgda_device_qp_t *qp, const void *val, uint64_t raddr, __be32 rkey, uint32_t bytes,
    uint16_t wqe_idx, bool need_cqe, void **out_wqes) {
    ibgda_troce_ctrl_seg_t ctrl_seg = {0};
    ibgda_troce_wqe_raddr_seg_t raddr_seg = {0};

    ibgda_troce_ctrl_seg_t *ctrl_seg_ptr = (ibgda_troce_ctrl_seg_t *)out_wqes[0];
    ibgda_troce_wqe_raddr_seg_t *raddr_seg_ptr =
        (ibgda_troce_wqe_raddr_seg_t *)((uintptr_t)ctrl_seg_ptr + sizeof(ibgda_troce_ctrl_seg_t));
    void *wqe_data_ptr = (void *)((uintptr_t)raddr_seg_ptr + sizeof(*raddr_seg_ptr));
    const uint32_t hdr_size = (uint32_t)((uintptr_t)wqe_data_ptr - (uintptr_t)ctrl_seg_ptr);

    size_t total = hdr_size + bytes;
    total += CALC_16B_PADDING_LEN(total);
    size_t wqe_size = DIV_ROUND_UP(total, TROCE_SEND_WQE_BB);

    raddr_seg.raddr = HTOBE64(raddr);
    raddr_seg.rkey = rkey;
    raddr_seg.len = HTOBE32(bytes);

    ctrl_seg.dw0.bs.qpn = (uint16_t)qp->qpn;
    ctrl_seg.dw0.bs.q_type = PAU_QTYPE_ROCE_SQ;
    ctrl_seg.dw0.bs.tc = qp->traffic_class;
    ctrl_seg.dw0.bs.wqe_size = (uint8_t)(wqe_size - 1);
    ctrl_seg.dw0.value = HTOBE32(ctrl_seg.dw0.value);

    ctrl_seg.dw1.bs.ce = need_cqe ? 2 : 0;
    ctrl_seg.dw1.bs.opc = TROCE_OPCODE_RDMA_WRITE;
    ctrl_seg.dw1.bs.wqe_idx = wqe_idx;
    ctrl_seg.dw1.bs.in_dat = 1;
    ctrl_seg.dw1.bs.inline_offset = 0;
    ctrl_seg.dw1.value = HTOBE32(ctrl_seg.dw1.value);

    ctrl_seg.dw2.bs.local_sge_num = 0;
    ctrl_seg.dw2.value = HTOBE32(ctrl_seg.dw2.value);
    ctrl_seg.pld_len = HTOBE32(bytes);

    uint32_t *dst = (uint32_t *)ctrl_seg_ptr;
    uint32_t *src = (uint32_t *)&ctrl_seg;
    for (int i = 0; i < sizeof(*ctrl_seg_ptr) / sizeof(uint32_t); ++i)
        ibgda_store_relaxed(&dst[i], src[i]);

    dst = (uint32_t *)raddr_seg_ptr;
    src = (uint32_t *)&raddr_seg;
    for (int i = 0; i < sizeof(*raddr_seg_ptr) / sizeof(uint32_t); ++i)
        ibgda_store_relaxed(&dst[i], src[i]);

    for (uint32_t o = 0; o < (uint32_t)(total - hdr_size); o += sizeof(uint32_t))
        ibgda_store_relaxed((uint32_t *)((uintptr_t)wqe_data_ptr + o), (uint32_t)0);

    switch (bytes) {
        case 1:
            ibgda_store_relaxed((uint8_t *)wqe_data_ptr, *((const uint8_t *)val));
            break;
        case 2:
            ibgda_store_relaxed((uint16_t *)wqe_data_ptr, *((const uint16_t *)val));
            break;
        case 4:
            ibgda_store_relaxed((uint32_t *)wqe_data_ptr, *((const uint32_t *)val));
            break;
        case 8:
            ibgda_store_relaxed(&(((uint32_t *)wqe_data_ptr)[0]), ((const uint32_t *)val)[0]);
            ibgda_store_relaxed(&(((uint32_t *)wqe_data_ptr)[1]), ((const uint32_t *)val)[1]);
            break;
        default:
            memcpy(wqe_data_ptr, val, bytes);
    }
}

template <typename T>
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE uint32_t
troce_ibgda_get_num_wqes_in_inl_combine_warp() {
    switch (sizeof(T)) {
        case 1:
        case 2:
            return 3;
        case 4:
            return 4;
        case 8:
            return 6;
        default:
#ifdef NVSHMEM_IBGDA_DEBUG
            printf("Unsupported type.\n");
#endif
            assert(0);
            return 0;
    }
}

template <typename T>
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void
troce_ibgda_write_rdma_write_inl_wqe_combine_warp(nvshmemi_ibgda_device_qp_t *qp, const T val,
                                                  uint64_t _raddr, __be32 rkey, uint16_t wqe_idx,
                                                  int my_tid, void **out_wqes) {
    ibgda_troce_ctrl_seg_t ctrl_seg = {0};
    ibgda_troce_wqe_raddr_seg_t raddr_seg = {0};

    const uint32_t bytes = sizeof(T);
    const uint32_t total_bytes = bytes * warpSize;
    const uint64_t raddr = _raddr - (my_tid * bytes);
    const uint32_t nop_relative_wqe_idx = troce_ibgda_get_num_wqes_in_inl_combine_warp<T>() - 1;

    ibgda_troce_ctrl_seg_t *ctrl_seg_ptr = (ibgda_troce_ctrl_seg_t *)out_wqes[0];
    ibgda_troce_wqe_raddr_seg_t *raddr_seg_ptr =
        (ibgda_troce_wqe_raddr_seg_t *)((uintptr_t)ctrl_seg_ptr + sizeof(ibgda_troce_ctrl_seg_t));
    void *inl_data_ptr = (void *)((uintptr_t)raddr_seg_ptr + sizeof(*raddr_seg_ptr));
    const uint32_t hdr_size = (uint32_t)((uintptr_t)inl_data_ptr - (uintptr_t)ctrl_seg_ptr);
    const uint32_t remaining_size_for_data_in_first_wqebb = TROCE_SEND_WQE_BB - hdr_size;

    size_t total = hdr_size + total_bytes;
    total += CALC_16B_PADDING_LEN(total);
    size_t wqe_size = DIV_ROUND_UP(total, TROCE_SEND_WQE_BB);

    raddr_seg.raddr = HTOBE64(raddr);
    raddr_seg.rkey = rkey;
    raddr_seg.len = HTOBE32(total_bytes);

    ctrl_seg.dw0.bs.qpn = (uint16_t)qp->qpn;
    ctrl_seg.dw0.bs.q_type = PAU_QTYPE_ROCE_SQ;
    ctrl_seg.dw0.bs.tc = qp->traffic_class;
    ctrl_seg.dw0.bs.wqe_size = (uint8_t)(wqe_size - 1);
    ctrl_seg.dw0.value = HTOBE32(ctrl_seg.dw0.value);

    ctrl_seg.dw1.bs.ce = 0;
    ctrl_seg.dw1.bs.opc = TROCE_OPCODE_RDMA_WRITE;
    ctrl_seg.dw1.bs.wqe_idx = wqe_idx;
    ctrl_seg.dw1.bs.in_dat = 1;
    ctrl_seg.dw1.bs.inline_offset = 0;
    ctrl_seg.dw1.value = HTOBE32(ctrl_seg.dw1.value);

    ctrl_seg.dw2.bs.local_sge_num = 0;
    ctrl_seg.dw2.value = HTOBE32(ctrl_seg.dw2.value);
    ctrl_seg.pld_len = HTOBE32(total_bytes);

    uint32_t *dst = (uint32_t *)ctrl_seg_ptr;
    uint32_t *src = (uint32_t *)&ctrl_seg;
    for (int i = 0; i < sizeof(*ctrl_seg_ptr) / sizeof(uint32_t); ++i)
        ibgda_store_relaxed(&dst[i], src[i]);

    dst = (uint32_t *)raddr_seg_ptr;
    src = (uint32_t *)&raddr_seg;
    for (int i = 0; i < sizeof(*raddr_seg_ptr) / sizeof(uint32_t); ++i)
        ibgda_store_relaxed(&dst[i], src[i]);

    if (my_tid == 0) {
        for (uint32_t d = total_bytes; d < (uint32_t)(total - hdr_size); d += sizeof(uint32_t)) {
            uint32_t pad_idx = d - remaining_size_for_data_in_first_wqebb;
            uint32_t *pad_ptr = (uint32_t *)((uintptr_t)out_wqes[pad_idx / TROCE_SEND_WQE_BB + 1] +
                                (pad_idx & (TROCE_SEND_WQE_BB - 1)));
            ibgda_store_relaxed(pad_ptr, (uint32_t)0);
        }
    }

    uint32_t my_base_data_idx = my_tid * bytes;
    if (bytes <= 4) {
        T *wqe_data_ptr;
        if (my_base_data_idx < remaining_size_for_data_in_first_wqebb)
            wqe_data_ptr = (T *)((uintptr_t)inl_data_ptr + my_base_data_idx);
        else {
            uint32_t my_data_idx = my_base_data_idx - remaining_size_for_data_in_first_wqebb;
            int my_data_in_wqe_idx = my_data_idx / TROCE_SEND_WQE_BB + 1;
            my_data_idx &= (TROCE_SEND_WQE_BB - 1);
            wqe_data_ptr = (T *)((uintptr_t)out_wqes[my_data_in_wqe_idx] + my_data_idx);
        }
        ibgda_store_relaxed(wqe_data_ptr, val);
    } else {
        assert(likely(bytes == 8));
        uint32_t *wqe_data_ptr;
#pragma unroll
        for (int i = 0; i < 2; ++i) {
            uint32_t my_data_idx = my_base_data_idx + (i * 4);
            if (my_data_idx < remaining_size_for_data_in_first_wqebb)
                wqe_data_ptr = (uint32_t *)((uintptr_t)inl_data_ptr + my_data_idx);
            else {
                uint32_t my_idx = my_data_idx - remaining_size_for_data_in_first_wqebb;
                int my_data_in_wqe_idx = my_idx / TROCE_SEND_WQE_BB + 1;
                my_idx &= (TROCE_SEND_WQE_BB - 1);
                wqe_data_ptr = (uint32_t *)((uintptr_t)out_wqes[my_data_in_wqe_idx] + my_idx);
            }
            ibgda_store_relaxed(wqe_data_ptr, *((uint32_t *)&val + i));
        }
    }

    troce_ibgda_write_rdma_wqe(qp, (uint64_t)qp->ibuf.buf, qp->ibuf.lkey, raddr, rkey, 0,
                               wqe_idx + nop_relative_wqe_idx, true,
                               &out_wqes[nop_relative_wqe_idx]);
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void troce_ibgda_write_atomic_wqe(
    nvshmemi_ibgda_device_qp_t *qp, const void *add_val, const void *comp_val, uint64_t laddr, __be32 lkey,
    uint64_t raddr, __be32 rkey, uint32_t bytes, uint16_t wqe_idx, nvshmemi_amo_t amo_op, bool need_cqe,
    void **out_wqes, const troce_masked_atomic *masked = nullptr) {
    ibgda_troce_ctrl_seg_t ctrl_seg = {};
    ibgda_troce_wqe_raddr_seg_t raddr_seg = {};
    ibgda_troce_wqe_data_seg_t data_seg = {};
    uint8_t troce_opcode;
    uint64_t operands[4] = {};
    unsigned planes = 2;
    if (masked) {
        troce_opcode = masked->cs ? TROCE_OPCODE_ATOMIC_MASKED_CS : TROCE_OPCODE_ATOMIC_MASKED_FA;
        planes = masked->cs ? 4 : 2;
        operands[0] = masked->swap_add;
        operands[1] = masked->compare_limit;
        operands[2] = masked->swap_mask;
        operands[3] = masked->compare_mask;
    } else {
        // The legacy path is 64-bit only. SET and SIGNAL_SET use flush writes.
        if (unlikely(bytes != 8)) {
            troce_ibgda_unsupported_atomic(amo_op, bytes, amo_op >= NVSHMEMI_AMO_FETCH, false);
            return;
        }
        troce_opcode = amo_op == NVSHMEMI_AMO_COMPARE_SWAP ? TROCE_OPCODE_ATOMIC_CS
                                                          : TROCE_OPCODE_ATOMIC_FA;
        if (amo_op != NVSHMEMI_AMO_FETCH) memcpy(&operands[0], add_val, 8);
        if (amo_op == NVSHMEMI_AMO_COMPARE_SWAP) memcpy(&operands[1], comp_val, 8);
    }

    // The 64-bit CS compare mask straddles the BB boundary. Use the two
    // independently wrapped SQ pointers for both the operands and the SGE.
    const unsigned header = sizeof(ctrl_seg) + sizeof(raddr_seg);
    const unsigned end = header + planes * bytes;
    const unsigned sge = end + CALC_16B_PADDING_LEN(end);
    const unsigned wqe_size = DIV_ROUND_UP(sge + sizeof(data_seg), TROCE_SEND_WQE_BB);
    uint32_t *ctrl_seg_ptr = (uint32_t *)out_wqes[0];
    uint32_t *raddr_seg_ptr = ctrl_seg_ptr + sizeof(ctrl_seg) / 4;
    uint32_t *data_seg_ptr = (uint32_t *)out_wqes[sge / TROCE_SEND_WQE_BB] +
                             (sge % TROCE_SEND_WQE_BB) / 4;

    raddr_seg.raddr = HTOBE64(raddr);
    raddr_seg.rkey = rkey;
    raddr_seg.len = HTOBE32(bytes);

    data_seg.len = HTOBE32(bytes);
    data_seg.dw3.bs.lkey = BSWAP32(lkey);
    data_seg.dw3.value = HTOBE32(data_seg.dw3.value);
    data_seg.addr = HTOBE64(laddr);

    ctrl_seg.dw0.bs.qpn = (uint16_t)qp->qpn;
    ctrl_seg.dw0.bs.q_type = PAU_QTYPE_ROCE_SQ;
    ctrl_seg.dw0.bs.tc = qp->traffic_class;
    ctrl_seg.dw0.bs.wqe_size = (uint8_t)(wqe_size - 1);
    ctrl_seg.dw0.value = HTOBE32(ctrl_seg.dw0.value);

    ctrl_seg.dw1.bs.ce = need_cqe ? 2 : 0;
    ctrl_seg.dw1.bs.opc = troce_opcode;
    ctrl_seg.dw1.bs.wqe_idx = wqe_idx;
    ctrl_seg.dw1.value = HTOBE32(ctrl_seg.dw1.value);

    ctrl_seg.dw2.bs.local_sge_num = 1;
    ctrl_seg.dw2.value = HTOBE32(ctrl_seg.dw2.value);
    ctrl_seg.pld_len = HTOBE32(bytes);

    uint32_t *dst = (uint32_t *)ctrl_seg_ptr;
    uint32_t *src = (uint32_t *)&ctrl_seg;
    for (int i = 0; i < sizeof(ctrl_seg) / sizeof(uint32_t); ++i)
        ibgda_store_relaxed(&dst[i], src[i]);

    dst = (uint32_t *)raddr_seg_ptr;
    src = (uint32_t *)&raddr_seg;
    for (int i = 0; i < sizeof(raddr_seg) / sizeof(uint32_t); ++i)
        ibgda_store_relaxed(&dst[i], src[i]);

    for (unsigned i = 0; i < planes; ++i) {
        for (unsigned j = 0; j < bytes; j += 4) {
            const unsigned off = header + i * bytes + j;
            uint32_t *bb = (uint32_t *)out_wqes[off / TROCE_SEND_WQE_BB];
            uint32_t word = operands[i] >> (8 * (bytes - 4 - j));
            ibgda_store_relaxed(&bb[(off % TROCE_SEND_WQE_BB) / 4], HTOBE32(word));
        }
    }

    dst = (uint32_t *)data_seg_ptr;
    src = (uint32_t *)&data_seg;
    for (int i = 0; i < sizeof(data_seg) / sizeof(uint32_t); ++i)
        ibgda_store_relaxed(&dst[i], src[i]);
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void troce_ibgda_ring_db(
    nvshmemi_ibgda_device_qp_t *qp, uint16_t prod_idx) {
    uint64_t *bf_ptr = (uint64_t *)qp->tx_wq.bf;
    ibdga_troce_sq_db_t db_u;
    db_u.value = 0;
    db_u.db.dw0.bs.qid    = qp->qpn;
    db_u.db.dw0.bs.q_type = PAU_QTYPE_ROCE_SQ;
    db_u.db.dw1.bs.pi     = prod_idx;
    db_u.db.dw1.bs.tc     = qp->traffic_class;
    db_u.db.dw0.value = HTOBE32(db_u.db.dw0.value);
    db_u.db.dw1.value = HTOBE32(db_u.db.dw1.value);

    ibgda_store_release(bf_ptr, db_u.value);
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void troce_ibgda_write_set_wqe(nvshmemi_ibgda_device_qp_t *qp,
                              const void *value, uint64_t raddr,
                              __be32 rkey, uint32_t bytes,
                              uint16_t wqe_idx, bool need_cqe,
                              void **out_wqes) {
    if (unlikely(bytes != 4 && bytes != 8)) {
        troce_ibgda_unsupported_atomic(NVSHMEMI_AMO_SET, bytes, false, false);
        return;
    }
    ibgda_troce_ctrl_seg_t ctrl_seg = {};
    ibgda_troce_wqe_raddr_seg_t raddr_seg = {};
    ibgda_troce_ctrl_seg_t *ctrl_seg_ptr =
        (ibgda_troce_ctrl_seg_t *)out_wqes[0];
    ibgda_troce_wqe_raddr_seg_t *raddr_seg_ptr =
        (ibgda_troce_wqe_raddr_seg_t *)((uintptr_t)ctrl_seg_ptr +
                                         sizeof(ctrl_seg));
    void *payload = (void *)((uintptr_t)raddr_seg_ptr + sizeof(raddr_seg));

    for (int i = 0; i < TROCE_SEND_WQE_BB / (int)sizeof(uint32_t); ++i)
        ibgda_store_relaxed((uint32_t *)ctrl_seg_ptr + i, 0U);

    raddr_seg.raddr = HTOBE64(raddr);
    raddr_seg.rkey = rkey;
    raddr_seg.len = bytes;
    ctrl_seg.dw0.bs.qpn = (uint16_t)qp->qpn;
    ctrl_seg.dw0.bs.q_type = PAU_QTYPE_ROCE_SQ;
    ctrl_seg.dw0.bs.tc = qp->traffic_class;
    ctrl_seg.dw0.bs.wqe_size = 0;
    ctrl_seg.dw0.value = HTOBE32(ctrl_seg.dw0.value);
    ctrl_seg.dw1.bs.ce = need_cqe ? 2 : 0;
    ctrl_seg.dw1.bs.opc = TROCE_OPCODE_SEND_INVAL;
    ctrl_seg.dw1.bs.wqe_idx = wqe_idx;
    ctrl_seg.dw1.bs.in_dat = 1;
    ctrl_seg.dw1.value = HTOBE32(ctrl_seg.dw1.value);
    ctrl_seg.dw2.bs.local_sge_num = 0;
    ctrl_seg.dw2.value = HTOBE32(ctrl_seg.dw2.value);
    ctrl_seg.pld_len = HTOBE32(bytes + sizeof(raddr_seg));

    uint32_t *dst = (uint32_t *)ctrl_seg_ptr;
    uint32_t *src = (uint32_t *)&ctrl_seg;
    for (int i = 0; i < sizeof(ctrl_seg) / sizeof(uint32_t); ++i)
        ibgda_store_relaxed(&dst[i], src[i]);
    dst = (uint32_t *)raddr_seg_ptr;
    src = (uint32_t *)&raddr_seg;
    for (int i = 0; i < sizeof(raddr_seg) / sizeof(uint32_t); ++i)
        ibgda_store_relaxed(&dst[i], src[i]);
    if (bytes == 4) {
        ibgda_store_relaxed((uint32_t *)payload, *(const uint32_t *)value);
    } else {
        ibgda_store_relaxed((uint32_t *)payload, ((const uint32_t *)value)[0]);
        ibgda_store_relaxed((uint32_t *)payload + 1,
                            ((const uint32_t *)value)[1]);
    }
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE uint64_t
troce_ibgda_cst(nvshmemi_ibgda_device_qp_t *flush_qp) {
    uint64_t base = ibgda_reserve_wqe_slots(flush_qp, 1, true);
    void *wqe_ptrs[] = {troce_ibgda_get_wqe_ptr(flush_qp, base)};
    // A fresh zero-byte loopback write flushes prior inbound writes on this NIC.
    troce_ibgda_write_rdma_wqe(flush_qp, (uint64_t)flush_qp->ibuf.buf,
                             flush_qp->ibuf.lkey, (uint64_t)flush_qp->ibuf.buf,
                             flush_qp->ibuf.rkey, 0, base, true, wqe_ptrs);
    ibgda_submit_requests<true>(flush_qp, base, 1);
    return ibgda_quiet(flush_qp);
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE uint64_t
troce_ibgda_quiet_with_cst(nvshmemi_ibgda_device_qp_t *qp) {
    CONSTANT_ADDRESS_SPACE nvshmemi_ibgda_device_state_t *state = ibgda_get_state();
    if (state->may_skip_cst) return ibgda_quiet(qp);

    // Snapshot reads before waiting: a concurrent read published afterwards must
    // not be credited with a flush that may precede its data completion.
    uint64_t get_head = ibgda_atomic_read(&qp->mvars.tx_wq.get_head);
    uint64_t ticket = ibgda_quiet(qp);
    // Another CTA can update get_head before publishing its ready_head.
    // Only credit reads covered by the data completion we actually waited for.
    if (get_head > ticket) get_head = ticket;
    if (ibgda_atomic_read(&qp->mvars.tx_wq.get_tail) >= get_head) return ticket;

    int npes = nvshmemi_device_state_d.npes;
    // The self slot in the same QP group belongs to the same NIC, including
    // dynamically created groups. It is always shared across CTAs.
    uint64_t qp_index = qp - state->globalmem.rcs;
    nvshmemi_ibgda_device_qp_t *flush_qp =
        &state->globalmem.rcs[qp_index / npes * npes + nvshmemi_device_state_d.mype];
    // Publish a fresh loopback write only AFTER the data CQ completion.
    troce_ibgda_cst(flush_qp);
    ibgda_update_get_tail(qp, get_head);
    return ticket;
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE uint32_t troce_ibgda_atomic_wqe_count(nvshmemi_amo_t amo_op) {
    switch (amo_op) {
        case NVSHMEMI_AMO_SET:
        case NVSHMEMI_AMO_SIGNAL:
        case NVSHMEMI_AMO_SIGNAL_SET:
            return 1;
        default:
            return 2;
    }
}

template <nvshmemi_op_t channel_op, bool nbi>
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void troce_ibgda_rma_thread(
    uint64_t rptr, uint64_t lptr, size_t remaining_size, int dst_pe, int proxy_pe,
    nvshmemx_qp_handle_t qp_index = NVSHMEMX_QP_DEFAULT) {
    unsigned int amask = __activemask();
    bool can_coalesce_warp = ibgda_can_coalesce_warp_pe(amask, proxy_pe);
    int my_tid;
    int tg_size;

    int is_qp_shared_among_ctas;
    nvshmemi_ibgda_device_qp_t *qp;

    if (can_coalesce_warp) {
        my_tid = nvshmemi_thread_id_in_threadgroup<NVSHMEMI_THREADGROUP_WARP>();
        tg_size = nvshmemi_threadgroup_size<NVSHMEMI_THREADGROUP_WARP>();
        if (my_tid == 0) {
            qp = ibgda_get_qp(proxy_pe, (bool *)&is_qp_shared_among_ctas, qp_index);
        }
        qp = (nvshmemi_ibgda_device_qp_t *)__shfl_sync(IBGDA_FULL_WARP, (uintptr_t)qp, 0);
        is_qp_shared_among_ctas = __shfl_sync(IBGDA_FULL_WARP, is_qp_shared_among_ctas, 0);
    } else {
        qp = ibgda_get_qp(proxy_pe, (bool *)&is_qp_shared_among_ctas, qp_index);
        my_tid = nvshmemi_thread_id_in_threadgroup<NVSHMEMI_THREADGROUP_THREAD>();
        tg_size = nvshmemi_threadgroup_size<NVSHMEMI_THREADGROUP_THREAD>();
    }

    int num_wqes_per_cmd = 1;

    bool did_quiet = false;

    if (unlikely(remaining_size == 0)) return;

    while (remaining_size > 0) {
        amask = __activemask();

        bool is_data_buf_in_sysmem;

        __be32 lkey;
        size_t lchunk_size;
        ibgda_get_lkey(lptr, &lkey, &lchunk_size, &is_data_buf_in_sysmem, qp->dev_idx);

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

        int num_wqes = num_wqes_per_cmd * tg_size;

        uint64_t base_wqe_idx;

        if (my_tid == 0) {
            base_wqe_idx = ibgda_reserve_wqe_slots(qp, num_wqes, is_qp_shared_among_ctas);
        }

        if (can_coalesce_warp) {
            base_wqe_idx = __shfl_sync(amask, base_wqe_idx, 0);
        }

        uint64_t my_wqe_idx = base_wqe_idx + (my_tid * num_wqes_per_cmd);

        void *wqe_ptrs[2];
        wqe_ptrs[0] = troce_ibgda_get_wqe_ptr(qp, my_wqe_idx);
        wqe_ptrs[1] = troce_ibgda_get_wqe_ptr(qp, my_wqe_idx + 1);

        // Generate CQE only if we create the last WQE in the group.
        bool need_cqe = (my_tid == tg_size - 1);

        switch (channel_op) {
            case NVSHMEMI_OP_PUT:
                {
                    troce_ibgda_write_rdma_wqe(qp, lptr, lkey, raddr, rkey, transfer_size,
                                               my_wqe_idx, need_cqe, wqe_ptrs, true);
                }
                break;
            case NVSHMEMI_OP_GET:
                {
                    troce_ibgda_write_rdma_wqe(qp, lptr, lkey, raddr, rkey, transfer_size,
                                               my_wqe_idx, need_cqe, wqe_ptrs, false);
                }
                break;
            default:
#ifdef NVSHMEM_IBGDA_DEBUG
                printf("Unsupported channel_op.\n");
#endif
                assert(0);
        }

        if (can_coalesce_warp) {
            nvshmemi_threadgroup_sync<NVSHMEMI_THREADGROUP_WARP>();
        }

        if (my_tid == tg_size - 1) {
            {

            }

            // Require membar.sys to push data buffer to the point of consistency.
            if (channel_op == NVSHMEMI_OP_PUT && is_data_buf_in_sysmem) __threadfence_system();

            if (channel_op == NVSHMEMI_OP_GET)
                ibgda_update_get_head(qp, base_wqe_idx + num_wqes);

            if (is_qp_shared_among_ctas)
                ibgda_submit_requests<true>(qp, base_wqe_idx, num_wqes);
            else
                ibgda_submit_requests<false>(qp, base_wqe_idx, num_wqes);
        }

        remaining_size -= transfer_size;

        rptr += transfer_size;
        lptr += transfer_size;

        if (can_coalesce_warp) {
            if (!nbi) {
                bool do_coalesce_quiet = __all_sync(amask, remaining_size == 0);
                if (do_coalesce_quiet && my_tid == tg_size - 1) {
                    // Wait for the submitted RC requests.
                    troce_ibgda_quiet_with_cst(qp);
                }
                did_quiet |= do_coalesce_quiet;
            }
            nvshmemi_threadgroup_sync<NVSHMEMI_THREADGROUP_WARP>();
        }
    }

    if (!nbi && !did_quiet) {
        // Wait for the submitted RC requests.
        troce_ibgda_quiet_with_cst(qp);
    }
}

static_assert(NVSHMEMI_IBGDA_MIN_QP_DEPTH >= 64,
              "static_assert(NVSHMEMI_IBGDA_MIN_QP_DEPTH >= 64) failed");
template <threadgroup_t SCOPE, nvshmemi_op_t channel_op, bool nbi>
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void troce_ibgda_issue_rma(
    uint64_t req_rptr, uint64_t req_lptr, size_t bytes, int dst_pe, int proxy_pe,
    nvshmemx_qp_handle_t qp_index) {
    assert(SCOPE == NVSHMEMI_THREADGROUP_WARP || SCOPE == NVSHMEMI_THREADGROUP_BLOCK);

    // Use only warp 0
    int my_tid = nvshmemi_thread_id_in_threadgroup<SCOPE>();
    int tg_size = nvshmemi_threadgroup_size<NVSHMEMI_THREADGROUP_WARP>();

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

    bool need_cqe = false;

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

    // Too many chunks. Use troce_ibgda_rma_thread to handle it instead.
    if (unlikely(chunk_idx > tg_size)) {
        if (my_tid == 0) {
            troce_ibgda_rma_thread<channel_op, nbi>(req_rptr, req_lptr, bytes,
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

    // Generate CQE only if we create the last WQE in the group.
    need_cqe = ((my_tid == chunk_idx - 1));

    if (my_tid < chunk_idx) {
        wqe_ptrs[0] = troce_ibgda_get_wqe_ptr(qp, my_wqe_idx);
        wqe_ptrs[1] = troce_ibgda_get_wqe_ptr(qp, my_wqe_idx + 1);

        switch (channel_op) {
            case NVSHMEMI_OP_PUT: {
                {
                    troce_ibgda_write_rdma_wqe(qp, my_laddr, my_lkey, my_raddr, my_rkey,
                                               my_transfer_size, my_wqe_idx, need_cqe, wqe_ptrs,
                                               true);
                }
                break;
            }
            case NVSHMEMI_OP_GET:
                {
                    troce_ibgda_write_rdma_wqe(qp, my_laddr, my_lkey, my_raddr, my_rkey,
                                               my_transfer_size, my_wqe_idx, need_cqe, wqe_ptrs,
                                               false);
                }
                break;
            default:
#ifdef NVSHMEM_IBGDA_DEBUG
                printf("Unsupported channel_op.\n");
#endif
                assert(0);
        }
    }

    nvshmemi_threadgroup_sync<NVSHMEMI_THREADGROUP_WARP>();

    if (my_tid == chunk_idx - 1) {
        {

        }

        // Require membar.sys to push data buffer to the point of consistency.
        if (channel_op == NVSHMEMI_OP_PUT && is_data_buf_in_sysmem) __threadfence_system();

        if (channel_op == NVSHMEMI_OP_GET)
            ibgda_update_get_head(qp, base_wqe_idx + num_wqes);

        if (is_qp_shared_among_ctas)
            ibgda_submit_requests<true>(qp, base_wqe_idx, num_wqes);
        else
            ibgda_submit_requests<false>(qp, base_wqe_idx, num_wqes);

        if (!nbi) {
            // Wait for the submitted RC requests.
            troce_ibgda_quiet_with_cst(qp);
        }
    }
}

template <threadgroup_t SCOPE, nvshmemi_op_t channel_op, bool nbi>
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void troce_ibgda_rma(
    uint64_t req_rptr, uint64_t req_lptr, size_t bytes, int dst_pe, int proxy_pe,
    nvshmemx_qp_handle_t qp_index = NVSHMEMX_QP_DEFAULT) {
    troce_ibgda_issue_rma<SCOPE, channel_op, nbi>(
        req_rptr, req_lptr, bytes, dst_pe, proxy_pe, qp_index);
    nvshmemi_threadgroup_sync<SCOPE>();
}

/**
 * RMA P base
 */
static_assert(NVSHMEMI_IBGDA_MIN_QP_DEPTH >= 64,
              "static_assert(NVSHMEMI_IBGDA_MIN_QP_DEPTH >= 64) failed");
template <typename T, bool is_full_warp, bool can_combine_data>
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void troce_nvshmemi_ibgda_rma_p_impl(
    void *rptr, const T value, int dst_pe, nvshmemx_qp_handle_t qp_index = NVSHMEMX_QP_DEFAULT) {
    static_assert((can_combine_data && is_full_warp) || (!can_combine_data),
                  "can_combine_data check 1 failed.\n");

    int my_tid;
    int tg_size;
    int proxy_pe = ibgda_get_proxy_pe(dst_pe);
    int is_qp_shared_among_ctas;
    nvshmemi_ibgda_device_qp_t *qp;

    if (is_full_warp) {
        my_tid = nvshmemi_thread_id_in_threadgroup<NVSHMEMI_THREADGROUP_WARP>();
        tg_size = nvshmemi_threadgroup_size<NVSHMEMI_THREADGROUP_WARP>();
        if (my_tid == 0) {
            qp = ibgda_get_qp(proxy_pe, (bool *)&is_qp_shared_among_ctas, qp_index);
        }
        qp = (nvshmemi_ibgda_device_qp_t *)__shfl_sync(IBGDA_FULL_WARP, (uintptr_t)qp, 0);
        is_qp_shared_among_ctas = __shfl_sync(IBGDA_FULL_WARP, is_qp_shared_among_ctas, 0);
    } else {
        qp = ibgda_get_qp(proxy_pe, (bool *)&is_qp_shared_among_ctas, qp_index);
        my_tid = nvshmemi_thread_id_in_threadgroup<NVSHMEMI_THREADGROUP_THREAD>();
        tg_size = nvshmemi_threadgroup_size<NVSHMEMI_THREADGROUP_THREAD>();
    }

    const bool combine_data_allowed = can_combine_data;

    __be32 rkey;
    uint64_t raddr;
    size_t rchunk_size;
    ibgda_get_raddr_rkey((uint64_t)rptr, dst_pe, proxy_pe, &raddr, &rkey, &rchunk_size,
                         qp->dev_idx);

    // With proper alignment (requirement of NVSHMEM), one element cannot span multiple chunks.
    assert(rchunk_size >= sizeof(T));

    int num_wqes_per_cmd;
    int num_wqes;

    if (combine_data_allowed) {
        {
            num_wqes_per_cmd = troce_ibgda_get_num_wqes_in_inl_combine_warp<T>();
        }
        num_wqes = num_wqes_per_cmd;
    } else {
        num_wqes_per_cmd = 1;
        num_wqes = num_wqes_per_cmd * tg_size;
    }

    uint64_t base_wqe_idx;

    if (my_tid == 0) {
        base_wqe_idx = ibgda_reserve_wqe_slots(qp, num_wqes, is_qp_shared_among_ctas);
    }

    if (is_full_warp) {
        base_wqe_idx = __shfl_sync(IBGDA_FULL_WARP, base_wqe_idx, 0);
    }

    // Generate CQE only if we create the last WQE in the group.
    bool signal_completion =
        ((my_tid == tg_size - 1)) ? true : false;

    uint64_t my_wqe_idx =
        combine_data_allowed ? base_wqe_idx : base_wqe_idx + (my_tid * num_wqes_per_cmd);

    void *wqe_ptrs[8];
#pragma unroll
    for (int i = 0; i < 8; ++i) {
        wqe_ptrs[i] = troce_ibgda_get_wqe_ptr(qp, my_wqe_idx + i);
    }

    {
        if (combine_data_allowed)
            troce_ibgda_write_rdma_write_inl_wqe_combine_warp<T>(qp, value, raddr, rkey, my_wqe_idx,
                                                                 my_tid, wqe_ptrs);
        else
            troce_ibgda_write_rdma_write_inl_wqe(qp, &value, raddr, rkey, sizeof(T), my_wqe_idx,
                                                 signal_completion, wqe_ptrs);
    }

    if (is_full_warp) nvshmemi_threadgroup_sync<NVSHMEMI_THREADGROUP_WARP>();

    if (my_tid == tg_size - 1) {

        if (is_qp_shared_among_ctas)
            ibgda_submit_requests<true>(qp, base_wqe_idx, num_wqes);
        else
            ibgda_submit_requests<false>(qp, base_wqe_idx, num_wqes);
    }

    if (is_full_warp) nvshmemi_threadgroup_sync<NVSHMEMI_THREADGROUP_WARP>();
}

template <typename T>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void troce_nvshmemi_ibgda_rma_p(
    void *rptr, const T value, int dst_pe, nvshmemx_qp_handle_t qp_index = NVSHMEMX_QP_DEFAULT) {

    unsigned int amask = __activemask();
    bool can_combine_data = false;
    int pred_contiguous = 0;
    int pred_rkey = 0;
    int my_tid;

#ifndef __clang_llvm_bitcode_lib__
    int proxy_pe = ibgda_get_proxy_pe(dst_pe);
    if (ibgda_can_coalesce_warp_pe(amask, proxy_pe)) {
        /* TODO: Adding multi-dev support could have caused a regression with coalescing. */
        __be32 rkey;
        uint64_t raddr;
        size_t rchunk_size;
        ibgda_get_raddr_rkey((uint64_t)rptr, dst_pe, proxy_pe, &raddr, &rkey, &rchunk_size, 0);
        my_tid = nvshmemi_thread_id_in_threadgroup<NVSHMEMI_THREADGROUP_WARP>();
        __match_all_sync(IBGDA_FULL_WARP, (uintptr_t)(rptr) - (my_tid * sizeof(T)),
                         &pred_contiguous);
        __match_all_sync(IBGDA_FULL_WARP, rkey, &pred_rkey);
        can_combine_data = pred_contiguous && pred_rkey;
        if (can_combine_data) {
            {
                troce_nvshmemi_ibgda_rma_p_impl<T, true, true>(rptr, value, dst_pe, qp_index);
            }
        } else {
            troce_nvshmemi_ibgda_rma_p_impl<T, true, false>(rptr, value, dst_pe, qp_index);
        }
    } else
#endif
    {
        {
            troce_nvshmemi_ibgda_rma_p_impl<T, false, false>(rptr, value, dst_pe, qp_index);
        }
    }
}

/**
 * RMA G base
 */
template <typename T>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE T troce_nvshmemi_ibgda_rma_g_impl(
    void *rptr, int dst_pe, int proxy_pe, nvshmemx_qp_handle_t qp_index = NVSHMEMX_QP_DEFAULT) {
    unsigned int amask = __activemask();
    int my_tid;
    int tg_size;

    uint64_t base_wqe_idx;
    uint64_t base_ibuf_idx;

    T ret;

    int is_qp_shared_among_ctas;
    nvshmemi_ibgda_device_qp_t *qp;

    __be32 rkey;
    uint64_t raddr;
    size_t rchunk_size;

#ifndef __clang_llvm_bitcode_lib__
    bool can_coalesce_warp = ibgda_can_coalesce_warp_pe(amask, proxy_pe);
#else
    bool can_coalesce_warp = false;
#endif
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
        ibgda_get_raddr_rkey((uint64_t)rptr, dst_pe, proxy_pe, &raddr, &rkey, &rchunk_size,
                             qp->dev_idx);

        __match_all_sync(IBGDA_FULL_WARP, (uintptr_t)(rptr) - (my_tid * sizeof(T)),
                         &pred_contiguous);
        __match_all_sync(IBGDA_FULL_WARP, rkey, &pred_rkey);
        can_combine_data = (pred_contiguous && pred_rkey);
    } else {
        my_tid = nvshmemi_thread_id_in_threadgroup<NVSHMEMI_THREADGROUP_THREAD>();
        tg_size = nvshmemi_threadgroup_size<NVSHMEMI_THREADGROUP_THREAD>();
        qp = ibgda_get_qp(proxy_pe, (bool *)&is_qp_shared_among_ctas, qp_index);
        ibgda_get_raddr_rkey((uint64_t)rptr, dst_pe, proxy_pe, &raddr, &rkey, &rchunk_size,
                             qp->dev_idx);
    }

    int num_wqes_per_cmd = 1;

    int num_wqes = (can_combine_data ? num_wqes_per_cmd : num_wqes_per_cmd * tg_size);

    int num_ibuf_slots = can_coalesce_warp ? 1 : tg_size;

    if (my_tid == 0) {
        base_ibuf_idx = ibgda_reserve_ibuf_slots(qp, num_ibuf_slots);
        base_wqe_idx = ibgda_reserve_wqe_slots(qp, num_wqes, is_qp_shared_among_ctas);
    }

    if (can_coalesce_warp) {
        base_wqe_idx = __shfl_sync(amask, base_wqe_idx, 0);
        base_ibuf_idx = __shfl_sync(amask, base_ibuf_idx, 0);
    }

    uint64_t my_wqe_idx =
        can_combine_data ? base_wqe_idx : base_wqe_idx + (my_tid * num_wqes_per_cmd);
    uint64_t my_ibuf_idx = can_coalesce_warp ? base_ibuf_idx : base_ibuf_idx + my_tid;

    void *wqe_ptrs[2];
    wqe_ptrs[0] = troce_ibgda_get_wqe_ptr(qp, my_wqe_idx);
    wqe_ptrs[1] = troce_ibgda_get_wqe_ptr(qp, my_wqe_idx + 1);

    uint64_t laddr =
        ibgda_get_ibuf_addr(qp, my_ibuf_idx) + (can_coalesce_warp ? my_tid * sizeof(T) : 0);
    __be32 lkey = qp->ibuf.lkey;

    bool need_cqe = ((can_combine_data && (my_tid == 0)) ||
                                              (!can_combine_data && (my_tid == tg_size - 1)));
    bool signal_completion = need_cqe ? true : false;

    {
        if (!can_combine_data) {
            troce_ibgda_write_rdma_wqe(qp, laddr, lkey, raddr, rkey, sizeof(T), my_wqe_idx,
                                       need_cqe, wqe_ptrs, false);
        } else if (my_tid == 0) {
            troce_ibgda_write_rdma_wqe(qp, laddr, lkey, raddr, rkey, sizeof(T) * tg_size,
                                       my_wqe_idx, need_cqe, wqe_ptrs, false);
        }
    }

    if (can_coalesce_warp) nvshmemi_threadgroup_sync<NVSHMEMI_THREADGROUP_WARP>();

    if (signal_completion) {
        ibgda_update_get_head(qp, base_wqe_idx + num_wqes);
        if (is_qp_shared_among_ctas)
            ibgda_submit_requests<true>(qp, base_wqe_idx, num_wqes);
        else
            ibgda_submit_requests<false>(qp, base_wqe_idx, num_wqes);

        troce_ibgda_quiet_with_cst(qp);
    }

    if (can_coalesce_warp) nvshmemi_threadgroup_sync<NVSHMEMI_THREADGROUP_WARP>();

    ret = READ_ONCE(*(T *)laddr);

    if (can_coalesce_warp) nvshmemi_threadgroup_sync<NVSHMEMI_THREADGROUP_WARP>();

    if (my_tid == tg_size - 1) ibgda_release_ibuf(qp, base_ibuf_idx, num_ibuf_slots);

    if (can_coalesce_warp) nvshmemi_threadgroup_sync<NVSHMEMI_THREADGROUP_WARP>();

    return ret;
}

template <typename T>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE T
troce_nvshmemi_ibgda_rma_g(void *rptr, int dst_pe, nvshmemx_qp_handle_t qp_index = NVSHMEMX_QP_DEFAULT) {

    T ret;

    int proxy_pe = ibgda_get_proxy_pe(dst_pe);

    ret = troce_nvshmemi_ibgda_rma_g_impl<T>(rptr, dst_pe, proxy_pe, qp_index);
    return ret;
}

#ifndef __clang_llvm_bitcode_lib__
template <nvshmemi_op_t channel_op>
__device__ static __noinline__ void troce_post_nbi_warp(
    void *rptr, void *lptr, size_t bytes, int dst_pe, nvshmemx_qp_handle_t qp_index) {
    int proxy_pe = ibgda_get_proxy_pe(dst_pe);
    troce_ibgda_issue_rma<NVSHMEMI_THREADGROUP_WARP, channel_op, true>(
        (uint64_t)rptr, (uint64_t)lptr, bytes, dst_pe, proxy_pe, qp_index);
}
#endif

/**
 * RMA NBI base
 */
template <threadgroup_t SCOPE, nvshmemi_op_t channel_op>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void troce_nvshmemi_ibgda_rma_nbi(
    void *rptr, void *lptr, size_t bytes, int dst_pe,
    nvshmemx_qp_handle_t qp_index = NVSHMEMX_QP_DEFAULT) {
#ifndef __clang_llvm_bitcode_lib__
    if constexpr (SCOPE == NVSHMEMI_THREADGROUP_BLOCK)
        return ibgda_block_rma_nbi<troce_post_nbi_warp<channel_op>>(rptr, lptr, bytes, dst_pe, qp_index);
#endif

    int proxy_pe = ibgda_get_proxy_pe(dst_pe);
#ifndef __clang_llvm_bitcode_lib__
    if (SCOPE == NVSHMEMI_THREADGROUP_THREAD) {
#else
    if (nvshmemi_thread_id_in_threadgroup<SCOPE>() == 0) {
#endif
        {
            troce_ibgda_rma_thread<channel_op, true>((uint64_t)rptr, (uint64_t)lptr, bytes, dst_pe,
                                                      proxy_pe, qp_index);
        }
#ifndef __clang_llvm_bitcode_lib__
    } else {
        {
            troce_ibgda_rma<SCOPE, channel_op, true>((uint64_t)rptr, (uint64_t)lptr, bytes, dst_pe,
                                                      proxy_pe, qp_index);
        }
    }
#else
    }
    nvshmemi_threadgroup_sync<SCOPE>();
#endif
}

/**
 * RMA (blocking) base
 */
template <threadgroup_t SCOPE, nvshmemi_op_t channel_op>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void troce_nvshmemi_ibgda_rma(
    void *rptr, void *lptr, size_t bytes, int dst_pe,
    nvshmemx_qp_handle_t qp_index = NVSHMEMX_QP_DEFAULT) {

    int proxy_pe = ibgda_get_proxy_pe(dst_pe);
#ifndef __clang_llvm_bitcode_lib__
    if (SCOPE == NVSHMEMI_THREADGROUP_THREAD) {
#else
    if (nvshmemi_thread_id_in_threadgroup<SCOPE>() == 0) {
#endif
        {
            troce_ibgda_rma_thread<channel_op, false>((uint64_t)rptr, (uint64_t)lptr, bytes,
                                                       dst_pe, proxy_pe, qp_index);
        }
#ifndef __clang_llvm_bitcode_lib__
    } else {
        {
            troce_ibgda_rma<SCOPE, channel_op, false>((uint64_t)rptr, (uint64_t)lptr, bytes,
                                                       dst_pe, proxy_pe, qp_index);
        }
    }
#else
    }
    nvshmemi_threadgroup_sync<SCOPE>();
#endif
}

/**
 * AMO non-fetch base
 */
template <typename T>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void troce_nvshmemi_ibgda_amo_nonfetch_impl(
    void *rptr, const T value, int pe, nvshmemi_amo_t op,
    nvshmemx_qp_handle_t qp_index = NVSHMEMX_QP_DEFAULT) {

    unsigned int amask = __activemask();
    int my_tid;
    int tg_size;

    int is_qp_shared_among_ctas;
    nvshmemi_ibgda_device_qp_t *qp;

    __be32 rkey;
    uint64_t raddr;
    size_t rchunk_size;

#ifndef __clang_llvm_bitcode_lib__
    bool can_coalesce_warp = ibgda_can_coalesce_warp_pe(amask, pe);
#else
    bool can_coalesce_warp = false;
#endif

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

    troce_masked_atomic args;
    bool masked;
    if (!troce_ibgda_prepare_atomic<T, false>(op, value, T{}, raddr, rchunk_size, args, masked))
        return;
    int num_wqes_per_cmd = masked ? (sizeof(T) == 4 && !args.cs ? 1 : 2)
                                  : troce_ibgda_atomic_wqe_count(op);

    const bool need_additional_wqe = (num_wqes_per_cmd > 1);

    int num_wqes = num_wqes_per_cmd * tg_size + (need_additional_wqe ? 1 : 0);

    uint64_t base_wqe_idx;

    if (my_tid == 0) base_wqe_idx = ibgda_reserve_wqe_slots(qp, num_wqes, is_qp_shared_among_ctas);

    if (can_coalesce_warp) base_wqe_idx = __shfl_sync(amask, base_wqe_idx, 0);

    uint64_t my_wqe_idx = base_wqe_idx + (my_tid * num_wqes_per_cmd);

    void *wqe_ptrs[2];
    wqe_ptrs[0] = troce_ibgda_get_wqe_ptr(qp, my_wqe_idx);
    wqe_ptrs[1] = troce_ibgda_get_wqe_ptr(qp, my_wqe_idx + 1);

    bool need_cqe;
    need_cqe = !need_additional_wqe && (my_tid == tg_size - 1);
    bool signal_completion = need_cqe ? true : false;

    {
        if (!masked && num_wqes_per_cmd == 1) {
            troce_ibgda_write_set_wqe(qp, &value, raddr, rkey, sizeof(T),
                                       my_wqe_idx, need_cqe, wqe_ptrs);
        } else {
            troce_ibgda_write_atomic_wqe(qp, &value, NULL, (uint64_t)qp->ibuf.buf, qp->ibuf.lkey,
                                         raddr, rkey, sizeof(T), my_wqe_idx, op, need_cqe,
                                         wqe_ptrs, masked ? &args : nullptr);
        }
    }

    if (can_coalesce_warp) nvshmemi_threadgroup_sync<NVSHMEMI_THREADGROUP_WARP>();

    if (my_tid == tg_size - 1) {
        if (need_additional_wqe) {
            my_wqe_idx += num_wqes_per_cmd;
            wqe_ptrs[0] = troce_ibgda_get_wqe_ptr(qp, my_wqe_idx);
            {
                troce_ibgda_write_rdma_wqe(qp, (uint64_t)qp->ibuf.buf, qp->ibuf.lkey,
                                                                      raddr, rkey, 0,
                                                                      my_wqe_idx, true, wqe_ptrs);
            }
        }

        if (is_qp_shared_among_ctas)
            ibgda_submit_requests<true>(qp, base_wqe_idx, num_wqes);
        else
            ibgda_submit_requests<false>(qp, base_wqe_idx, num_wqes);
    }

    if (can_coalesce_warp) nvshmemi_threadgroup_sync<NVSHMEMI_THREADGROUP_WARP>();
}

template <typename T>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void troce_nvshmemi_ibgda_amo_nonfetch(
    void *rptr, const T value, int pe, nvshmemi_amo_t op,
    nvshmemx_qp_handle_t qp_index = NVSHMEMX_QP_DEFAULT) {

    troce_nvshmemi_ibgda_amo_nonfetch_impl<T>(rptr, value, pe, op, qp_index);
}

/**
 * AMO fetch base
 */
template <typename T>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE T
troce_nvshmemi_ibgda_amo_fetch_impl(void *rptr, const T value, const T compare, int pe, nvshmemi_amo_t op,
                              nvshmemx_qp_handle_t qp_index = NVSHMEMX_QP_DEFAULT) {
    op = troce_ibgda_fetch_op(op, value);

    unsigned int amask = __activemask();
    int my_tid;
    int tg_size;

    T ret;

    int is_qp_shared_among_ctas;
    nvshmemi_ibgda_device_qp_t *qp;

    __be32 rkey;
    uint64_t raddr;
    size_t rchunk_size;

#ifndef __clang_llvm_bitcode_lib__
    bool can_coalesce_warp = ibgda_can_coalesce_warp_pe(amask, pe);
#else
    bool can_coalesce_warp = false;
#endif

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

    troce_masked_atomic args;
    bool masked;
    if (!troce_ibgda_prepare_atomic<T, true>(op, value, compare, raddr, rchunk_size, args, masked))
        return T{};
    int num_wqes_per_cmd = masked ? (sizeof(T) == 4 && !args.cs ? 1 : 2)
                                  : troce_ibgda_atomic_wqe_count(op);

    const bool need_additional_wqe = (num_wqes_per_cmd > 1);

    int num_wqes = num_wqes_per_cmd * tg_size + (need_additional_wqe ? 1 : 0);

    uint64_t base_wqe_idx;
    uint64_t base_ibuf_idx;

    if (my_tid == 0) {
        base_ibuf_idx = ibgda_reserve_ibuf_slots(qp, tg_size);
        base_wqe_idx = ibgda_reserve_wqe_slots(qp, num_wqes, is_qp_shared_among_ctas);
    }

    if (can_coalesce_warp) {
        base_wqe_idx = __shfl_sync(amask, base_wqe_idx, 0);
        base_ibuf_idx = __shfl_sync(amask, base_ibuf_idx, 0);
    }

    uint64_t my_wqe_idx = base_wqe_idx + (my_tid * num_wqes_per_cmd);
    uint64_t my_ibuf_idx = base_ibuf_idx + my_tid;

    uint64_t laddr = ibgda_get_ibuf_addr(qp, my_ibuf_idx);
    __be32 lkey = qp->ibuf.lkey;

    void *wqe_ptrs[2];
    wqe_ptrs[0] = troce_ibgda_get_wqe_ptr(qp, my_wqe_idx);
    wqe_ptrs[1] = troce_ibgda_get_wqe_ptr(qp, my_wqe_idx + 1);

    {
        bool need_cqe = !need_additional_wqe && (my_tid == tg_size - 1);
        troce_ibgda_write_atomic_wqe(qp, &value, &compare, laddr, lkey, raddr,
                                     rkey, sizeof(T), my_wqe_idx, op, need_cqe,
                                     wqe_ptrs, masked ? &args : nullptr);
    }

    if (can_coalesce_warp) nvshmemi_threadgroup_sync<NVSHMEMI_THREADGROUP_WARP>();

    if (my_tid == tg_size - 1) {
        if (need_additional_wqe) {
            my_wqe_idx += num_wqes_per_cmd;
            wqe_ptrs[0] = troce_ibgda_get_wqe_ptr(qp, my_wqe_idx);

            {
                troce_ibgda_write_rdma_wqe(qp, (uint64_t)qp->ibuf.buf, qp->ibuf.lkey, raddr, rkey,
                                           0, my_wqe_idx, true, wqe_ptrs);
            }
        }

        ibgda_update_get_head(qp, base_wqe_idx + num_wqes);
        if (is_qp_shared_among_ctas)
            ibgda_submit_requests<true>(qp, base_wqe_idx, num_wqes);
        else
            ibgda_submit_requests<false>(qp, base_wqe_idx, num_wqes);

        troce_ibgda_quiet_with_cst(qp);
    }

    if (can_coalesce_warp) nvshmemi_threadgroup_sync<NVSHMEMI_THREADGROUP_WARP>();

    ret = READ_ONCE(*(T *)laddr);
    // TROCE masked atomics return both widths in host byte order.
    if (!masked) ret = nvshmemi_bswap32_if_4byte(ret);

    if (can_coalesce_warp) nvshmemi_threadgroup_sync<NVSHMEMI_THREADGROUP_WARP>();

    if (my_tid == tg_size - 1) ibgda_release_ibuf(qp, base_ibuf_idx, tg_size);

    if (can_coalesce_warp) nvshmemi_threadgroup_sync<NVSHMEMI_THREADGROUP_WARP>();

    return ret;
}

template <typename T>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE T
troce_nvshmemi_ibgda_amo_fetch(void *rptr, const T value, const T compare, int pe, nvshmemi_amo_t op,
                         nvshmemx_qp_handle_t qp_index = NVSHMEMX_QP_DEFAULT) {

    T ret;

    ret = troce_nvshmemi_ibgda_amo_fetch_impl<T>(rptr, value, compare, pe, op, qp_index);
    return ret;
}

template <threadgroup_t SCOPE>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void troce_nvshmemi_ibgda_fence() {
    CONSTANT_ADDRESS_SPACE nvshmemi_ibgda_device_state_t *state = ibgda_get_state();

    // Multiple QPs may target the same PE before fence.
    // We need to quiet those QPs.
    // TODO: Make it more efficient.
    uint32_t index_in_scope = nvshmemi_thread_id_in_threadgroup<SCOPE>();
    uint32_t scope_size = nvshmemi_threadgroup_size<SCOPE>();
    uint32_t nrcs = state->num_default_rc_per_pe * nvshmemi_device_state_d.npes *
                    state->num_devices_initialized;
    nvshmemi_ibgda_device_qp_t *qp;

    // As all WQEs always go to the same QP, FENCE is naturally guaranteed.
    if (unlikely(nrcs <= 1)) return;

    scope_size =
        scope_size > IBGDA_MAX_THREADS_PER_QUIET ? IBGDA_MAX_THREADS_PER_QUIET : scope_size;

    // Fence does not guarantee the completion of prior operations.
    // It is ok for GET to finish without data arrival.
    // TROCE completes reads through the RC completion queue.
    if (index_in_scope < scope_size) {

        for (uint32_t i = index_in_scope; i < nrcs; i += scope_size) {
            // RC QPs are laid out QP-major: group * npes + peer.
            qp = &state->globalmem.rcs[i];
            ibgda_quiet(qp);
        }
    }

    nvshmemi_threadgroup_sync<SCOPE>();
}

/**
 * PUT SIGNAL base
 */
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void troce_ibgda_write_signal_wqe(
    nvshmemi_ibgda_device_qp_t *qp, uint64_t signal, uint64_t raddr, __be32 rkey,
    uint16_t wqe_idx, nvshmemi_amo_t sig_op, bool need_cqe, void **out_wqes) {
    if (sig_op == NVSHMEMI_AMO_SIGNAL_SET) {
        troce_ibgda_write_set_wqe(qp, &signal, raddr, rkey, sizeof(signal), wqe_idx, need_cqe,
                                out_wqes);
    } else {
        troce_ibgda_write_atomic_wqe(qp, &signal, NULL, (uint64_t)qp->ibuf.buf, qp->ibuf.lkey,
                                   raddr, rkey, sizeof(signal), wqe_idx, sig_op, need_cqe, out_wqes);
    }
}

static_assert(NVSHMEMI_IBGDA_MIN_QP_DEPTH >= 128,
              "static_assert(NVSHMEMI_IBGDA_MIN_QP_DEPTH >= 128) failed");
template <bool is_nbi>
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void troce_nvshmemi_ibgda_put_signal_thread_impl(
    void *rptr, void *lptr, size_t bytes, void *sig_rptr, uint64_t signal, nvshmemi_amo_t sig_op,
    int pe, nvshmemx_qp_handle_t qp_index = NVSHMEMX_QP_DEFAULT) {
    nvshmemi_ibgda_device_qp_t *qp;
    size_t lchunk_size;
    size_t rchunk_size;
    size_t sig_rchunk_size;
    uint64_t sig_raddr;
    uint64_t raddr;

    unsigned int amask = __activemask();
    int my_tid = nvshmemi_thread_id_in_threadgroup<NVSHMEMI_THREADGROUP_THREAD>();
    int tg_size = nvshmemi_threadgroup_size<NVSHMEMI_THREADGROUP_THREAD>();
    __be32 lkey;
    __be32 rkey;
    __be32 sig_rkey;

#ifndef __clang_llvm_bitcode_lib__
    bool can_coalesce_warp = ibgda_can_coalesce_warp_pe(amask, pe);
#else
    bool can_coalesce_warp = false;
#endif
    bool is_qp_shared_among_ctas;
    bool is_data_buf_in_sysmem;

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
    ibgda_get_lkey((uint64_t)lptr, &lkey, &lchunk_size, &is_data_buf_in_sysmem, qp->dev_idx);
    ibgda_get_raddr_rkey((uint64_t)rptr, pe, pe, &raddr, &rkey, &rchunk_size, qp->dev_idx);
    ibgda_get_raddr_rkey((uint64_t)sig_rptr, pe, pe, &sig_raddr, &sig_rkey, &sig_rchunk_size,
                         qp->dev_idx);

    const int num_atomic_wqes_per_cmd = troce_ibgda_atomic_wqe_count(sig_op);
    const bool need_additional_wqe = (num_atomic_wqes_per_cmd > 1);
    int num_wqes;
    bool need_cqe;

    size_t transfer_size = ibgda_cal_transfer_size(bytes, lchunk_size, rchunk_size);
    uint64_t base_wqe_idx;
    uint64_t my_wqe_idx;

    if (transfer_size == bytes) {
        int num_rdma_write_wqes_per_cmd = 1;

        int num_wqes_per_cmd = num_rdma_write_wqes_per_cmd + num_atomic_wqes_per_cmd;
        num_wqes = num_wqes_per_cmd * tg_size + (need_additional_wqe ? 1 : 0);

        if (my_tid == 0) {
            base_wqe_idx = ibgda_reserve_wqe_slots(qp, num_wqes, is_qp_shared_among_ctas);
        }

        if (can_coalesce_warp) {
            base_wqe_idx = __shfl_sync(IBGDA_FULL_WARP, base_wqe_idx, 0);
        }
        my_wqe_idx = base_wqe_idx + (my_tid * num_wqes_per_cmd);

        void *wqe_ptrs[4];
        wqe_ptrs[0] = troce_ibgda_get_wqe_ptr(qp, my_wqe_idx);
        wqe_ptrs[1] = troce_ibgda_get_wqe_ptr(qp, my_wqe_idx + 1);
        wqe_ptrs[2] = troce_ibgda_get_wqe_ptr(qp, my_wqe_idx + 2);
        wqe_ptrs[3] = troce_ibgda_get_wqe_ptr(qp, my_wqe_idx + 3);

        troce_ibgda_write_rdma_wqe(qp, (uint64_t)lptr, lkey, raddr, rkey, bytes, my_wqe_idx,
                                 false, wqe_ptrs);

        need_cqe = !need_additional_wqe && (my_tid == tg_size - 1);

        troce_ibgda_write_signal_wqe(qp, signal, sig_raddr, sig_rkey,
                                     my_wqe_idx + num_rdma_write_wqes_per_cmd, sig_op, need_cqe,
                                     &wqe_ptrs[num_rdma_write_wqes_per_cmd]);

        if (my_tid == tg_size - 1) {
            if (need_additional_wqe) {
                my_wqe_idx += num_wqes_per_cmd;
                wqe_ptrs[0] = troce_ibgda_get_wqe_ptr(qp, my_wqe_idx);
                troce_ibgda_write_rdma_wqe(qp, (uint64_t)qp->ibuf.buf, qp->ibuf.lkey, sig_raddr,
                                         sig_rkey, 0, my_wqe_idx, true, wqe_ptrs);
            }

            // Require membar.sys to push data buffer to the point of consistency.
            if (is_data_buf_in_sysmem) __threadfence_system();
            if (is_qp_shared_among_ctas)
                ibgda_submit_requests<true>(qp, base_wqe_idx, num_wqes);
            else
                ibgda_submit_requests<false>(qp, base_wqe_idx, num_wqes);

            if (!is_nbi) {
                ibgda_quiet(qp);
            }
        }
    } else {
        troce_ibgda_rma_thread<NVSHMEMI_OP_PUT, true>(
            (uintptr_t)rptr, (uintptr_t)lptr, bytes, pe, pe, qp_index);

        num_wqes = num_atomic_wqes_per_cmd + (need_additional_wqe ? 1 : 0);

        base_wqe_idx = ibgda_reserve_wqe_slots(qp, num_wqes, is_qp_shared_among_ctas);
        my_wqe_idx = base_wqe_idx;

        void *wqe_ptrs[2];
        wqe_ptrs[0] = troce_ibgda_get_wqe_ptr(qp, my_wqe_idx);
        wqe_ptrs[1] = troce_ibgda_get_wqe_ptr(qp, my_wqe_idx + 1);

        need_cqe = !need_additional_wqe;

        troce_ibgda_write_signal_wqe(qp, signal, sig_raddr, sig_rkey, my_wqe_idx, sig_op,
                                     need_cqe, wqe_ptrs);

        if (need_additional_wqe) {
            my_wqe_idx += num_atomic_wqes_per_cmd;
            wqe_ptrs[0] = troce_ibgda_get_wqe_ptr(qp, my_wqe_idx);
            troce_ibgda_write_rdma_wqe(qp, (uint64_t)qp->ibuf.buf, qp->ibuf.lkey, sig_raddr,
                                     sig_rkey, 0, my_wqe_idx, true, wqe_ptrs);
        }

        if (is_qp_shared_among_ctas)
            ibgda_submit_requests<true>(qp, base_wqe_idx, num_wqes);
        else
            ibgda_submit_requests<false>(qp, base_wqe_idx, num_wqes);

        if (!is_nbi) {
            ibgda_quiet(qp);
        }
    }
}

/**
 * PUT SIGNAL base
 */
static_assert(NVSHMEMI_IBGDA_MIN_QP_DEPTH >= 64,
              "static_assert(NVSHMEMI_IBGDA_MIN_QP_DEPTH >= 64) failed");
template <threadgroup_t SCOPE, bool is_nbi>
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void troce_nvshmemi_ibgda_put_signal_impl(
    void *req_rptr, void *req_lptr, size_t bytes, void *sig_rptr, uint64_t signal,
    nvshmemi_amo_t sig_op, int pe, nvshmemx_qp_handle_t qp_index = NVSHMEMX_QP_DEFAULT) {
    assert(SCOPE == NVSHMEMI_THREADGROUP_WARP || SCOPE == NVSHMEMI_THREADGROUP_BLOCK);

    // Use only warp 0
    int my_tid = nvshmemi_thread_id_in_threadgroup<SCOPE>();
    int tg_size = nvshmemi_threadgroup_size<NVSHMEMI_THREADGROUP_WARP>();

    int is_qp_shared_among_ctas;
    nvshmemi_ibgda_device_qp_t *qp;

    int num_rdma_write_wqes_per_cmd;
    int num_atomic_wqes_per_cmd;
    bool need_additional_wqe;

    int num_wqes;

    uint64_t base_wqe_idx;
    uint64_t my_wqe_idx;

    void *wqe_ptrs[2];

    size_t remaining_size = bytes;

    size_t transfer_size;
    size_t my_transfer_size = 0;

    uint64_t rptr = (uint64_t)req_rptr;
    uint64_t lptr = (uint64_t)req_lptr;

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

    // Not warp 0, wait at the exit.
    if (my_tid >= tg_size) {
        goto out;
    }

    my_tid = nvshmemi_thread_id_in_threadgroup<NVSHMEMI_THREADGROUP_WARP>();

    if (my_tid == 0) {
        qp = ibgda_get_qp(pe, (bool *)&is_qp_shared_among_ctas, qp_index);
    }
    qp = (nvshmemi_ibgda_device_qp_t *)__shfl_sync(IBGDA_FULL_WARP, (uintptr_t)qp, 0);
    is_qp_shared_among_ctas = __shfl_sync(IBGDA_FULL_WARP, is_qp_shared_among_ctas, 0);

    num_rdma_write_wqes_per_cmd = 1;

    num_atomic_wqes_per_cmd = troce_ibgda_atomic_wqe_count(sig_op);

    need_additional_wqe = (num_atomic_wqes_per_cmd > 1);

    // Calculate how many chunks we need to send.
    while (remaining_size > 0) {
        ibgda_get_lkey(lptr, &lkey, &lchunk_size, &is_data_buf_in_sysmem, qp->dev_idx);
        ibgda_get_raddr_rkey(rptr, pe, pe, &raddr, &rkey, &rchunk_size, qp->dev_idx);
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

    // Too many chunks. Use troce_nvshmemi_ibgda_put_signal_thread_impl to handle it instead.
    // Note that we need one thread to handle amo.
    if (unlikely(chunk_idx > tg_size - 1)) {
        if (my_tid == 0) {
            troce_nvshmemi_ibgda_put_signal_thread_impl<is_nbi>(
                req_rptr, req_lptr, bytes, sig_rptr, signal, sig_op, pe, qp_index);
        }
        goto out;
    }

    num_wqes = num_rdma_write_wqes_per_cmd * chunk_idx + num_atomic_wqes_per_cmd +
               (need_additional_wqe ? 1 : 0);

    if (my_tid == 0) {
        base_wqe_idx = ibgda_reserve_wqe_slots(qp, num_wqes, is_qp_shared_among_ctas);
    }

    base_wqe_idx = __shfl_sync(IBGDA_FULL_WARP, base_wqe_idx, 0);
    my_wqe_idx = base_wqe_idx + (my_tid * num_rdma_write_wqes_per_cmd);

    wqe_ptrs[0] = troce_ibgda_get_wqe_ptr(qp, my_wqe_idx);
    wqe_ptrs[1] = troce_ibgda_get_wqe_ptr(qp, my_wqe_idx + 1);

    if (my_tid < chunk_idx) {
        troce_ibgda_write_rdma_wqe(qp, my_laddr, my_lkey, my_raddr, my_rkey, my_transfer_size,
                                 my_wqe_idx, false, wqe_ptrs);
    } else if (my_tid == chunk_idx) {
        __be32 sig_rkey;
        uint64_t sig_raddr;
        size_t sig_rchunk_size;
        ibgda_get_raddr_rkey((uint64_t)sig_rptr, pe, pe, &sig_raddr, &sig_rkey, &sig_rchunk_size,
                             qp->dev_idx);

        bool need_cqe = !need_additional_wqe;

        troce_ibgda_write_signal_wqe(qp, signal, sig_raddr, sig_rkey, my_wqe_idx, sig_op,
                                     need_cqe, wqe_ptrs);

        if (need_additional_wqe) {
            my_wqe_idx += num_atomic_wqes_per_cmd;
            wqe_ptrs[0] = troce_ibgda_get_wqe_ptr(qp, my_wqe_idx);
            troce_ibgda_write_rdma_wqe(qp, (uint64_t)qp->ibuf.buf, qp->ibuf.lkey, sig_raddr,
                                     sig_rkey, 0, my_wqe_idx, true, wqe_ptrs);
        }
    }

    nvshmemi_threadgroup_sync<NVSHMEMI_THREADGROUP_WARP>();

    if (my_tid == chunk_idx) {
        // Require membar.sys to push data buffer to the point of consistency.
        if (is_data_buf_in_sysmem) __threadfence_system();

        if (is_qp_shared_among_ctas)
            ibgda_submit_requests<true>(qp, base_wqe_idx, num_wqes);
        else
            ibgda_submit_requests<false>(qp, base_wqe_idx, num_wqes);

        if (!is_nbi) {
            ibgda_quiet(qp);
        }
    }

out:
    nvshmemi_threadgroup_sync<SCOPE>();
}

template <threadgroup_t SCOPE>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void troce_nvshmemi_ibgda_put_signal(
    void *rptr, void *lptr, size_t bytes, void *sig_rptr, uint64_t signal, nvshmemi_amo_t sig_op,
    int pe, bool is_nbi, nvshmemx_qp_handle_t qp_index = NVSHMEMX_QP_DEFAULT) {
    if (unlikely(sig_op != NVSHMEMI_AMO_SIGNAL_SET && sig_op != NVSHMEMI_AMO_SIGNAL_ADD)) {
        troce_ibgda_unsupported_atomic(sig_op, sizeof(signal), false, false);
        return;
    }
#ifndef __clang_llvm_bitcode_lib__
    if (SCOPE == NVSHMEMI_THREADGROUP_THREAD) {
#else
    if (nvshmemi_thread_id_in_threadgroup<SCOPE>() == 0) {
#endif
        if (is_nbi)
            troce_nvshmemi_ibgda_put_signal_thread_impl<true>(rptr, lptr, bytes, sig_rptr, signal,
                                                            sig_op, pe, qp_index);
        else
            troce_nvshmemi_ibgda_put_signal_thread_impl<false>(rptr, lptr, bytes, sig_rptr, signal,
                                                             sig_op, pe, qp_index);
    }
#ifndef __clang_llvm_bitcode_lib__
    else {
        if (is_nbi)
            troce_nvshmemi_ibgda_put_signal_impl<SCOPE, true>(rptr, lptr, bytes, sig_rptr, signal,
                                                           sig_op, pe, qp_index);
        else
            troce_nvshmemi_ibgda_put_signal_impl<SCOPE, false>(rptr, lptr, bytes, sig_rptr, signal,
                                                            sig_op, pe, qp_index);
    }
#endif
}

__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void troce_nvshmemi_ibgda_enforce_consistency_at_target(
    bool use_membar) {
    CONSTANT_ADDRESS_SPACE nvshmemi_ibgda_device_state_t *state = ibgda_get_state();

    if (!state->may_skip_cst) {
        // Initial RC groups are device-major. One self QP per NIC also
        // covers writes received through dynamically created QP groups.
        int npes = nvshmemi_device_state_d.npes;
        for (int i = 0; i < state->num_devices_initialized; ++i) {
            int group = i * state->num_default_rc_per_pe;
            nvshmemi_ibgda_device_qp_t *qp =
                &state->globalmem.rcs[group * npes + nvshmemi_device_state_d.mype];
            troce_ibgda_cst(qp);
        }
    }

    if (use_membar) __threadfence_system();
}

#endif /* _NVSHMEMI_IBGDA_DEVICE_TROCE_H_ */
