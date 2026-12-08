/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 * See LICENSE.txt for more license information
 */

#include "ibrc_nic_ops.h"
#include "transport_mlx5_common.h"

#include <errno.h>

static struct nvshmemt_mlx5dv_function_table mlx5dv_ftable;
static void *mlx5dv_handle;

static int mlx5_reg_mem_handle(const struct ibrc_mem_registration_context *context,
                               void *buf, size_t length,
                               struct nvshmemt_ib_common_mem_handle *handle) {
    const int access_flags = IBV_ACCESS_LOCAL_WRITE | IBV_ACCESS_REMOTE_WRITE |
                             IBV_ACCESS_REMOTE_READ | IBV_ACCESS_REMOTE_ATOMIC;

    if (!context) return NVSHMEMX_ERROR_INVALID_VALUE;

    return nvshmemt_mlx5_reg_mem_handle_ex(context->ftable,
#ifdef NVSHMEM_USE_MLX5DV
        &mlx5dv_ftable,
#else
        NULL,
#endif
        context->pd, (nvshmem_mem_handle_t *)handle, buf, length, context->local_only,
        context->dmabuf_support, context->hggc_ftable, context->log_level,
        context->relaxed_ordering, context->data_direct, context->alias_va_ptr, access_flags);
}

static int mlx5_get_pci_path(struct ibv_device *dev, struct ibv_context *context,
                             const struct nvshmemt_ibv_function_table *ftable, char **pci_path,
                             bool *data_direct, int log_level) {
    return nvshmemt_ib_iface_get_mlx_path(dev, context, pci_path, ftable,
#ifdef NVSHMEM_USE_MLX5DV
                                          &mlx5dv_ftable,
#else
                                          NULL,
#endif
                                          data_direct, log_level);
}

static int mlx5_ftable_init(int log_level, bool disable_data_direct) {
#ifdef NVSHMEM_USE_MLX5DV
    if (mlx5dv_handle) {
        nvshmemt_mlx5dv_ftable_fini(&mlx5dv_handle);
        mlx5dv_handle = NULL;
    }
    memset(&mlx5dv_ftable, 0, sizeof(mlx5dv_ftable));

    if (nvshmemt_mlx5dv_ftable_init(&mlx5dv_handle, &mlx5dv_ftable, log_level)) {
        NVSHMEMI_WARN_PRINT("Unable to dlopen libmlx5dv. Disabling directNIC and IBRC multipath features.");
        mlx5dv_handle = NULL;
        memset(&mlx5dv_ftable, 0, sizeof(mlx5dv_ftable));
    }
    if (disable_data_direct) {
        // OoO QP creation is independent of Data Direct memory registration.
        INFO(log_level, "directNIC features disabled via SAILSHMEM_DISABLE_DATA_DIRECT=1");
        mlx5dv_ftable.mlx5dv_internal_is_supported = NULL;
        mlx5dv_ftable.mlx5dv_internal_get_data_direct_sysfs_path = NULL;
        mlx5dv_ftable.mlx5dv_internal_reg_dmabuf_mr = NULL;
    }
#else
    (void)log_level;
    (void)disable_data_direct;
#endif
    return 0;
}

static void mlx5_ftable_fini(void) {
#ifdef NVSHMEM_USE_MLX5DV
    if (mlx5dv_handle) {
        nvshmemt_mlx5dv_ftable_fini(&mlx5dv_handle);
        mlx5dv_handle = NULL;
    }
    memset(&mlx5dv_ftable, 0, sizeof(mlx5dv_ftable));
#endif
}

static int mlx5_cq_size(int max_cqe) { return max_cqe; }
static uint32_t mlx5_send_flags_for_hint(uint8_t) { return 0; }

static bool mlx5_query_multi_path_support(
    struct ibv_context *context, int log_level) {
#if defined(NVSHMEM_USE_MLX5DV) && defined(HAVE_MLX5DV_OOO_DP)
    if (!mlx5dv_ftable.mlx5dv_internal_query_device ||
        !mlx5dv_ftable.mlx5dv_internal_create_qp) {
        NVSHMEMI_WARN_PRINT("IBRC: MLX5 OoO DP interfaces unavailable; using ordinary RC QPs\n");
        return false;
    }
    struct mlx5dv_context attrs = {};
    attrs.comp_mask = MLX5DV_CONTEXT_MASK_OOO_RECV_WRS;
    int status = mlx5dv_ftable.mlx5dv_internal_query_device(context, &attrs);
    if (status || !(attrs.comp_mask & MLX5DV_CONTEXT_MASK_OOO_RECV_WRS) ||
        !attrs.ooo_recv_wrs_caps.max_rc) {
        NVSHMEMI_WARN_PRINT("IBRC: MLX5 device %s lacks OoO DP for RC; using ordinary QPs\n",
                            context->device->name);
        return false;
    }
    INFO(log_level, "IBRC: MLX5 device %s supports OoO DP (max_rc=%u)",
         context->device->name, attrs.ooo_recv_wrs_caps.max_rc);
    return true;
#else
    (void)context;
    (void)log_level;
    NVSHMEMI_WARN_PRINT("IBRC: MLX5 OoO DP was requested but headers lack support\n");
    return false;
#endif
}

static struct ibv_qp *mlx5_create_multi_path_qp(
    struct ibv_pd *pd, const struct ibv_qp_init_attr *attr,
    int log_level) {
#if defined(NVSHMEM_USE_MLX5DV) && defined(HAVE_MLX5DV_OOO_DP)
    (void)log_level;
    if (!mlx5dv_ftable.mlx5dv_internal_create_qp) return nullptr;

    struct ibv_qp_init_attr_ex attr_ex = {};
    attr_ex.qp_context = attr->qp_context;
    attr_ex.send_cq = attr->send_cq;
    attr_ex.recv_cq = attr->recv_cq;
    attr_ex.srq = attr->srq;
    attr_ex.cap = attr->cap;
    attr_ex.qp_type = attr->qp_type;
    attr_ex.sq_sig_all = attr->sq_sig_all;
    attr_ex.pd = pd;
    attr_ex.comp_mask = IBV_QP_INIT_ATTR_PD;

    struct mlx5dv_qp_init_attr mlx5_attr = {};
    mlx5_attr.comp_mask = MLX5DV_QP_INIT_ATTR_MASK_QP_CREATE_FLAGS;
    mlx5_attr.create_flags = MLX5DV_QP_CREATE_OOO_DP |
                             MLX5DV_QP_CREATE_DISABLE_SCATTER_TO_CQE;
    struct ibv_qp *qp = mlx5dv_ftable.mlx5dv_internal_create_qp(
        pd->context, &attr_ex, &mlx5_attr);
    if (!qp) {
        NVSHMEMI_WARN_PRINT("IBRC: mlx5dv_create_qp(OOO_DP) failed on %s (errno=%d); "
                            "using ordinary RC QP\n", pd->context->device->name, errno);
    }
    return qp;
#else
    (void)pd;
    (void)attr;
    (void)log_level;
    return nullptr;
#endif
}

const struct ibrc_nic_ops *ibrc_get_mlx5_ops() {
    static const struct ibrc_nic_ops ops = {
        NIC_PROVIDER_MLX5, mlx5_cq_size, mlx5_send_flags_for_hint, nullptr,
        mlx5_query_multi_path_support, mlx5_create_multi_path_qp,
        true, true, false, false, 128, 1ULL << 30, 0, false,
        mlx5_reg_mem_handle, mlx5_get_pci_path, mlx5_ftable_init, mlx5_ftable_fini,
        false, -1, false, false
    };
    return &ops;
}
