/*
 * Copyright (c) 2022, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#include <infiniband/mlx5dv.h>
#include <stdint.h>

#include "transport_mlx5_common.h"
#include "transport_common.h"
#include "transport_ib_common.h"
#include "mlx5_ifc.h"
#include <assert.h>
#include <dlfcn.h>
#include <hggc.h>
#include "nic_detect.h"
#include "non_abi/nvshmemx_error.h"

#ifdef NVSHMEM_USE_MLX5DV
static void *mlx5_lib_handle = nullptr;
#endif

static void nvshmemt_mlx5dv_ftable_clear(struct nvshmemt_mlx5dv_function_table *ftable) {
    if (ftable) {
        ftable->mlx5dv_internal_is_supported = nullptr;
        ftable->mlx5dv_internal_get_data_direct_sysfs_path = nullptr;
        ftable->mlx5dv_internal_reg_dmabuf_mr = nullptr;
        ftable->mlx5dv_internal_devx_umem_reg_ex = nullptr;
        ftable->mlx5dv_internal_devx_umem_reg = nullptr;
        ftable->mlx5dv_internal_devx_umem_dereg = nullptr;
        ftable->mlx5dv_internal_devx_query_eqn = nullptr;
        ftable->mlx5dv_internal_devx_alloc_uar = nullptr;
        ftable->mlx5dv_internal_devx_free_uar = nullptr;
        ftable->mlx5dv_internal_devx_obj_create = nullptr;
        ftable->mlx5dv_internal_devx_obj_modify = nullptr;
        ftable->mlx5dv_internal_devx_obj_destroy = nullptr;
        ftable->mlx5dv_internal_devx_general_cmd = nullptr;
        ftable->mlx5dv_internal_init_obj = nullptr;
        ftable->mlx5dv_internal_create_qp = nullptr;
        ftable->mlx5dv_internal_query_device = nullptr;
    }
}

#ifdef NVSHMEM_USE_MLX5DV
bool nvshmemt_mlx5dv_dmabuf_capable(ibv_context *context,
                                    const struct nvshmemt_ibv_function_table *ftable,
                                    const struct nvshmemt_mlx5dv_function_table *mlx5dv_ftable) {
    int status = 0;
    int dev_fail = 0;
    struct ibv_pd *pd = ftable->alloc_pd(context);
    NVSHMEMT_ERRNO_NULL_ERROR_JMP(pd, status, NVSHMEMX_ERROR_INTERNAL, out,
                                  "ibv_alloc_pd failed \n");

    if (mlx5dv_ftable->mlx5dv_internal_reg_dmabuf_mr == nullptr) {
        errno = EOPNOTSUPP;
    } else {
        mlx5dv_ftable->mlx5dv_internal_reg_dmabuf_mr(pd, 0ULL /*offset*/, 0ULL /*len*/,
                                                     0ULL /*iova*/, -1 /*fd*/, 0 /*flags*/,
                                                     0 /* mlx5 flags*/);
        // mlx5dv_reg_dmabuf_mr() will fail with EOPNOTSUPP/EPROTONOSUPPORT if not supported (EBADF
        // otherwise)
    }

    dev_fail |= (errno == EOPNOTSUPP) || (errno == EPROTONOSUPPORT);

    status = ftable->dealloc_pd(pd);
    NVSHMEMT_ERRNO_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "ibv_dealloc_pd failed \n");
    if (dev_fail) goto out;
    return true;
out:
    return false;
}
#endif

