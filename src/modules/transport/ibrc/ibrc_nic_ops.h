/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 * See LICENSE.txt for more license information
 */

#ifndef SAILSHMEM_IBRC_NIC_OPS_H
#define SAILSHMEM_IBRC_NIC_OPS_H

#include <stddef.h>
#include <stdint.h>
#include "nic_provider.h"

struct ibv_context;
struct ibv_pd;
struct ibv_qp;
struct ibv_qp_init_attr;
struct ibv_send_wr;
struct ibv_sge;

/* The transport keeps its existing multi-port/QP lifecycle. Only provider
 * capabilities and the proxy send hint vary by NIC family. */
struct nvshmemt_ibv_function_table;
struct nvshmemt_ib_common_mem_handle;
struct nvshmemi_hggc_fn_table;
struct ibv_context;
struct ibv_device;
struct ibv_pd;
struct ibv_qp;
struct ibv_qp_init_attr;
struct ibv_send_wr;
struct ibv_sge;

struct ibrc_mem_registration_context {
    struct nvshmemt_ibv_function_table *ftable;
    struct nvshmemi_hggc_fn_table *hggc_ftable;
    struct ibv_pd *pd;
    bool local_only;
    bool dmabuf_support;
    bool relaxed_ordering;
    bool data_direct;
    void *alias_va_ptr;
    int log_level;
};

struct ibrc_nic_ops {
    nic_provider_type_t provider;
    int (*cq_size)(int device_max_cqe);
    uint32_t (*send_flags_for_hint)(uint8_t ep_hint);

    /* Optional provider encoding for SIGNAL and SIGNAL_SET stores up to 8 bytes. */
    void (*prepare_signal_set_wr)(struct ibv_send_wr *wr, struct ibv_sge *sge,
                                  uint64_t remote_addr, uint32_t rkey,
                                  const uint64_t *value, size_t elembytes);

    bool (*query_multi_path_support)(struct ibv_context *context,
                                     int log_level);
    struct ibv_qp *(*create_multi_path_qp)(
        struct ibv_pd *pd, const struct ibv_qp_init_attr *attr,
        int log_level);
    bool has_srq;
    bool has_remote_atomic;
    bool force_first_proxy_ep;
    bool proxy_fence_requires_quiet;
    int max_inline_size;
    size_t max_op_len;
    size_t max_reg_mr_length;
    /* Internal collective signals need prior sends on this QP to complete. */
    bool sync_signal_requires_quiet;
    int (*reg_mem_handle)(const struct ibrc_mem_registration_context *, void *, size_t,
                           struct nvshmemt_ib_common_mem_handle *);
    int (*get_pci_path)(struct ibv_device *, struct ibv_context *,
                         const struct nvshmemt_ibv_function_table *, char **, bool *, int);
    int (*ftable_init)(int log_level, bool disable_data_direct);
    void (*ftable_fini)();
    bool preallocate_initial_rq;
    /* Negative means use the common option default; explicit user values always win. */
    int default_timeout;
    /* Atomic WRs may be simulated without QP/MR REMOTE_ATOMIC access. */
    bool has_simulated_atomic;
    /* Retain one shared send CQ without capacity-based partitioning. */
    bool use_single_send_cq;
};

const struct ibrc_nic_ops *ibrc_get_mlx5_ops();
const struct ibrc_nic_ops *ibrc_get_eic_ops();
const struct ibrc_nic_ops *ibrc_get_troce_ops();

inline const struct ibrc_nic_ops *ibrc_ops_for_provider(nic_provider_type_t provider) {
    switch (provider) {
        case NIC_PROVIDER_MLX5: return ibrc_get_mlx5_ops();
        case NIC_PROVIDER_EIC: return ibrc_get_eic_ops();
        case NIC_PROVIDER_TROCE: return ibrc_get_troce_ops();
        default: return nullptr;
    }
}

#endif
