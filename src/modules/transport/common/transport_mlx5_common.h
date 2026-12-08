/*
 * Copyright (c) 2022, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef _TRANSPORT_MLX5_COMMON_H
#define _TRANSPORT_MLX5_COMMON_H

#include <stdint.h>  // IWYU pragma: keep
// IWYU pragma: no_include <bits/stdint-uintn.h>

#include "transport_ib_common.h"

#ifdef NVSHMEM_USE_MLX5DV
#include <infiniband/mlx5dv.h>
#ifndef MLX5DV_REG_DMABUF_ACCESS_DATA_DIRECT
#define MLX5DV_REG_DMABUF_ACCESS_DATA_DIRECT 1
#endif
// MLX5DV Library versioning
#define MLX5DV_VERSION "MLX5_1.8"
#endif

struct mlx5dv_context;

struct nvshmemt_mlx5dv_function_table {
    bool (*mlx5dv_internal_is_supported)(struct ibv_device *device);
    int (*mlx5dv_internal_get_data_direct_sysfs_path)(struct ibv_context *context, char *buf,
                                                      size_t buf_len);
    /* DMA-BUF support */
    struct ibv_mr *(*mlx5dv_internal_reg_dmabuf_mr)(struct ibv_pd *pd, uint64_t offset,
                                                    size_t length, uint64_t iova, int fd,
                                                    int access, int mlx5_access);
    /* DEVX functions - loaded via dlopen for runtime decoupling from libmlx5 */
    struct mlx5dv_devx_umem *(*mlx5dv_internal_devx_umem_reg_ex)(
        struct ibv_context *context, struct mlx5dv_devx_umem_in *umem_in);
    struct mlx5dv_devx_umem *(*mlx5dv_internal_devx_umem_reg)(struct ibv_context *context,
                                                              void *addr, size_t size,
                                                              uint32_t access);
    int (*mlx5dv_internal_devx_umem_dereg)(struct mlx5dv_devx_umem *umem);
    int (*mlx5dv_internal_devx_query_eqn)(struct ibv_context *context, uint32_t eqn,
                                          uint32_t *rsvd);
    struct mlx5dv_devx_uar *(*mlx5dv_internal_devx_alloc_uar)(struct ibv_context *context,
                                                              int flags);
    void (*mlx5dv_internal_devx_free_uar)(struct mlx5dv_devx_uar *uar);
    struct mlx5dv_devx_obj *(*mlx5dv_internal_devx_obj_create)(struct ibv_context *context,
                                                               const void *in, size_t inlen,
                                                               void *out, size_t outlen);
    int (*mlx5dv_internal_devx_obj_modify)(struct mlx5dv_devx_obj *obj, const void *in,
                                           size_t inlen, void *out, size_t outlen);
    int (*mlx5dv_internal_devx_obj_destroy)(struct mlx5dv_devx_obj *obj);
    int (*mlx5dv_internal_devx_general_cmd)(struct ibv_context *context, const void *in,
                                            size_t inlen, void *out, size_t outlen);
    int (*mlx5dv_internal_init_obj)(struct mlx5dv_obj *obj, uint64_t obj_type);
    struct ibv_qp *(*mlx5dv_internal_create_qp)(struct ibv_context *context,
                                                struct ibv_qp_init_attr_ex *qp_attr,
                                                struct mlx5dv_qp_init_attr *mlx5_qp_attr);
    int (*mlx5dv_internal_query_device)(struct ibv_context *context,
                                        struct mlx5dv_context *attrs);
};

int nvshmemt_ib_iface_get_mlx_path(ibv_device *dev, ibv_context *ctx, char **path,
                                   const struct nvshmemt_ibv_function_table *ftable,
                                   const struct nvshmemt_mlx5dv_function_table *mlx5dv_ftable,
                                   bool *is_data_direct, int log_level);
#ifdef NVSHMEM_USE_MLX5DV
int nvshmemt_mlx5dv_ftable_init(void **mlx5dv_handle, struct nvshmemt_mlx5dv_function_table *ftable,
                                int log_level);