int nvshmemt_ib_iface_get_mlx_path(ibv_device *dev, ibv_context *ctx, char **path,
                                   const struct nvshmemt_ibv_function_table *ftable,
                                   const struct nvshmemt_mlx5dv_function_table *mlx5dv_ftable,
                                   bool *is_data_direct, int log_level) {
    int status;
    char device_path[MAXPATHSIZE];

    if (!dev || !path || !is_data_direct) return NVSHMEMX_ERROR_INVALID_VALUE;

    *is_data_direct = false;
#ifdef NVSHMEM_USE_MLX5DV
    if (ctx && ftable && mlx5dv_ftable && mlx5dv_ftable->mlx5dv_internal_is_supported &&
        mlx5dv_ftable->mlx5dv_internal_get_data_direct_sysfs_path &&
        mlx5dv_ftable->mlx5dv_internal_reg_dmabuf_mr &&
        mlx5dv_ftable->mlx5dv_internal_is_supported(dev)) {
        snprintf(device_path, MAXPATHSIZE, "/sys");
        if ((nvshmemt_mlx5dv_dmabuf_capable(ctx, ftable, mlx5dv_ftable)) &&
            (!mlx5dv_ftable->mlx5dv_internal_get_data_direct_sysfs_path(ctx, device_path + 4,
                                                                        MAXPATHSIZE - 4))) {
            *is_data_direct = true;
            INFO(log_level, "directNIC features supported and enabled in device %s %s", dev->name,
                 device_path);
            status = NVSHMEMX_SUCCESS;
        }
    }
#endif
    if (!*is_data_direct) {
        return nvshmemt_ib_iface_get_pci_path(dev->name, path, log_level);
    }

    *path = realpath(device_path, NULL);
    NVSHMEMI_NULL_ERROR_JMP(*path, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out, "realpath failed \n");

out:
    return status;
}

#ifdef NVSHMEM_USE_MLX5DV
static void nvshmemt_mlx5dv_ftable_fini_wrapper(void) {
    if (mlx5_lib_handle) {
        dlclose(mlx5_lib_handle);
        mlx5_lib_handle = nullptr;
    }
}
#endif

#ifdef NVSHMEM_USE_MLX5DV
int nvshmemt_mlx5dv_ftable_init(void **mlx5dv_handle, struct nvshmemt_mlx5dv_function_table *ftable,
                                int log_level) {
    if (mlx5_lib_handle != nullptr) {
        *mlx5dv_handle = mlx5_lib_handle;
    } else {
        *mlx5dv_handle = dlopen("libmlx5.so", RTLD_LAZY);
        if (*mlx5dv_handle == nullptr) {
            *mlx5dv_handle = dlopen("libmlx5.so.1", RTLD_LAZY);
        }
        if (*mlx5dv_handle == nullptr) {
            INFO(log_level, "Failed to open libmlx5.so[.1]");
            nvshmemt_mlx5dv_ftable_clear(ftable);
            return -1;
        }
        mlx5_lib_handle = *mlx5dv_handle;
        atexit(nvshmemt_mlx5dv_ftable_fini_wrapper);
    }
    LOAD_SYM_VERSION(*mlx5dv_handle, "mlx5dv_is_supported", ftable->mlx5dv_internal_is_supported,
                     MLX5DV_VERSION);
    LOAD_SYM_VERSION(*mlx5dv_handle, "mlx5dv_get_data_direct_sysfs_path",
                     ftable->mlx5dv_internal_get_data_direct_sysfs_path, "MLX5_1.25");
    LOAD_SYM_VERSION(*mlx5dv_handle, "mlx5dv_reg_dmabuf_mr", ftable->mlx5dv_internal_reg_dmabuf_mr,
                     "MLX5_1.25");

    /* DEVX functions - use dlsym (no versioned symbols) */
    LOAD_SYM(*mlx5dv_handle, "mlx5dv_devx_umem_reg_ex", ftable->mlx5dv_internal_devx_umem_reg_ex);
    LOAD_SYM(*mlx5dv_handle, "mlx5dv_devx_umem_reg", ftable->mlx5dv_internal_devx_umem_reg);
    LOAD_SYM(*mlx5dv_handle, "mlx5dv_devx_umem_dereg", ftable->mlx5dv_internal_devx_umem_dereg);
    LOAD_SYM(*mlx5dv_handle, "mlx5dv_devx_query_eqn", ftable->mlx5dv_internal_devx_query_eqn);
    LOAD_SYM(*mlx5dv_handle, "mlx5dv_devx_alloc_uar", ftable->mlx5dv_internal_devx_alloc_uar);
    LOAD_SYM(*mlx5dv_handle, "mlx5dv_devx_free_uar", ftable->mlx5dv_internal_devx_free_uar);
    LOAD_SYM(*mlx5dv_handle, "mlx5dv_devx_obj_create", ftable->mlx5dv_internal_devx_obj_create);
    LOAD_SYM(*mlx5dv_handle, "mlx5dv_devx_obj_modify", ftable->mlx5dv_internal_devx_obj_modify);
    LOAD_SYM(*mlx5dv_handle, "mlx5dv_devx_obj_destroy", ftable->mlx5dv_internal_devx_obj_destroy);
    LOAD_SYM(*mlx5dv_handle, "mlx5dv_devx_general_cmd", ftable->mlx5dv_internal_devx_general_cmd);
    LOAD_SYM(*mlx5dv_handle, "mlx5dv_init_obj", ftable->mlx5dv_internal_init_obj);
    LOAD_SYM(*mlx5dv_handle, "mlx5dv_create_qp", ftable->mlx5dv_internal_create_qp);
    LOAD_SYM_VERSION(*mlx5dv_handle, "mlx5dv_query_device",
                     ftable->mlx5dv_internal_query_device, "MLX5_1.0");

    return 0;
}
#endif

