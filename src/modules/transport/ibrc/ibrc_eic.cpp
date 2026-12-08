/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 * See LICENSE.txt for more license information
 */

#include "ibrc_nic_ops.h"
#include "transport_ib_common.h"

#if __has_include(<infiniband/fic2dv.h>)
#include <infiniband/fic2dv.h>
#else
#define EIC_DISABLE_PATH0 (1u << 25)
#define EIC_DISABLE_PATH1 (1u << 26)
#define EIC_DISABLE_PATH2 (1u << 27)
#define EIC_DISABLE_PATH3 (1u << 28)
#endif

static int eic_reg_mem_handle(const struct ibrc_mem_registration_context *context,
                              void *buf, size_t length,
                              struct nvshmemt_ib_common_mem_handle *handle) {
    const int access_flags =
        IBV_ACCESS_LOCAL_WRITE | IBV_ACCESS_REMOTE_WRITE | IBV_ACCESS_REMOTE_READ;

    if (!context) return NVSHMEMX_ERROR_INVALID_VALUE;

    return nvshmemt_ib_common_reg_mem_handle_ex(
        context->ftable, context->pd, (nvshmem_mem_handle_t *)handle, buf, length,
        context->local_only, context->dmabuf_support, context->hggc_ftable, context->log_level,
        context->relaxed_ordering, context->alias_va_ptr, access_flags);
}

static int eic_get_pci_path(struct ibv_device *dev, struct ibv_context *context,
                            const struct nvshmemt_ibv_function_table *ftable, char **pci_path,
                            bool *data_direct, int log_level) {
    (void)context;
    (void)ftable;
    if (!dev || !pci_path || !data_direct) return NVSHMEMX_ERROR_INVALID_VALUE;
    *data_direct = false;
    return nvshmemt_ib_iface_get_pci_path(dev->name, pci_path, log_level);
}

static int eic_ftable_init(int log_level, bool disable_data_direct) {
    (void)log_level;
    (void)disable_data_direct;
    return 0;
}

static void eic_ftable_fini(void) {}

static uint32_t eic_ep_hint_to_send_flags(uint8_t ep_hint) {
    if (ep_hint == 1)
        return EIC_DISABLE_PATH1 | EIC_DISABLE_PATH2 | EIC_DISABLE_PATH3;
    if (ep_hint == 2)
        return EIC_DISABLE_PATH0 | EIC_DISABLE_PATH2 | EIC_DISABLE_PATH3;
    return 0;
}

static int eic_cq_size(int) {
    return 8192;
}

static uint32_t eic_send_flags_for_hint(uint8_t ep_hint) {
    switch (ep_hint) {
        case 1: return EIC_DISABLE_PATH1 | EIC_DISABLE_PATH2 | EIC_DISABLE_PATH3;
        case 2: return EIC_DISABLE_PATH0 | EIC_DISABLE_PATH2 | EIC_DISABLE_PATH3;
        default: return 0;
    }
}

const struct ibrc_nic_ops *ibrc_get_eic_ops() {
    static const struct ibrc_nic_ops ops = {
        NIC_PROVIDER_EIC, eic_cq_size, eic_send_flags_for_hint, nullptr, nullptr, nullptr,
        false, false, true, true, 96, 1ULL << 26, NIC_PROVIDER_EIC_MAX_REG_MR_LENGTH,
        true,
        eic_reg_mem_handle, eic_get_pci_path, eic_ftable_init, eic_ftable_fini,
        true, 20, true, true
    };
    return &ops;
}