void nvshmemt_mlx5dv_ftable_fini(void **mlx5dv_handle);
bool nvshmemt_mlx5dv_dmabuf_capable(ibv_context *context,
                                    const struct nvshmemt_ibv_function_table *ftable,
                                    const struct nvshmemt_mlx5dv_function_table *mlx5dv_ftable);
#endif

int nvshmemt_mlx5_init(void **mlx5dv_handle,
                                   struct nvshmemt_mlx5dv_function_table *mlx5dv_ftable,
                                   bool disable_data_direct, int log_level);
void nvshmemt_mlx5_fini(void **mlx5dv_handle);

int nvshmemt_mlx5_reg_mem_handle(struct nvshmemt_ibv_function_table *ftable,
                                      struct nvshmemt_mlx5dv_function_table *mlx5dv_ftable,
                                      struct ibv_pd *pd, nvshmem_mem_handle_t *mem_handle,
                                      void *buf, size_t length, bool local_only,
                                      bool dmabuf_support, struct nvshmemi_hggc_fn_table *table,
                                      int log_level, bool relaxed_ordering, bool is_data_direct,
                                      void *alias_va_ptr = NULL);

/* MLX Data Direct adapter with caller-supplied access rights. */
int nvshmemt_mlx5_reg_mem_handle_ex(
    struct nvshmemt_ibv_function_table *ftable,
    struct nvshmemt_mlx5dv_function_table *mlx5dv_ftable,
    struct ibv_pd *pd, nvshmem_mem_handle_t *mem_handle,
    void *buf, size_t length, bool local_only, bool dmabuf_support,
    struct nvshmemi_hggc_fn_table *table, int log_level,
    bool relaxed_ordering, bool is_data_direct, void *alias_va_ptr,
    int access_flags);

int nvshmemt_mlx5_discover_pci_paths(
    nvshmem_transport_t t, struct nvshmemt_ib_common_state &state, size_t device_struct_size,
    const struct nvshmemt_ibv_function_table *ftable,
    struct nvshmemt_mlx5dv_function_table *mlx5dv_ftable);


bool nvshmemt_ib_common_query_mlx5_caps(struct ibv_context *context,
                                        struct nvshmemt_mlx5dv_function_table *mlx5dv_ftable);
int nvshmemt_ib_common_query_endianness_conversion_size(
    uint32_t *endianness_mode, struct ibv_context *context,
    struct nvshmemt_mlx5dv_function_table *mlx5dv_ftable);
int nvshmemt_ib_common_check_nic_ext_atomic_support(
    struct ibv_context *context, struct nvshmemt_mlx5dv_function_table *mlx5dv_ftable);
int nvshmemt_ib_is_qpt_ooo_supported(struct ibv_context *context,
                                     struct nvshmemt_mlx5dv_function_table *mlx5dv_ftable);

/* These values are not defined on all systems.
 * However, they can be traced back to a kernel enum with
 * these values.
 */
#ifndef MLX5DV_UAR_ALLOC_TYPE_BF
#define MLX5DV_UAR_ALLOC_TYPE_BF 0x0
#endif

#ifndef MLX5DV_UAR_ALLOC_TYPE_NC
#define MLX5DV_UAR_ALLOC_TYPE_NC 0x1
#endif

enum {
    MLX5_ATOMIC_CAP_OP_SUPPORT_CAS = 0x1,
    MLX5_ATOMIC_CAP_OP_SUPPORT_FA = 0x2,
    MLX5_ATOMIC_CAP_OP_SUPPORT_MASKED_CAS = 0x4,
    MLX5_ATOMIC_CAP_OP_SUPPORT_MASKED_FA = 0x8,
};

enum {
    MLX5_ATOMIC_CAP_SIZE_SUPPORT_4B = 0x4,
    MLX5_ATOMIC_CAP_SIZE_SUPPORT_8B = 0x8,
};

#endif