#ifdef NVSHMEM_USE_MLX5DV
void nvshmemt_mlx5dv_ftable_fini(void **mlx5dv_handle) {
    if (mlx5dv_handle) {
        *mlx5dv_handle = nullptr;
    }
}
#endif

int nvshmemt_mlx5_init(void **mlx5dv_handle,
                                   struct nvshmemt_mlx5dv_function_table *mlx5dv_ftable,
                                   [[maybe_unused]] bool disable_data_direct, int log_level) {
#ifdef NVSHMEM_USE_MLX5DV
    if (nvshmemt_mlx5dv_ftable_init(mlx5dv_handle, mlx5dv_ftable, log_level)) {
        NVSHMEMI_WARN_PRINT("Unable to dlopen libmlx5dv. Disabling MLX5 direct interfaces.");
        nvshmemt_mlx5dv_ftable_clear(mlx5dv_ftable);
        return 0;
    }
    const bool data_direct_available = mlx5dv_ftable->mlx5dv_internal_is_supported &&
        mlx5dv_ftable->mlx5dv_internal_get_data_direct_sysfs_path &&
        mlx5dv_ftable->mlx5dv_internal_reg_dmabuf_mr;
    if (disable_data_direct || !data_direct_available) {
        // OoO QPs and IBGDA DEVX remain usable without Data Direct registration.
        mlx5dv_ftable->mlx5dv_internal_is_supported = nullptr;
        mlx5dv_ftable->mlx5dv_internal_get_data_direct_sysfs_path = nullptr;
        mlx5dv_ftable->mlx5dv_internal_reg_dmabuf_mr = nullptr;
    }
    if (disable_data_direct) {
        INFO(log_level, "directNIC features are disabled by NVSHMEM_DISABLE_DATA_DIRECT=1");
    }
#else
    if (mlx5dv_handle) {
        *mlx5dv_handle = nullptr;
    }
    nvshmemt_mlx5dv_ftable_clear(mlx5dv_ftable);
    INFO(log_level, "directNIC features are disabled");
#endif
    return 0;
}

void nvshmemt_mlx5_fini(void **mlx5dv_handle) {
#ifdef NVSHMEM_USE_MLX5DV
    if (mlx5dv_handle && *mlx5dv_handle) {
        nvshmemt_mlx5dv_ftable_fini(mlx5dv_handle);
    }
#else
    if (mlx5dv_handle) {
        *mlx5dv_handle = nullptr;
    }
#endif
}

#ifdef NVSHMEM_USE_MLX5DV
static struct ibv_mr *mlx5_reg_data_direct_dmabuf(
    void *context, struct ibv_pd *pd, uint64_t offset, size_t length,
    uint64_t iova, int fd, int access) {
    auto *ftable = static_cast<struct nvshmemt_mlx5dv_function_table *>(context);
    return ftable->mlx5dv_internal_reg_dmabuf_mr(
        pd, offset, length, iova, fd, access, MLX5DV_REG_DMABUF_ACCESS_DATA_DIRECT);
}
#endif

