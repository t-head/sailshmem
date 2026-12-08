/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 * See LICENSE.txt for more license information
 */

#include "ibrc_nic_ops.h"
#include "transport_ib_common.h"
#include <infiniband/verbs.h>

static int troce_reg_mem_handle(const struct ibrc_mem_registration_context *context,
                                void *buf, size_t length,
                                struct nvshmemt_ib_common_mem_handle *handle) {
    const int access_flags = IBV_ACCESS_LOCAL_WRITE | IBV_ACCESS_REMOTE_WRITE |
                             IBV_ACCESS_REMOTE_READ | IBV_ACCESS_REMOTE_ATOMIC;

    if (!context) return NVSHMEMX_ERROR_INVALID_VALUE;

    return nvshmemt_ib_common_reg_mem_handle_ex(
        context->ftable, context->pd, (nvshmem_mem_handle_t *)handle, buf, length,
        context->local_only, context->dmabuf_support, context->hggc_ftable, context->log_level,
        context->relaxed_ordering, context->alias_va_ptr, access_flags);
}

static int troce_get_pci_path(struct ibv_device *dev, struct ibv_context *context,
                              const struct nvshmemt_ibv_function_table *ftable, char **pci_path,
                              bool *data_direct, int log_level) {
    (void)context;
    (void)ftable;
    if (!dev || !pci_path || !data_direct) return NVSHMEMX_ERROR_INVALID_VALUE;
    *data_direct = false;
    return nvshmemt_ib_iface_get_pci_path(dev->name, pci_path, log_level);
}

static int troce_ftable_init(int log_level, bool disable_data_direct) {
    (void)log_level;
    (void)disable_data_direct;
    return NVSHMEMX_SUCCESS;
}

static void troce_ftable_fini(void) {}

static uint32_t troce_ep_hint_to_send_flags(uint8_t ep_hint) {
    (void)ep_hint;
    return 0;
}

static int troce_cq_size(int max_cqe) { return max_cqe; }
static uint32_t troce_send_flags_for_hint(uint8_t) { return 0; }

static void troce_prepare_signal_set_wr(struct ibv_send_wr *wr, struct ibv_sge *sge,
                                        uint64_t remote_addr, uint32_t rkey,
                                        const uint64_t *value, size_t elembytes) {
    /* TROCE UMD encodes SEND_WITH_INV as an inline flush write using wr.rdma. */
    wr->opcode = IBV_WR_SEND_WITH_INV;
    wr->send_flags = IBV_SEND_SIGNALED | IBV_SEND_INLINE;
    wr->invalidate_rkey = 0;
    wr->wr.rdma.remote_addr = remote_addr;
    wr->wr.rdma.rkey = rkey;
    sge->length = elembytes;
    sge->addr = reinterpret_cast<uintptr_t>(value);
    sge->lkey = 0;
}

const struct ibrc_nic_ops *ibrc_get_troce_ops() {
    static const struct ibrc_nic_ops ops = {
        NIC_PROVIDER_TROCE, troce_cq_size, troce_send_flags_for_hint, troce_prepare_signal_set_wr,
        nullptr, nullptr, false, true, false, false, 128, 1ULL << 30, 0, false,
        troce_reg_mem_handle, troce_get_pci_path, troce_ftable_init, troce_ftable_fini,
        false, -1, false, false
    };
    return &ops;
}