int nvshmemt_mlx5_reg_mem_handle_ex(
    struct nvshmemt_ibv_function_table *ftable,
    struct nvshmemt_mlx5dv_function_table *mlx5dv_ftable,
    struct ibv_pd *pd, nvshmem_mem_handle_t *mem_handle,
    void *buf, size_t length, bool local_only, bool dmabuf_support,
    struct nvshmemi_hggc_fn_table *table, int log_level,
    bool relaxed_ordering, bool is_data_direct, void *alias_va_ptr, int access_flags) {
    const struct nvshmemt_ib_dmabuf_registration *registration = nullptr;
#ifdef NVSHMEM_USE_MLX5DV
    struct nvshmemt_ib_dmabuf_registration data_direct = {
        HG_MEM_RANGE_FLAG_DMA_BUF_MAPPING_TYPE_PCIE, mlx5dv_ftable,
        mlx5dv_ftable && mlx5dv_ftable->mlx5dv_internal_reg_dmabuf_mr
            ? mlx5_reg_data_direct_dmabuf : nullptr};
    if (is_data_direct) registration = &data_direct;
#else
    assert(!is_data_direct);
#endif
    return nvshmemt_ib_common_reg_mem_handle_ex(
        ftable, pd, mem_handle, buf, length, local_only, dmabuf_support, table,
        log_level, relaxed_ordering, alias_va_ptr, access_flags, registration);
}

int nvshmemt_mlx5_reg_mem_handle(
    struct nvshmemt_ibv_function_table *ftable,
    struct nvshmemt_mlx5dv_function_table *mlx5dv_ftable,
    struct ibv_pd *pd, nvshmem_mem_handle_t *mem_handle,
    void *buf, size_t length, bool local_only, bool dmabuf_support,
    struct nvshmemi_hggc_fn_table *table, int log_level,
    bool relaxed_ordering, bool is_data_direct, void *alias_va_ptr) {
    constexpr int access_flags = IBV_ACCESS_LOCAL_WRITE | IBV_ACCESS_REMOTE_WRITE |
                                 IBV_ACCESS_REMOTE_READ | IBV_ACCESS_REMOTE_ATOMIC;
    return nvshmemt_mlx5_reg_mem_handle_ex(
        ftable, mlx5dv_ftable, pd, mem_handle, buf, length, local_only, dmabuf_support,
        table, log_level, relaxed_ordering, is_data_direct, alias_va_ptr, access_flags);
}

/* Adapter for the existing IBDEVX/GPUNETIO discovery paths. */
static int mlx5_get_pci_path_for_transport(
    struct ibv_device *dev, struct ibv_context *ctx,
    const struct nvshmemt_ibv_function_table *ftable, char **path, bool *data_direct,
    int log_level, void *context) {
    if (nic_provider_from_ibv_device(dev, ftable) == NIC_PROVIDER_MLX5) {
        return nvshmemt_ib_iface_get_mlx_path(
            dev, ctx, path, ftable,
            static_cast<const struct nvshmemt_mlx5dv_function_table *>(context),
            data_direct, log_level);
    }
    *data_direct = false;
    return nvshmemt_ib_iface_get_pci_path(ftable->get_device_name(dev), path, log_level);
}

int nvshmemt_mlx5_discover_pci_paths(
    nvshmem_transport_t t, struct nvshmemt_ib_common_state &state, size_t device_struct_size,
    const struct nvshmemt_ibv_function_table *ftable,
    struct nvshmemt_mlx5dv_function_table *mlx5dv_ftable) {
    return nvshmemt_ib_common_discover_pci_paths(
        t, state, device_struct_size, ftable, mlx5_get_pci_path_for_transport, mlx5dv_ftable);
}

bool nvshmemt_ib_common_query_mlx5_caps(struct ibv_context *context,
                                        struct nvshmemt_mlx5dv_function_table *mlx5dv_ftable) {
    if (!mlx5dv_ftable || !mlx5dv_ftable->mlx5dv_internal_devx_general_cmd) return false;
    int status;
    uint8_t cmd_cap_in[DEVX_ST_SZ_BYTES(query_hca_cap_in)] = {
        0,
    };
    uint8_t cmd_cap_out[DEVX_ST_SZ_BYTES(query_hca_cap_out)] = {
        0,
    };

    DEVX_SET(query_hca_cap_in, cmd_cap_in, opcode, MLX5_CMD_OP_QUERY_HCA_CAP);
    DEVX_SET(
        query_hca_cap_in, cmd_cap_in, op_mod,
        MLX5_SET_HCA_CAP_OP_MOD_GENERAL_DEVICE | (MLX5_CAP_GENERAL << 1) | HCA_CAP_OPMOD_GET_CUR);

    status = mlx5dv_ftable->mlx5dv_internal_devx_general_cmd(context, cmd_cap_in, sizeof(cmd_cap_in),
                                                             cmd_cap_out, sizeof(cmd_cap_out));

    if (status == 0) {
        return true;
    }
    return false;
}

int nvshmemt_ib_common_query_endianness_conversion_size(
    uint32_t *endianness_mode, struct ibv_context *context,
    struct nvshmemt_mlx5dv_function_table *mlx5dv_ftable) {
    void *cap;
    uint32_t amo_endianness_mode;
    uint32_t amo_endianness_mode_support;
    int status;
    uint8_t cmd_cap_in[DEVX_ST_SZ_BYTES(query_hca_cap_in)] = {
        0,
    };
    uint8_t cmd_cap_out[DEVX_ST_SZ_BYTES(query_hca_cap_out)] = {
        0,
    };

    DEVX_SET(query_hca_cap_in, cmd_cap_in, opcode, MLX5_CMD_OP_QUERY_HCA_CAP);
    DEVX_SET(
        query_hca_cap_in, cmd_cap_in, op_mod,
        MLX5_SET_HCA_CAP_OP_MOD_GENERAL_DEVICE | (MLX5_CAP_ATOMIC << 1) | HCA_CAP_OPMOD_GET_CUR);
    status = mlx5dv_ftable->mlx5dv_internal_devx_general_cmd(context, cmd_cap_in, sizeof(cmd_cap_in),
                                                             cmd_cap_out, sizeof(cmd_cap_out));
    NVSHMEMT_ERRNO_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                "mlx5dv_devx_general_cmd for atomic caps failed.\n");

    cap = DEVX_ADDR_OF(query_hca_cap_out, cmd_cap_out, capability);
    amo_endianness_mode_support =
        DEVX_GET(atomic_caps, cap, supported_atomic_req_8B_endianness_mode_1);
    amo_endianness_mode = DEVX_GET(atomic_caps, cap, atomic_req_8B_endianness_mode);
    if (amo_endianness_mode_support && amo_endianness_mode) {
        *endianness_mode = 8;
    } else {
        *endianness_mode = UINT32_MAX;
    }

out:
    return status;
}

/* Report whether the device can place data out of order across the paths of a
   bonded NIC. Only the RC QP type is queried, which is all IBGDA multi-path uses. */
int nvshmemt_ib_is_qpt_ooo_supported(struct ibv_context *context,
                                     struct nvshmemt_mlx5dv_function_table *mlx5dv_ftable) {
    int status = -1;
    uint16_t opmod = MLX5_SET_HCA_CAP_OP_MOD_GENERAL_DEVICE | HCA_CAP_OPMOD_GET_CUR;
    uint8_t cmd_cap_in[DEVX_ST_SZ_BYTES(query_hca_cap_in)] = {
        0,
    };
    uint8_t cmd_cap_out[DEVX_ST_SZ_BYTES(query_hca_cap_out)] = {
        0,
    };

    DEVX_SET(query_hca_cap_in, cmd_cap_in, opcode, MLX5_CMD_OP_QUERY_HCA_CAP);
    DEVX_SET(query_hca_cap_in, cmd_cap_in, op_mod, opmod);

    status = mlx5dv_ftable->mlx5dv_internal_devx_general_cmd(context, cmd_cap_in, sizeof(cmd_cap_in),
                                                             cmd_cap_out, sizeof(cmd_cap_out));
    if (status) {
        NVSHMEMI_ERROR_PRINT("query ooo for all cap failed\n");
        return -1;
    }

    if (DEVX_GET(query_hca_cap_out, cmd_cap_out, capability.cmd_hca_cap.dp_ordering_ooo_all_rc)) {
        return 1;
    }

    return 0;
}

int nvshmemt_ib_common_check_nic_ext_atomic_support(
    struct ibv_context *context, struct nvshmemt_mlx5dv_function_table *mlx5dv_ftable) {
    int status = 0;

    uint8_t cmd_cap_in[DEVX_ST_SZ_BYTES(query_hca_cap_in)] = {
        0,
    };
    uint8_t cmd_cap_out[DEVX_ST_SZ_BYTES(query_hca_cap_out)] = {
        0,
    };
    void *cap;
    uint16_t atomic_operations;
    uint16_t atomic_size_qp;
    uint16_t atomic_size_dc;

    DEVX_SET(query_hca_cap_in, cmd_cap_in, opcode, MLX5_CMD_OP_QUERY_HCA_CAP);
    DEVX_SET(
        query_hca_cap_in, cmd_cap_in, op_mod,
        MLX5_SET_HCA_CAP_OP_MOD_GENERAL_DEVICE | (MLX5_CAP_ATOMIC << 1) | HCA_CAP_OPMOD_GET_CUR);

    status = mlx5dv_ftable->mlx5dv_internal_devx_general_cmd(context, cmd_cap_in, sizeof(cmd_cap_in),
                                                             cmd_cap_out, sizeof(cmd_cap_out));
    NVSHMEMT_ERRNO_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                "mlx5dv_devx_general_cmd for hca cap failed.\n");

    cap = DEVX_ADDR_OF(query_hca_cap_out, cmd_cap_out, capability.atomic_caps);
    atomic_operations = DEVX_GET(atomic_caps, cap, atomic_operations);
    atomic_size_qp = DEVX_GET(atomic_caps, cap, atomic_size_qp);
    atomic_size_dc = DEVX_GET(atomic_caps, cap, atomic_size_dc);

    if (!(atomic_operations & MLX5_ATOMIC_CAP_OP_SUPPORT_CAS)) {
        NVSHMEMI_WARN_PRINT("device does not support atomic compared and swap\n");
        status = NVSHMEMX_ERROR_NOT_SUPPORTED;
        goto out;
    }

    if (!(atomic_operations & MLX5_ATOMIC_CAP_OP_SUPPORT_FA)) {
        NVSHMEMI_WARN_PRINT("device does not support atomic fetch and add\n");
        status = NVSHMEMX_ERROR_NOT_SUPPORTED;
        goto out;
    }

    if (!(atomic_operations & MLX5_ATOMIC_CAP_OP_SUPPORT_MASKED_CAS)) {
        NVSHMEMI_WARN_PRINT("device does not support atomic masked compared and swap\n");
        status = NVSHMEMX_ERROR_NOT_SUPPORTED;
        goto out;
    }

    if (!(atomic_operations & MLX5_ATOMIC_CAP_OP_SUPPORT_MASKED_FA)) {
        NVSHMEMI_WARN_PRINT("device does not support atomic masked fetch and add\n");
        status = NVSHMEMX_ERROR_NOT_SUPPORTED;
        goto out;
    }

    if ((!(atomic_size_qp & MLX5_ATOMIC_CAP_SIZE_SUPPORT_4B)) ||
        (!(atomic_size_dc & MLX5_ATOMIC_CAP_SIZE_SUPPORT_4B))) {
        NVSHMEMI_WARN_PRINT("device does not support 4B atomics\n");
        status = NVSHMEMX_ERROR_NOT_SUPPORTED;
        goto out;
    }

    if ((!(atomic_size_qp & MLX5_ATOMIC_CAP_SIZE_SUPPORT_8B)) ||
        (!(atomic_size_dc & MLX5_ATOMIC_CAP_SIZE_SUPPORT_8B))) {
        NVSHMEMI_WARN_PRINT("device does not support 8B atomics\n");
        status = NVSHMEMX_ERROR_NOT_SUPPORTED;
        goto out;
    }

out:
    return status;
}
