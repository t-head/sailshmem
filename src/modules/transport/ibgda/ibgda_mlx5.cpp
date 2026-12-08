/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 * See LICENSE.txt for more license information
 */

#include "ibgda_internal.h"
#include "ibgda_nic_ops.h"
#include "ibgda_mlx5_tclass.h"
#include <limits.h>

struct nvshmemt_mlx5dv_function_table mlx5dv_ftable;
static void *mlx5dv_handle;

/* The MLX5 QPC allows a maximum log_rq_size of 15 for this device path. An RC QP
 * using out-of-order data placement needs twice the configured private RQ
 * depth; reject depths that cannot be represented before creating the QP. */
static constexpr size_t IBGDA_MLX5_MAX_PRIVATE_MULTIPATH_RQ_DEPTH = 1UL << 14;

static const struct ibgda_traffic_class_config *mlx5_get_traffic_class_config(
    const struct ibgda_device *device, int portid) {
    assert(portid >= 1 && portid <= MAX_NUM_PORTS);
    const struct ibgda_traffic_class_config *config = &device->traffic_class[portid - 1];
    assert(config->initialized);
    return config;
}

static int mlx5_resolve_traffic_class(nvshmemt_ibgda_state_t *state,
                                      struct ibgda_device *device, int portid,
                                      int requested, int *effective, bool *global_override) {
    if (!effective || !global_override || requested < 0 || requested > 255) {
        NVSHMEMI_ERROR_PRINT("NVSHMEM_IB_TRAFFIC_CLASS must be between 0 and 255, got %d.\n",
                            requested);
        return NVSHMEMX_ERROR_INVALID_VALUE;
    }
    *effective = requested;
    *global_override = false;
    if (device->common_device.port_attr[portid - 1].link_layer != IBV_LINK_LAYER_ETHERNET)
        return NVSHMEMX_SUCCESS;

    /* A global setting overrides all endpoints. Address-specific rules need an
       endpoint-aware lookup and are not treated as a global override. */
    const char *device_name = ftable.get_device_name(device->common_device.dev);
    if (!device_name) return NVSHMEMX_ERROR_INTERNAL;

    char path[PATH_MAX];
    int written = snprintf(path, sizeof(path), "/sys/class/infiniband/%s/tc/%d/traffic_class",
                           device_name, portid);
    if (written < 0 || static_cast<size_t>(written) >= sizeof(path))
        return NVSHMEMX_ERROR_INTERNAL;

    FILE *stream = fopen(path, "r");
    if (!stream) {
        if (errno == ENOENT) {
            INFO(state->common.log_level,
                 "MLX5 global traffic class unavailable at %s; using requested value %d.",
                 path, requested);
        } else {
            NVSHMEMI_WARN_PRINT("Unable to open MLX5 traffic-class settings at %s (%s); "
                                "using requested value %d.\n", path, strerror(errno), requested);
        }
        return NVSHMEMX_SUCCESS;
    }

    int global_tclass = 0;
    int parse_result = ibgda_mlx5_parse_global_tclass(stream, &global_tclass);
    fclose(stream);
    if (parse_result == IBGDA_MLX5_TCLASS_PARSE_FOUND) {
        *effective = global_tclass;
        *global_override = true;
        INFO(state->common.log_level,
             "MLX5 device %s port %d applies global traffic class %d (requested %d).",
             device_name, portid, global_tclass, requested);
    } else if (parse_result == IBGDA_MLX5_TCLASS_PARSE_INVALID) {
        NVSHMEMI_WARN_PRINT("Invalid MLX5 global traffic class in %s; using requested "
                            "value %d.\n", path, requested);
    } else if (parse_result == IBGDA_MLX5_TCLASS_PARSE_IO_ERROR) {
        NVSHMEMI_WARN_PRINT("Failed to read MLX5 traffic-class settings from %s; using "
                            "requested value %d.\n", path, requested);
    } else {
        INFO(state->common.log_level,
             "No MLX5 global traffic class for device %s port %d; using requested value %d.",
             device_name, portid, requested);
    }
    return NVSHMEMX_SUCCESS;
}

static int ibgda_mobject_nic_unmap(struct ibgda_mem_object *mobject) {
    int status = 0;

    assert(mobject);
    assert(mobject->has_nic_mapping);
    assert(mobject->mem_type != IBGDA_MEM_TYPE_NIC);
    assert(mobject->umem);

    status = mlx5dv_ftable.mlx5dv_internal_devx_umem_dereg(mobject->umem);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "mlx5dv_devx_umem_dereg failed.\n");

    mobject->has_nic_mapping = false;
    mobject->umem = NULL;

out:
    return status;
}

static int ibgda_mobject_nic_map(struct ibgda_mem_object *mobject, struct ibv_context *context,
                                 uint32_t access, bool use_dmabuf = false) {
    int status = 0;
    void *addr;
    struct mlx5dv_devx_umem *umem = NULL;

    assert(mobject);
    assert(!mobject->has_nic_mapping);
    assert(context);

    if (mobject->mem_type == IBGDA_MEM_TYPE_GPU) {
        addr = (void *)mobject->aligned.gpu_ptr;
    } else if (mobject->mem_type == IBGDA_MEM_TYPE_HOST) {
        addr = mobject->aligned.cpu_ptr;
    } else {
        status = NVSHMEMX_ERROR_INTERNAL;
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                              "invalid mem_type specified.\n");
        assert(0);
    }

    if (use_dmabuf && mobject->mem_type == IBGDA_MEM_TYPE_GPU) {
#ifdef HAVE_MLX5DV_UMEM_MASK_DMABUF
        int fd = 0;
        struct mlx5dv_devx_umem_in umem_in = {};
        static const size_t host_page_size = sysconf(_SC_PAGESIZE);
        size_t dmabuf_size = ibgda_round_up(mobject->aligned.size, host_page_size);
        HGCHECKGOTO(ibgda_hggc_syms,
                    hgMemGetHandleForAddressRange(&fd, (HGdeviceptr)addr, dmabuf_size,
                                                  HG_MEM_RANGE_HANDLE_TYPE_DMA_BUF_FD, 0),
                    status, out);
        umem_in.addr = 0;
        umem_in.size = mobject->aligned.size;
        umem_in.access = access;
        umem_in.pgsz_bitmap = UINT64_MAX & ~(host_page_size - 1);
        umem_in.comp_mask = MLX5DV_UMEM_MASK_DMABUF;
        umem_in.dmabuf_fd = fd;
        umem = mlx5dv_ftable.mlx5dv_internal_devx_umem_reg_ex(context, &umem_in);
        close(fd);
#else
        status = NVSHMEMX_ERROR_NOT_SUPPORTED;
        goto out;
#endif
    } else {
        umem = mlx5dv_ftable.mlx5dv_internal_devx_umem_reg(context, addr, mobject->aligned.size, access);
    }
    if (!umem) {
        status = NVSHMEMX_ERROR_INTERNAL;
        goto out;
    }

    mobject->umem = umem;
    mobject->has_nic_mapping = true;

out:
    return status;
}

static void ibgda_nic_mem_gpu_unmap(struct ibgda_mem_object *mobject) {
    hggcError_t status;

    if (!mobject) return;

    assert(mobject->mem_type == IBGDA_MEM_TYPE_NIC);

    status = hggcHostUnregister(mobject->uar->reg_addr);
    HGGC_RUNTIME_ERROR_STRING(status);

    free(mobject);
}

static int ibgda_nic_mem_gpu_map(struct ibgda_mem_object **pmobject, struct mlx5dv_devx_uar *uar,
                                 size_t size) {
    int status = 0;
    bool did_host_reg = false;

    void *ptr = 0;

    struct ibgda_mem_object *mobject =
        (struct ibgda_mem_object *)calloc(1, sizeof(struct ibgda_mem_object));
    NVSHMEMI_NULL_ERROR_JMP(mobject, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "Unable to allocate a new mobject.\n");

    status = hggcHostRegister(
        uar->reg_addr, size,
        hggcHostRegisterPortable | hggcHostRegisterMapped | hggcHostRegisterIoMemory);
    if (status != hggcSuccess) {
        NVSHMEMI_WARN_PRINT(
            "hggcHostRegister with IoMemory failed with error=%d. We may need to use a fallback "
            "path.\n",
            status);
        status = NVSHMEMX_ERROR_INTERNAL;
        goto out;
    }
    did_host_reg = true;

    status = hggcHostGetDevicePointer(&ptr, uar->reg_addr, 0);
    NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_INTERNAL, out,
                          "hggcHostGetDevicePointer failed.\n");

    mobject->mem_type = IBGDA_MEM_TYPE_NIC;

    mobject->base.cpu_ptr = uar->reg_addr;
    mobject->base.gpu_ptr = ptr;
    mobject->base.size = size;

    mobject->aligned.cpu_ptr = uar->reg_addr;
    mobject->aligned.gpu_ptr = ptr;
    mobject->aligned.size = size;

    mobject->uar = uar;

    mobject->has_cpu_mapping = true;
    mobject->has_gpu_mapping = true;
    mobject->has_nic_mapping = true;

    *pmobject = mobject;

out:
    if (status) {
        if (did_host_reg) {
            hggcError_t _status = hggcHostUnregister(uar->reg_addr);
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

static int ibgda_nic_mem_cpu_map(struct ibgda_mem_object **pmobject, struct mlx5dv_devx_uar *uar,
                                 size_t size) {
    int status = 0;

    struct ibgda_mem_object *mobject =
        (struct ibgda_mem_object *)calloc(1, sizeof(struct ibgda_mem_object));
    NVSHMEMI_NULL_ERROR_JMP(mobject, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "Unable to allocate a new mobject.\n");

    mobject->mem_type = IBGDA_MEM_TYPE_NIC;

    mobject->base.cpu_ptr = uar->reg_addr;
    mobject->base.size = size;

    mobject->aligned.cpu_ptr = uar->reg_addr;
    mobject->aligned.size = size;

    mobject->uar = uar;

    mobject->has_cpu_mapping = true;
    mobject->has_nic_mapping = true;

    *pmobject = mobject;

out:
    return status;
}

void ibgda_unmap_and_free_qp_uar(struct ibgda_mem_object *mobject) {
    struct mlx5dv_devx_uar *uar = NULL;

    if (!mobject) return;

    uar = mobject->uar;

    if (mobject->has_gpu_mapping)
        ibgda_nic_mem_gpu_unmap(mobject);
    else
        ibgda_nic_mem_cpu_unmap(mobject);

    if (uar) mlx5dv_ftable.mlx5dv_internal_devx_free_uar(uar);
}

int ibgda_alloc_and_map_qp_uar(struct ibv_context *context, ibgda_nic_handler_t handler,
                                      struct ibgda_mem_object **out_mobject,
                                      bool use_nc_uar) {
    int status = 0;

    struct mlx5dv_devx_uar *uar = NULL;
    struct ibgda_mem_object *uar_mobject = NULL;
    size_t uar_reg_size = 0;
    uint8_t log_bf_reg_size = 0;

#ifdef HAVE_MLX5DV_UAR_ALLOC_TYPE_NC_DEDICATED
    uar = mlx5dv_ftable.mlx5dv_internal_devx_alloc_uar(context, MLX5DV_UAR_ALLOC_TYPE_NC_DEDICATED);
    if (uar)
        uar_reg_size = IBGDA_MLX5_NC_UAR_SIZE;
    else
#endif
        /* We only use this in the case that we have CPU proxy. When extending support to SM-Side
         * code, we will need to add an explicit check for mmio support in the hggc driver.
         */
        if (use_nc_uar) {
            uar = mlx5dv_ftable.mlx5dv_internal_devx_alloc_uar(context, MLX5DV_UAR_ALLOC_TYPE_NC);
            if (uar) uar_reg_size = IBGDA_MLX5_NC_UAR_SIZE;
        }

    if (!uar) {
        uint8_t cmd_cap_in[DEVX_ST_SZ_BYTES(query_hca_cap_in)] = {
            0,
        };
        uint8_t cmd_cap_out[DEVX_ST_SZ_BYTES(query_hca_cap_out)] = {
            0,
        };
        void *cap;

        DEVX_SET(query_hca_cap_in, cmd_cap_in, opcode, MLX5_CMD_OP_QUERY_HCA_CAP);
        DEVX_SET(query_hca_cap_in, cmd_cap_in, op_mod,
                 MLX5_SET_HCA_CAP_OP_MOD_GENERAL_DEVICE | (MLX5_CAP_GENERAL << 1) |
                     HCA_CAP_OPMOD_GET_CUR);

        status = mlx5dv_ftable.mlx5dv_internal_devx_general_cmd(context, cmd_cap_in, sizeof(cmd_cap_in), cmd_cap_out,
                                         sizeof(cmd_cap_out));
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                              "mlx5dv_devx_general_cmd for hca cap failed.\n");

        cap = DEVX_ADDR_OF(query_hca_cap_out, cmd_cap_out, capability.cmd_hca_cap);
        log_bf_reg_size = DEVX_GET(cmd_hca_cap, cap, log_bf_reg_size);

        // The size of 1st + 2nd half (as when we use alternating DB)
        uar_reg_size = 1LLU << log_bf_reg_size;

        // Allocate UAR. This will be used as a DB/BF register.
        uar = mlx5dv_ftable.mlx5dv_internal_devx_alloc_uar(context, MLX5DV_UAR_ALLOC_TYPE_BF);
        NVSHMEMI_NULL_ERROR_JMP(uar, status, ENOMEM, out, "cannot allocate mlx5dv_devx_uar\n");
    }

    // Map the UAR to GPU
    if (handler == IBGDA_NIC_HANDLER_GPU) {
        status = ibgda_nic_mem_gpu_map(&uar_mobject, uar, uar_reg_size);
        if (status) {
            NVSHMEMI_WARN_PRINT(
                "ibgda_nic_mem_gpu_map failed. We may need to use the CPU fallback path.\n");
            status = NVSHMEMX_ERROR_INTERNAL;
            goto out;
        }
    } else {
        status = ibgda_nic_mem_cpu_map(&uar_mobject, uar, uar_reg_size);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                              "ibgda_nic_mem_cpu_map failed.\n");
    }

    *out_mobject = uar_mobject;

out:
    if (status) {
        ibgda_unmap_and_free_qp_uar(uar_mobject);
    }
    return status;
}

int ibgda_destroy_cq_mobjects(struct ibgda_cq *gcq) {
    int status = NVSHMEMX_SUCCESS;
    struct ibgda_mem_object **objects[] = {&gcq->dbr_mobject, &gcq->cq_mobject};
    for (auto **slot : objects) {
        if (!*slot) continue;
        if ((*slot)->has_nic_mapping && ibgda_mobject_nic_unmap(*slot)) {
            status = NVSHMEMX_ERROR_INTERNAL;
            continue;
        }
        ibgda_nic_control_free(*slot);
        *slot = nullptr;
    }
    return status;
}

int ibgda_create_cq_mobjects(nvshmemt_ibgda_state_t *ibgda_state, struct ibgda_cq *gcq,
                                    struct ibgda_device *device) {
    int status = 0;

    struct ibv_context *context = device->common_device.context;

    assert(ibgda_qp_depth > 0);
    size_t num_cqe = ibgda_round_up_pow2_or_0(ibgda_qp_depth);
    size_t cq_buf_size = num_cqe * NVSHMEMI_IBGDA_CQE_SIZE;

    size_t dbr_buf_size = IBGDA_DBRSIZE;

    // Allocate and map CQ buffer for all CQs.
    status = ibgda_nic_control_alloc(&gcq->cq_mobject, cq_buf_size, IBGDA_GPAGE_SIZE);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "cannot allocate cq buf.\n");

    status = hggcMemset(gcq->cq_mobject->base.gpu_ptr, 0xff, gcq->cq_mobject->base.size);
    NVSHMEMI_NE_ERROR_JMP(status, hggcSuccess, NVSHMEMX_ERROR_INTERNAL, out,
                          "hggcMemset failed.\n");

    status = ibgda_mobject_nic_map(gcq->cq_mobject, context, IBV_ACCESS_LOCAL_WRITE,
                                   ibgda_state->dmabuf_support_for_control_buffers);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "cannot register cq buf.\n");

    // Allocate and map Doorbell Record buffer for all CQs.
    status = ibgda_nic_control_alloc(&gcq->dbr_mobject, dbr_buf_size, IBGDA_GPAGE_SIZE);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "cannot allocate dbr buf.\n");

    status = ibgda_mobject_nic_map(gcq->dbr_mobject, context, IBV_ACCESS_LOCAL_WRITE,
                                   ibgda_state->dmabuf_support_for_control_buffers);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "cannot register dbr buf.\n");

    // Output

out:
    if (status) {
        ibgda_destroy_cq_mobjects(gcq);
    }
    return status;
}

void ibgda_destroy_qp_mobjects(struct ibgda_qp_control_structures *qp_ctrl) {
    if (qp_ctrl->prod_idx_mobject) {
        if (ibgda_nic_handler == IBGDA_NIC_HANDLER_CPU_GDRCOPY)
            ibgda_gpu_mem_free(qp_ctrl->prod_idx_mobject);
        else
            ibgda_host_mem_free(qp_ctrl->prod_idx_mobject);
    }

    if (qp_ctrl->prod_idx_cache) free(qp_ctrl->prod_idx_cache);

    if (qp_ctrl->prod_idx_snapshot) free(qp_ctrl->prod_idx_snapshot);

    if (qp_ctrl->dbr_mobject) {
        if (qp_ctrl->dbr_mobject->has_nic_mapping) ibgda_mobject_nic_unmap(qp_ctrl->dbr_mobject);
        if (ibgda_nic_handler == IBGDA_NIC_HANDLER_GPU)
            ibgda_nic_control_free(qp_ctrl->dbr_mobject);
        else
            ibgda_host_mem_free(qp_ctrl->dbr_mobject);
    }

    if (qp_ctrl->wq_mobject) {
        if (qp_ctrl->wq_mobject->has_nic_mapping) ibgda_mobject_nic_unmap(qp_ctrl->wq_mobject);
        ibgda_nic_control_free(qp_ctrl->wq_mobject);
    }
}

int ibgda_create_qp_mobjects(struct ibgda_qp_control_structures *qp_ctrl,
                                    nvshmemt_ibgda_state_t *ibgda_state,
                                    struct ibgda_device *device, int num_eps) {
    int status = 0;

    struct ibv_context *context = device->common_device.context;

    size_t wq_buf_size = device->qp_shared_object.wq_buf_size_per_qp * num_eps;
    struct ibgda_mem_object *wq_mobject = NULL;

    size_t dbr_buf_size = IBGDA_DBRSIZE * num_eps;
    struct ibgda_mem_object *dbr_mobject = NULL;
    struct ibgda_mem_object *prod_idx_mobject = NULL;
    uint64_t *prod_idx_cache = NULL;
    uint64_t *prod_idx_snapshot = NULL;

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
        qp_ctrl->prod_idx_mobject = prod_idx_mobject;

        prod_idx_cache = (uint64_t *)calloc(num_eps, sizeof(uint64_t));
        NVSHMEMI_NULL_ERROR_JMP(prod_idx_cache, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                                "Unable to allocate mem for prod_idx_cache.\n");
        qp_ctrl->prod_idx_cache = prod_idx_cache;

        prod_idx_snapshot = (uint64_t *)calloc(num_eps, sizeof(uint64_t));
        NVSHMEMI_NULL_ERROR_JMP(prod_idx_snapshot, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                                "Unable to allocate mem for prod_idx_snapshot.\n");
        qp_ctrl->prod_idx_snapshot = prod_idx_snapshot;
    }

    status = ibgda_nic_control_alloc(&wq_mobject, wq_buf_size, IBGDA_GPAGE_SIZE);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "cannot allocate wq buf.\n");
    qp_ctrl->wq_mobject = wq_mobject;

    status = ibgda_mobject_nic_map(wq_mobject, context, IBV_ACCESS_LOCAL_WRITE,
                                   ibgda_state->dmabuf_support_for_control_buffers);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "cannot register wq buf.\n");

    if (ibgda_nic_handler == IBGDA_NIC_HANDLER_GPU)
        status = ibgda_nic_control_alloc(&dbr_mobject, dbr_buf_size, IBGDA_GPAGE_SIZE);
    else
        status = ibgda_host_mem_alloc(&dbr_mobject, dbr_buf_size, IBGDA_GPAGE_SIZE, true);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "cannot allocate dbr buf.\n");
    qp_ctrl->dbr_mobject = dbr_mobject;

    status = ibgda_mobject_nic_map(dbr_mobject, context, IBV_ACCESS_LOCAL_WRITE,
                                   ibgda_state->dmabuf_support_for_control_buffers);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "cannot register dbr buf.\n");

out:
    if (status) {
        ibgda_destroy_qp_mobjects(qp_ctrl);
    }
    return status;
}

static int ibgda_check_nic_mapping_memtypes(nvshmemt_ibgda_state_t *ibgda_state,
                                            struct ibgda_device *device,
                                            ibgda_nic_mapping_memtype_reqeust_t request_memtype) {
    int status = 0;

    bool try_gpumem = ((request_memtype == IBGDA_NIC_MAPPING_MEMTYPE_REQUEST_AUTO) ||
                       (request_memtype == IBGDA_NIC_MAPPING_MEMTYPE_REQUEST_GPUMEM));
    bool try_hostmem = ((request_memtype == IBGDA_NIC_MAPPING_MEMTYPE_REQUEST_AUTO) ||
                        (request_memtype == IBGDA_NIC_MAPPING_MEMTYPE_REQUEST_HOSTMEM));

    bool can_use_gpumem = false;
    bool can_use_hostmem = false;

    struct ibgda_mem_object *mobject = NULL;

    if (try_gpumem) {
        status = ibgda_gpu_mem_alloc(&mobject, IBGDA_DBRSIZE, IBGDA_GPAGE_SIZE, false);
        if (status) goto out_try_gpumem;

        if (!ibgda_state->common.options->IB_DISABLE_DMABUF && ibgda_state->hggc_support_dmabuf) {
            status = ibgda_mobject_nic_map(mobject, device->common_device.context,
                                           IBV_ACCESS_LOCAL_WRITE, true);
            ibgda_state->dmabuf_support_for_control_buffers = (status == 0);
        }

        if (!ibgda_state->dmabuf_support_for_control_buffers) {
            status = ibgda_mobject_nic_map(mobject, device->common_device.context,
                                           IBV_ACCESS_LOCAL_WRITE, false);
            if (status) goto out_try_gpumem;
        }

        can_use_gpumem = true;

    out_try_gpumem:
        if (mobject) {
            if (mobject->has_nic_mapping) ibgda_mobject_nic_unmap(mobject);
            ibgda_gpu_mem_free(mobject);
        }
        mobject = NULL;
        status = 0;
    }

    if (try_hostmem) {
        status = ibgda_host_mem_alloc(&mobject, IBGDA_DBRSIZE, IBGDA_GPAGE_SIZE, true);
        if (status) goto out_try_hostmem;

        status =
            ibgda_mobject_nic_map(mobject, device->common_device.context, IBV_ACCESS_LOCAL_WRITE);
        if (status) goto out_try_hostmem;

        can_use_hostmem = true;

    out_try_hostmem:
        if (mobject) {
            if (mobject->has_nic_mapping) ibgda_mobject_nic_unmap(mobject);
            ibgda_host_mem_free(mobject);
        }
        mobject = NULL;
        status = 0;
    }

    device->support_nic_buf_on_gpumem = can_use_gpumem;
    device->support_nic_buf_on_hostmem = can_use_hostmem;

    if (!can_use_gpumem && !can_use_hostmem) return NVSHMEMX_ERROR_NOT_SUPPORTED;

    return 0;
}

static int ibgda_check_gpu_mapping_nic_uar(struct ibgda_device *device) {
    int status = 0;

    struct ibgda_mem_object *mobject = NULL;

    status =
        ibgda_alloc_and_map_qp_uar(device->common_device.context, IBGDA_NIC_HANDLER_GPU, &mobject);
    if (status) {
        NVSHMEMI_WARN_PRINT(
            "ibgda_alloc_and_map_qp_uar with GPU as handler failed. We may need to enter the CPU "
            "fallback path.\n");
        status = NVSHMEMX_ERROR_INTERNAL;
        goto out;
    }

out:
    if (mobject) ibgda_unmap_and_free_qp_uar(mobject);
    return status;
}

static int ibgda_mlx5_create_cq(nvshmemt_ibgda_state_t *ibgda_state, struct ibgda_cq **pgcq,
                                struct ibgda_device *device, int cc = 1) {
    int status = 0;

    struct ibgda_cq *gcq = NULL;

    struct ibv_pd *pd = device->common_device.pd;
    struct ibv_context *context = pd->context;

    void *cq_context;

    uint8_t cmd_in[DEVX_ST_SZ_BYTES(create_cq_in)] = {
        0,
    };
    uint8_t cmd_out[DEVX_ST_SZ_BYTES(create_cq_out)] = {
        0,
    };

    size_t num_cqe = ibgda_round_up_pow2_or_0(ibgda_qp_depth);

    struct ibgda_mem_object *cq_mobject;
    struct ibgda_mem_object *dbr_mobject;

    struct mlx5dv_devx_umem *cq_umem;

    struct mlx5dv_devx_umem *dbr_umem;

    struct mlx5dv_devx_uar *uar = NULL;

    uint32_t eqn;

    gcq = (struct ibgda_cq *)calloc(1, sizeof(struct ibgda_cq));
    NVSHMEMI_NULL_ERROR_JMP(gcq, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "Unable to allocate mem for cq.\n");

    status = ibgda_create_cq_mobjects(ibgda_state, gcq, device);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                          "ibgda_create_cq_mobjects failed.\n");

    cq_mobject = gcq->cq_mobject;
    dbr_mobject = gcq->dbr_mobject;

    cq_umem = cq_mobject->umem;
    dbr_umem = dbr_mobject->umem;

    // Query the first EQ
    status = mlx5dv_ftable.mlx5dv_internal_devx_query_eqn(context, 0, &eqn);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "mlx5dv_devx_query_eqn failed.\n");

    // CQ needs UAR but IBGDA never uses it.
    // So, we don't map this UAR to GPU space.
    uar = mlx5dv_ftable.mlx5dv_internal_devx_alloc_uar(context, MLX5DV_UAR_ALLOC_TYPE_NC);
    NVSHMEMI_NULL_ERROR_JMP(uar, status, ENOMEM, out, "cannot allocate mlx5dv_devx_uar\n");

    DEVX_SET(create_cq_in, cmd_in, opcode, MLX5_CMD_OP_CREATE_CQ);
    DEVX_SET(create_cq_in, cmd_in, cq_umem_id, cq_umem->umem_id);  // CQ buffer
    DEVX_SET(create_cq_in, cmd_in, cq_umem_valid,
             IBGDA_MLX5_UMEM_VALID_ENABLE);  // Enable cq_umem_id@
    DEVX_SET64(create_cq_in, cmd_in, cq_umem_offset, 0);

    cq_context = DEVX_ADDR_OF(create_cq_in, cmd_in, cq_context);
    DEVX_SET(cqc, cq_context, dbr_umem_valid, IBGDA_MLX5_UMEM_VALID_ENABLE);
    DEVX_SET(cqc, cq_context, cqe_sz, MLX5_CQE_SIZE_64B);
    DEVX_SET(cqc, cq_context, cc, cc);  // Use collapsed CQ
    DEVX_SET(cqc, cq_context, oi, 0x1);  // Allow overrun
    DEVX_SET(cqc, cq_context, dbr_umem_id, dbr_umem->umem_id);
    DEVX_SET(cqc, cq_context, log_cq_size, IBGDA_ILOG2_OR0(num_cqe));
    DEVX_SET(cqc, cq_context, uar_page, uar->page_id);
    DEVX_SET(cqc, cq_context, c_eqn, eqn);
    DEVX_SET(cqc, cq_context, log_page_size, IBGDA_GPAGE_BITS - MLX5_ADAPTER_PAGE_SHIFT);
    DEVX_SET64(cqc, cq_context, dbr_addr, 0);  // DBR offset

    gcq->devx_cq =
        mlx5dv_ftable.mlx5dv_internal_devx_obj_create(context, cmd_in, sizeof(cmd_in), cmd_out, sizeof(cmd_out));
    NVSHMEMI_NULL_ERROR_JMP(gcq->devx_cq, status, NVSHMEMX_ERROR_INTERNAL, out,
                            "Unable to create CQ.\n");

    gcq->cqn = DEVX_GET(create_cq_out, cmd_out, cqn);
    gcq->num_cqe = num_cqe;
    gcq->cq_mobject = cq_mobject;
    gcq->dbr_mobject = dbr_mobject;
    gcq->uar = uar;

    gcq->device_type = IBGDA_MLX5;

    *pgcq = gcq;

out:
    if (status) {
        if (uar) mlx5dv_ftable.mlx5dv_internal_devx_free_uar(uar);
        if (gcq) free(gcq);
    }
    return status;
}

static int ibgda_mlx5_qp_rst2init(nvshmemt_ibgda_state_t *ibgda_state, struct ibgda_ep *ep,
                                  const struct ibgda_device *device, int portid) {
    int status = 0;
    int rst2init_errno = 0;

    uint8_t cmd_in[DEVX_ST_SZ_BYTES(rst2init_qp_in)] = {
        0,
    };
    uint8_t cmd_out[DEVX_ST_SZ_BYTES(rst2init_qp_out)] = {
        0,
    };

    void *qpc;

    const struct ibv_port_attr *port_attr = device->common_device.port_attr + (portid - 1);

    assert(ep->qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_DCI ||
           ep->qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_RC);

    DEVX_SET(rst2init_qp_in, cmd_in, opcode, MLX5_CMD_OP_RST2INIT_QP);
    DEVX_SET(rst2init_qp_in, cmd_in, qpn, ep->qpn);

    qpc = DEVX_ADDR_OF(rst2init_qp_in, cmd_in, qpc);
    if (ep->qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_DCI) {
        DEVX_SET64(qpc, qpc, dc_access_key, IBGDA_DC_ACCESS_KEY);
    } else if (ep->qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_RC) {
        DEVX_SET(qpc, qpc, rwe, 1); /* remote write access */
        DEVX_SET(qpc, qpc, rre, 1); /* remote read access */
        DEVX_SET(qpc, qpc, rae, 1); /* remote atomic access */
        /* Currently, NVSHMEM APIs only support atomics up to 64. This field can be updated to
         * support atomics up to 256 bytes. */
        DEVX_SET(qpc, qpc, atomic_mode, IBGDA_MLX5_QPC_ATOMIC_MODE_UP_TO_64BIT);
    }

    DEVX_SET(qpc, qpc, primary_address_path.vhca_port_num, portid);

    if (port_attr->link_layer == IBV_LINK_LAYER_INFINIBAND) {
        const int pkey_index = ibgda_state->common.options->IB_PKEY_INDEX;
        if (pkey_index < 0 || pkey_index >= port_attr->pkey_tbl_len) {
            NVSHMEMI_ERROR_JMP(
                status, NVSHMEMX_ERROR_INVALID_VALUE, out,
                "Invalid NVSHMEM_IB_PKEY_INDEX %d for IBGDA QP: expected 0 <= "
                "NVSHMEM_IB_PKEY_INDEX < pkey_tbl_len (%hu); type %s device %s port %d "
                "link_layer %s lid %hu\n", pkey_index, port_attr->pkey_tbl_len,
                ibgda_qp_type_name(ep->qp_type), device->common_device.dev->name, portid,
                nvshmemt_ib_common_link_layer_name(port_attr->link_layer), port_attr->lid);
        }

        DEVX_SET(qpc, qpc, primary_address_path.pkey_index, static_cast<uint16_t>(pkey_index));
    }

    DEVX_SET(qpc, qpc, pm_state, MLX5_QPC_PM_STATE_MIGRATED);
    DEVX_SET(qpc, qpc, counter_set_id, 0x0);  // Not connected to a counter set

    status = mlx5dv_ftable.mlx5dv_internal_devx_obj_modify(ep->devx_qp, cmd_in, sizeof(cmd_in),
                                                           cmd_out, sizeof(cmd_out));
    rst2init_errno = errno;
    NVSHMEMI_NZ_ERROR_JMP(
        status, NVSHMEMX_ERROR_INTERNAL, out,
        "IBGDA QP modify RESET->INIT failed: type %s device %s port %d link_layer %s "
        "lid %u local_qpn %u ret %d errno %d (%s) devx_status 0x%x syndrome 0x%x\n",
        ibgda_qp_type_name(ep->qp_type), device->common_device.dev->name, portid,
        nvshmemt_ib_common_link_layer_name(port_attr->link_layer), port_attr->lid, ep->qpn, status,
        rst2init_errno, strerror(rst2init_errno), DEVX_GET(rst2init_qp_out, cmd_out, status),
        DEVX_GET(rst2init_qp_out, cmd_out, syndrome));

    ep->portid = portid;

out:
    return status;
}

static int ibgda_dci_init2rtr(nvshmemt_ibgda_state_t *ibgda_state, struct ibgda_ep *ep,
                              const struct ibgda_device *device, int portid) {
    int status = 0;
    int init2rtr_errno = 0;

    uint8_t cmd_in[DEVX_ST_SZ_BYTES(init2rtr_qp_in)] = {
        0,
    };
    uint8_t cmd_out[DEVX_ST_SZ_BYTES(init2rtr_qp_out)] = {
        0,
    };

    void *qpc;

    const struct ibv_port_attr *port_attr = device->common_device.port_attr + (portid - 1);
    const struct ibgda_traffic_class_config *tclass =
        mlx5_get_traffic_class_config(device, portid);

    assert(ep->qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_DCI);

    DEVX_SET(init2rtr_qp_in, cmd_in, opcode, MLX5_CMD_OP_INIT2RTR_QP);
    DEVX_SET(init2rtr_qp_in, cmd_in, qpn, ep->qpn);

    qpc = DEVX_ADDR_OF(init2rtr_qp_in, cmd_in, qpc);
    DEVX_SET(qpc, qpc, mtu, port_attr->active_mtu);
    DEVX_SET(qpc, qpc, log_msg_max, IBGDA_LOG_MAX_MSG_SIZE);

    if (port_attr->link_layer == IBV_LINK_LAYER_INFINIBAND) {
        DEVX_SET(qpc, qpc, primary_address_path.sl, ibgda_state->common.options->IB_SL);
    } else if (port_attr->link_layer == IBV_LINK_LAYER_ETHERNET) {
        DEVX_SET(qpc, qpc, primary_address_path.tclass, tclass->value);
        DEVX_SET(qpc, qpc, primary_address_path.eth_prio, ibgda_state->common.options->IB_SL);
        DEVX_SET(qpc, qpc, primary_address_path.f_dscp, tclass->global_override);
        DEVX_SET(qpc, qpc, primary_address_path.dscp, tclass->value >> 2);
    }

    status = mlx5dv_ftable.mlx5dv_internal_devx_obj_modify(ep->devx_qp, cmd_in, sizeof(cmd_in), cmd_out, sizeof(cmd_out));
    if (status) {
        init2rtr_errno = errno;
        if (port_attr->link_layer == IBV_LINK_LAYER_ETHERNET) {
            NVSHMEMI_ERROR_JMP(
                status, NVSHMEMX_ERROR_INTERNAL, out,
                "IBGDA QP modify INIT->RTR failed: type %s device %s port %d link_layer %s "
                "lid %u local_qpn %u mtu %d eth_prio %d traffic_class %d dscp %d ret %d "
                "errno %d (%s) devx_status 0x%x syndrome 0x%x\n",
                ibgda_qp_type_name(ep->qp_type), device->common_device.dev->name, portid,
                nvshmemt_ib_common_link_layer_name(port_attr->link_layer), port_attr->lid, ep->qpn,
                port_attr->active_mtu, ibgda_state->common.options->IB_SL,
                tclass->value, tclass->value >> 2, status, init2rtr_errno,
                strerror(init2rtr_errno), DEVX_GET(init2rtr_qp_out, cmd_out, status),
                DEVX_GET(init2rtr_qp_out, cmd_out, syndrome));
        } else {
            NVSHMEMI_ERROR_JMP(
                status, NVSHMEMX_ERROR_INTERNAL, out,
                "IBGDA QP modify INIT->RTR failed: type %s device %s port %d link_layer %s "
                "lid %u local_qpn %u mtu %d sl %d ret %d errno %d (%s) devx_status 0x%x "
                "syndrome 0x%x\n",
                ibgda_qp_type_name(ep->qp_type), device->common_device.dev->name, portid,
                nvshmemt_ib_common_link_layer_name(port_attr->link_layer), port_attr->lid, ep->qpn,
                port_attr->active_mtu, ibgda_state->common.options->IB_SL, status, init2rtr_errno,
                strerror(init2rtr_errno), DEVX_GET(init2rtr_qp_out, cmd_out, status),
                DEVX_GET(init2rtr_qp_out, cmd_out, syndrome));
        }
    }

out:
    return status;
}

static int ibgda_mlx5_rc_init2rtr(nvshmemt_ibgda_state_t *ibgda_state, struct ibgda_ep *ep,
                             const struct ibgda_device *device, int portid,
                             struct ibgda_rc_handle *peer_ep_handle) {
    int status = 0;
    int init2rtr_errno = 0;

    uint8_t cmd_in[DEVX_ST_SZ_BYTES(init2rtr_qp_in)] = {
        0,
    };
    uint8_t cmd_out[DEVX_ST_SZ_BYTES(init2rtr_qp_out)] = {
        0,
    };

    void *qpc;

    const struct ibv_port_attr *port_attr = device->common_device.port_attr + (portid - 1);
    const struct ibgda_traffic_class_config *tclass =
        mlx5_get_traffic_class_config(device, portid);
    struct ibv_ah_attr ah_attr;
    struct ibv_ah *ah = NULL;
    struct mlx5dv_obj dv = {};
    struct mlx5dv_ah dah = {};
    int roce_version = 0;

    assert(ep->qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_RC);

    DEVX_SET(init2rtr_qp_in, cmd_in, opcode, MLX5_CMD_OP_INIT2RTR_QP);
    DEVX_SET(init2rtr_qp_in, cmd_in, qpn, ep->qpn);

    qpc = DEVX_ADDR_OF(init2rtr_qp_in, cmd_in, qpc);
    DEVX_SET(qpc, qpc, mtu, port_attr->active_mtu < peer_ep_handle->mtu ? port_attr->active_mtu : peer_ep_handle->mtu);
    DEVX_SET(qpc, qpc, log_msg_max, IBGDA_LOG_MAX_MSG_SIZE);
    DEVX_SET(qpc, qpc, remote_qpn, peer_ep_handle->qpn);
    DEVX_SET(qpc, qpc, min_rnr_nak, IBGDA_MIN_RNR_NAK);
    DEVX_SET(qpc, qpc, log_rra_max,
             IBGDA_ILOG2_OR0(device->common_device.device_attr.max_qp_rd_atom));

    auto set_grh_fields = [&]() {
        ah_attr.is_global = 1;
        ah_attr.grh.dgid.global.subnet_prefix = peer_ep_handle->spn;
        ah_attr.grh.dgid.global.interface_id = peer_ep_handle->iid;
        ah_attr.grh.sgid_index = device->common_device.gid_info[portid - 1].local_gid_index;
        ah_attr.grh.traffic_class = tclass->value;
        ah_attr.grh.hop_limit = IBGDA_GRH_HOP_LIMIT;
    };

    memset(&ah_attr, 0, sizeof(ah_attr));
    ah_attr.sl = ibgda_state->common.options->IB_SL;
    ah_attr.src_path_bits = 0;
    ah_attr.port_num = portid;

    if (port_attr->link_layer == IBV_LINK_LAYER_INFINIBAND) {
        struct nvshmemt_ib_qp_path path = nvshmemt_ib_select_qp_path(
            &device->common_device.gid_info[portid - 1].local_gid, port_attr->lid,
            peer_ep_handle->lid, peer_ep_handle->spn, peer_ep_handle->iid);
        ah_attr.dlid = path.dlid;
        /* GRH is needed for GRH-only ports, cross-subnet IB, and ambiguous same-LID paths. */
        if (ibgda_state->common.options->IB_FORCE_GRH ||
            nvshmemt_ib_common_port_requires_grh(port_attr) || path.grh_required) {
            set_grh_fields();
        } else {
            ah_attr.is_global = 0;
        }
    } else if (port_attr->link_layer == IBV_LINK_LAYER_ETHERNET) {
        const char *nic_device_name = ftable.get_device_name(device->common_device.context->device);

        ib_get_gid_index(&ftable, device->common_device.context, portid, port_attr,
                         (int *)&device->common_device.gid_info[portid - 1].local_gid_index,
                         ibgda_state->common.log_level, ibgda_state->common.options);
        ftable.query_gid(device->common_device.context, portid,
                         device->common_device.gid_info[portid - 1].local_gid_index,
                         (ibv_gid *)&device->common_device.gid_info[portid - 1].local_gid);

        status = ib_roce_get_version_num(nic_device_name, portid,
                                         device->common_device.gid_info[portid - 1].local_gid_index,
                                         &roce_version);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                              "Error in ib_roce_get_version_num\n");

        set_grh_fields();

        assert(roce_version == 1 || roce_version == 2);
        ah_attr.dlid = port_attr->lid | (roce_version == 1 ? IBGDA_ROCE_V1_UDP_SPORT_BASE
                                                           : IBGDA_ROCE_V2_UDP_SPORT_BASE);
    }

    ah = ftable.create_ah(device->common_device.pd, &ah_attr);
    if (!ah && errno == EINVAL && port_attr->link_layer == IBV_LINK_LAYER_INFINIBAND &&
        !ah_attr.is_global) {
        set_grh_fields();
        ah = ftable.create_ah(device->common_device.pd, &ah_attr);
    }
    if (!ah) {
        if (ah_attr.is_global) {
            NVSHMEMI_ERROR_JMP(
                status, NVSHMEMX_ERROR_INTERNAL, out,
                "IBGDA AH create failed during RC QP INIT->RTR setup: device %s port %d "
                "link_layer %s lid %u local_qpn %u remote_qpn %u remote_gid 0x%llx:0x%llx "
                "gid_index %d roce_version %d sl %d traffic_class %d udp_sport %u errno %d "
                "(%s)\n",
                device->common_device.dev->name, portid,
                nvshmemt_ib_common_link_layer_name(port_attr->link_layer), port_attr->lid, ep->qpn,
                peer_ep_handle->qpn, (unsigned long long)peer_ep_handle->spn,
                (unsigned long long)peer_ep_handle->iid,
                device->common_device.gid_info[portid - 1].local_gid_index, roce_version,
                ibgda_state->common.options->IB_SL, tclass->value,
                ah_attr.dlid, errno, strerror(errno));
        } else {
            NVSHMEMI_ERROR_JMP(
                status, NVSHMEMX_ERROR_INTERNAL, out,
                "IBGDA AH create failed during RC QP INIT->RTR setup: device %s port %d "
                "link_layer %s lid %u local_qpn %u remote_qpn %u remote_lid %u dlid %u sl %d "
                "errno %d (%s)\n",
                device->common_device.dev->name, portid,
                nvshmemt_ib_common_link_layer_name(port_attr->link_layer), port_attr->lid, ep->qpn,
                peer_ep_handle->qpn, peer_ep_handle->lid, ah_attr.dlid,
                ibgda_state->common.options->IB_SL, errno, strerror(errno));
        }
    }

    dv.ah.in = ah;
    dv.ah.out = &dah;
    status = mlx5dv_ftable.mlx5dv_internal_init_obj(&dv, MLX5DV_OBJ_AH);
    if (status) {
        int destroy_status = ftable.destroy_ah(ah);
        if (destroy_status) {
            NVSHMEMI_ERROR_PRINT(
                "IBGDA AH destroy failed after RC mlx5dv initialization failure: device %s "
                "port %d local_qpn %u remote_qpn %u init_status %d (%s) "
                "destroy_status %d (%s)\n",
                device->common_device.dev->name, portid, ep->qpn, peer_ep_handle->qpn, status,
                strerror(status), destroy_status, strerror(destroy_status));
        }
        NVSHMEMI_ERROR_JMP(
            status, NVSHMEMX_ERROR_INTERNAL, out,
            "IBGDA AH mlx5dv initialization failed during RC QP INIT->RTR setup: device %s "
            "port %d local_qpn %u remote_qpn %u remote_gid 0x%llx:0x%llx gid_index %d "
            "status %d (%s)\n",
            device->common_device.dev->name, portid, ep->qpn, peer_ep_handle->qpn,
            (unsigned long long)peer_ep_handle->spn, (unsigned long long)peer_ep_handle->iid,
            device->common_device.gid_info[portid - 1].local_gid_index, status, strerror(status));
    }

    if (port_attr->link_layer == IBV_LINK_LAYER_INFINIBAND) {
        DEVX_SET(qpc, qpc, primary_address_path.mlid, 0);
        DEVX_SET(qpc, qpc, primary_address_path.tclass, tclass->value);
        DEVX_SET(qpc, qpc, primary_address_path.rlid, ah_attr.dlid);
        DEVX_SET(qpc, qpc, primary_address_path.sl, ibgda_state->common.options->IB_SL);
        DEVX_SET(qpc, qpc, primary_address_path.grh, ah_attr.is_global);
        if (ah_attr.is_global) {
            memcpy(DEVX_ADDR_OF(qpc, qpc, primary_address_path.rgid_rip), &dah.av->rgid,
                   sizeof(dah.av->rgid));
            DEVX_SET(qpc, qpc, primary_address_path.hop_limit, ah_attr.grh.hop_limit);
            DEVX_SET(qpc, qpc, primary_address_path.src_addr_index,
                     device->common_device.gid_info[portid - 1].local_gid_index);
        }
    } else if (port_attr->link_layer == IBV_LINK_LAYER_ETHERNET) {
        memcpy(DEVX_ADDR_OF(qpc, qpc, primary_address_path.rmac_47_32), &dah.av->rmac,
               sizeof(dah.av->rmac));
        DEVX_SET(qpc, qpc, primary_address_path.hop_limit, IBGDA_GRH_HOP_LIMIT);
        DEVX_SET(qpc, qpc, primary_address_path.src_addr_index,
                 device->common_device.gid_info[portid - 1].local_gid_index);
        DEVX_SET(qpc, qpc, primary_address_path.eth_prio, ibgda_state->common.options->IB_SL);
        DEVX_SET(qpc, qpc, primary_address_path.udp_sport, ah_attr.dlid);
        DEVX_SET(qpc, qpc, primary_address_path.dscp, tclass->value >> 2);
        memcpy(DEVX_ADDR_OF(qpc, qpc, primary_address_path.rgid_rip), &dah.av->rgid,
               sizeof(dah.av->rgid));
    }

    ep->ah = ah;

    if (device->enable_multi_path) {
        DEVX_SET(qpc, qpc, dp_ordering_1, 1);
        DEVX_SET(qpc, qpc, dp_ordering_force, 1);
    }

    status = mlx5dv_ftable.mlx5dv_internal_devx_obj_modify(ep->devx_qp, cmd_in, sizeof(cmd_in), cmd_out, sizeof(cmd_out));
    if (status) {
        init2rtr_errno = errno;
        NVSHMEMI_ERROR_JMP(
            status, NVSHMEMX_ERROR_INTERNAL, out,
            "IBGDA QP modify INIT->RTR failed: type %s device %s port %d link_layer %s "
            "local_qpn %u remote_qpn %u lid %u remote_lid %u remote_gid 0x%llx:0x%llx "
            "gid_index %d mtu %d rq_psn %u min_rnr_timer %u max_rd_atomic %d av_rlid %u "
            "av_udp_sport %u av_src_addr_index %u av_hop_limit %u sl %d traffic_class %d "
            "ret %d errno %d (%s) devx_status 0x%x syndrome 0x%x\n",
            ibgda_qp_type_name(ep->qp_type), device->common_device.dev->name, portid,
            nvshmemt_ib_common_link_layer_name(port_attr->link_layer), ep->qpn, peer_ep_handle->qpn,
            port_attr->lid, peer_ep_handle->lid, (unsigned long long)peer_ep_handle->spn,
            (unsigned long long)peer_ep_handle->iid,
            device->common_device.gid_info[portid - 1].local_gid_index, port_attr->active_mtu,
            DEVX_GET(qpc, qpc, next_rcv_psn), DEVX_GET(qpc, qpc, min_rnr_nak),
            device->common_device.device_attr.max_qp_rd_atom,
            DEVX_GET(qpc, qpc, primary_address_path.rlid),
            DEVX_GET(qpc, qpc, primary_address_path.udp_sport),
            DEVX_GET(qpc, qpc, primary_address_path.src_addr_index),
            DEVX_GET(qpc, qpc, primary_address_path.hop_limit), ibgda_state->common.options->IB_SL,
            tclass->value, status, init2rtr_errno,
            strerror(init2rtr_errno), DEVX_GET(init2rtr_qp_out, cmd_out, status),
            DEVX_GET(init2rtr_qp_out, cmd_out, syndrome));
    }
out:
    return status;
}

static int ibgda_mlx5_qp_rtr2rts(nvshmemt_ibgda_state_t *ibgda_state, struct ibgda_ep *ep,
                                 const struct ibgda_device *device) {
    int status = 0;
    int rtr2rts_errno = 0;

    uint8_t cmd_in[DEVX_ST_SZ_BYTES(rtr2rts_qp_in)] = {
        0,
    };
    uint8_t cmd_out[DEVX_ST_SZ_BYTES(rtr2rts_qp_out)] = {
        0,
    };

    void *qpc;

    assert(ep->qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_DCI ||
           ep->qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_RC);

    DEVX_SET(rtr2rts_qp_in, cmd_in, opcode, MLX5_CMD_OP_RTR2RTS_QP);
    DEVX_SET(rtr2rts_qp_in, cmd_in, qpn, ep->qpn);

    qpc = DEVX_ADDR_OF(rtr2rts_qp_in, cmd_in, qpc);
    DEVX_SET(qpc, qpc, log_ack_req_freq, 0x0);  // Ack every packet
    DEVX_SET(qpc, qpc, log_sra_max,
             IBGDA_ILOG2_OR0(device->common_device.device_attr.max_qp_rd_atom));
    DEVX_SET(qpc, qpc, next_send_psn, 0x0);
    DEVX_SET(qpc, qpc, retry_count, ibgda_state->common.options->IB_RETRY_CNT);
    DEVX_SET(qpc, qpc, rnr_retry, 7);
    DEVX_SET(qpc, qpc, primary_address_path.ack_timeout, ibgda_state->common.options->IB_TIMEOUT);

    status = mlx5dv_ftable.mlx5dv_internal_devx_obj_modify(ep->devx_qp, cmd_in, sizeof(cmd_in), cmd_out, sizeof(cmd_out));
    rtr2rts_errno = errno;
    NVSHMEMI_NZ_ERROR_JMP(
        status, NVSHMEMX_ERROR_INTERNAL, out,
        "IBGDA QP modify RTR->RTS failed: type %s device %s port %d local_qpn %u "
        "max_rd_atomic %d retry_count %u rnr_retry %u ack_timeout %u ret %d errno %d (%s) "
        "devx_status 0x%x syndrome 0x%x\n",
        ibgda_qp_type_name(ep->qp_type), device->common_device.dev->name, ep->portid, ep->qpn,
        device->common_device.device_attr.max_qp_rd_atom, DEVX_GET(qpc, qpc, retry_count),
        DEVX_GET(qpc, qpc, rnr_retry), DEVX_GET(qpc, qpc, primary_address_path.ack_timeout), status,
        rtr2rts_errno, strerror(rtr2rts_errno), DEVX_GET(rtr2rts_qp_out, cmd_out, status),
        DEVX_GET(rtr2rts_qp_out, cmd_out, syndrome));

out:
    return status;
}

static int ibgda_mlx5_create_qp_shared_objects(struct ibgda_device *device) {
    int status = 0;

    struct ibv_context *context = device->common_device.context;
    struct ibv_pd *pd = device->common_device.pd;
    size_t num_wqebb = ibgda_round_up_pow2_or_0(ibgda_qp_depth);
    // Todo: reduce the size of wq buffer.
    size_t wq_buf_size_per_qp = num_wqebb * MLX5_SEND_WQE_BB * 2;  // num_wqebb is always a power of 2

    struct ibv_srq *srq = NULL;
    struct ibv_srq_init_attr srq_init_attr;

    struct ibv_cq *recv_cq = NULL;

    mlx5dv_obj dv_obj;
    struct mlx5dv_pd dvpd;
    struct mlx5dv_cq dvscq;
    struct mlx5dv_cq dvrcq;
    struct mlx5dv_srq dvsrq;

    int pdn = 0;
    int srqn = 0;
    int rcqn = 0;

    assert(ibgda_qp_depth > 0);

    // Initialization
    memset(&srq_init_attr, 0, sizeof(srq_init_attr));
    memset(&dvpd, 0, sizeof(dvpd));
    memset(&dvscq, 0, sizeof(dvscq));
    memset(&dvrcq, 0, sizeof(dvrcq));
    memset(&dvsrq, 0, sizeof(dvsrq));

    // Query pdn
    memset(&dv_obj, 0, sizeof(dv_obj));
    dv_obj.pd.in = pd;
    dv_obj.pd.out = &dvpd;

    status = mlx5dv_ftable.mlx5dv_internal_init_obj(&dv_obj, MLX5DV_OBJ_PD);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                          "mlx5dv PD initialization failed.\n");

    pdn = dvpd.pdn;

    // Create srq on host memory.
    srq_init_attr.attr.max_wr = ibgda_srq_depth;
    srq_init_attr.attr.max_sge = 1;

    srq = ftable.create_srq(pd, &srq_init_attr);
    NVSHMEMI_NULL_ERROR_JMP(srq, status, NVSHMEMX_ERROR_INTERNAL, out, "ibv_create_srq failed.\n");

    memset(&dv_obj, 0, sizeof(dv_obj));
    dvsrq.comp_mask = MLX5DV_SRQ_MASK_SRQN;
    dv_obj.srq.in = srq;
    dv_obj.srq.out = &dvsrq;

    status = mlx5dv_ftable.mlx5dv_internal_init_obj(&dv_obj, MLX5DV_OBJ_SRQ);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                          "mlx5dv SRQ initialization failed.\n");

    srqn = dvsrq.srqn;
    NVSHMEMI_EQ_ERROR_JMP(srqn, 0, NVSHMEMX_ERROR_INTERNAL, out,
                          "Unable to allocate SRQ for your device. "
                          "This may occur if your ofed is older than version 5.0.\n");

    // Create recv_cq on host memory.
    recv_cq = ftable.create_cq(context, ibgda_srq_depth, NULL, NULL, 0);
    NVSHMEMI_NULL_ERROR_JMP(recv_cq, status, NVSHMEMX_ERROR_INTERNAL, out,
                            "ibv_create_cq for recv_cq failed.\n");

    memset(&dv_obj, 0, sizeof(dv_obj));
    dv_obj.cq.in = recv_cq;
    dv_obj.cq.out = &dvrcq;

    status = mlx5dv_ftable.mlx5dv_internal_init_obj(&dv_obj, MLX5DV_OBJ_CQ);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                          "mlx5dv RCQ initialization failed.\n");

    rcqn = dvrcq.cqn;

    // Output
    device->qp_shared_object.srq = srq;
    device->qp_shared_object.recv_cq = recv_cq;
    device->qp_shared_object.pdn = pdn;
    device->qp_shared_object.srqn = srqn;
    device->qp_shared_object.rcqn = rcqn;
    device->qp_shared_object.wq_buf_size_per_qp = wq_buf_size_per_qp;

out:
    if (status) {
        if (recv_cq) ftable.destroy_cq(recv_cq);
        if (srq) ftable.destroy_srq(srq);
    }
    return status;
}

static int ibgda_mlx5_create_qp(nvshmemt_ibgda_state_t *ibgda_state, struct ibgda_ep **ep_ptr,
                                struct ibgda_device *device, int portid, uint32_t qp_idx,
                                nvshmemi_ibgda_device_qp_type_t qp_type, bool shared_rq = true) {
    struct ibv_pd *pd = device->common_device.pd;
    struct ibv_context *context = pd->context;
    struct ibgda_ep *ep = NULL;
    void *qp_context;

    uint8_t cmd_in[DEVX_ST_SZ_BYTES(create_qp_in)] = {
        0,
    };
    uint8_t cmd_out[DEVX_ST_SZ_BYTES(create_qp_out)] = {
        0,
    };

    uint8_t cmd_cap_in[DEVX_ST_SZ_BYTES(query_hca_cap_in)] = {
        0,
    };
    uint8_t cmd_cap_out[DEVX_ST_SZ_BYTES(query_hca_cap_out)] = {
        0,
    };
    void *cap;

    struct ibgda_mem_object *uar_mobject = NULL;

    int cqe_version = 0;

    struct ibgda_cq *send_cq = NULL;
    struct ibgda_cq *recv_cq = NULL;

    size_t num_wqebb = ibgda_round_up_pow2_or_0(ibgda_qp_depth);
    /* device->enable_multi_path is decided by the caller before RC QP creation. With
       out-of-order data placement the RQ must be able to absorb twice the depth. */
    bool mp_flag = device->enable_multi_path;
    size_t num_recv_wqe = (qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_RC && mp_flag)
                              ? ibgda_qp_depth * 2
                              : ibgda_qp_depth;
    size_t recv_wqe_size = 16;

    int status = 0;

    assert(qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_DCI ||
           qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_RC);

    if (qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_RC && !shared_rq && mp_flag &&
        ibgda_qp_depth > IBGDA_MLX5_MAX_PRIVATE_MULTIPATH_RQ_DEPTH) {
        NVSHMEMI_ERROR_JMP(
            status, NVSHMEMX_ERROR_INVALID_VALUE, out,
            "NVSHMEM_QP_DEPTH must be at most %zu when IBGDA multi-path uses a private RQ.\n",
            IBGDA_MLX5_MAX_PRIVATE_MULTIPATH_RQ_DEPTH);
    }

    DEVX_SET(query_hca_cap_in, cmd_cap_in, opcode, MLX5_CMD_OP_QUERY_HCA_CAP);
    DEVX_SET(
        query_hca_cap_in, cmd_cap_in, op_mod,
        MLX5_SET_HCA_CAP_OP_MOD_GENERAL_DEVICE | (MLX5_CAP_GENERAL << 1) | HCA_CAP_OPMOD_GET_CUR);

    status = mlx5dv_ftable.mlx5dv_internal_devx_general_cmd(context, cmd_cap_in, sizeof(cmd_cap_in), cmd_cap_out,
                                     sizeof(cmd_cap_out));
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                          "mlx5dv_devx_general_cmd for hca cap failed.\n");

    cap = DEVX_ADDR_OF(query_hca_cap_out, cmd_cap_out, capability.cmd_hca_cap);
    cqe_version = DEVX_GET(cmd_hca_cap, cap, cqe_version);
    if (cqe_version != 1) {
        NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_NOT_SUPPORTED, out,
                           "hca_cap.cqe_version != 1 is not supported.\n");
    }

    // Create send_cq on GPU memory.
    status = ibgda_create_cq(ibgda_state, &send_cq, device);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "ibgda_create_cq failed.\n");

    if (qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_RC) {
        status = ibgda_create_cq(ibgda_state, &recv_cq, device);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "ibgda_create_cq failed.\n");
    }

    // Allocate and map UAR. This will be used as a DB/BF register.
    status = ibgda_alloc_and_map_qp_uar(context, ibgda_nic_handler, &uar_mobject,
                                        ibgda_nic_handler != IBGDA_NIC_HANDLER_GPU);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                          "ibgda_alloc_and_map_qp_uar failed\n");

    ep = (struct ibgda_ep *)calloc(1, sizeof(struct ibgda_ep));
    NVSHMEMI_NULL_ERROR_JMP(ep, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "Unable to allocate mem for ep.\n");

    if (qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_RC) {
        status = ibgda_rc_create_internal_buffer(ep, ibgda_state, device);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                              "ibgda_rc_create_internal_buffer failed.\n");
        status = ibgda_create_qp_mobjects(&ep->qp_ctrl, ibgda_state, device, 1);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                              "ibgda_create_qp_mobjects failed.\n");
    } else {
        ep = (struct ibgda_ep *)calloc(1, sizeof(struct ibgda_ep));
        NVSHMEMI_NULL_ERROR_JMP(ep, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                                "Unable to allocate mem for ep.\n");
        ep->qp_ctrl.wq_mobject = device->dci.dci_ctrl.wq_mobject;
        ep->qp_ctrl.wq_offset = device->dci.cur_wq_off;

        ep->qp_ctrl.dbr_mobject = device->dci.dci_ctrl.dbr_mobject;
        ep->qp_ctrl.dbr_offset = device->dci.cur_dbr_off;

        ep->qp_ctrl.prod_idx_mobject = device->dci.dci_ctrl.prod_idx_mobject;
        ep->qp_ctrl.prod_idx_cache = device->dci.dci_ctrl.prod_idx_cache;
        ep->qp_ctrl.prod_idx_snapshot = device->dci.dci_ctrl.prod_idx_snapshot;

        device->dci.cur_wq_off += device->qp_shared_object.wq_buf_size_per_qp;
        device->dci.cur_dbr_off += IBGDA_DBRSIZE;
    }

    DEVX_SET(create_qp_in, cmd_in, opcode, MLX5_CMD_OP_CREATE_QP);
    DEVX_SET(create_qp_in, cmd_in, wq_umem_id, ep->qp_ctrl.wq_mobject->umem->umem_id);  // WQ buffer
    DEVX_SET64(create_qp_in, cmd_in, wq_umem_offset, ep->qp_ctrl.wq_offset);
    DEVX_SET(create_qp_in, cmd_in, wq_umem_valid,
             IBGDA_MLX5_UMEM_VALID_ENABLE);  // Enable wq_umem_id

    qp_context = DEVX_ADDR_OF(create_qp_in, cmd_in, qpc);
    DEVX_SET(qpc, qp_context, st,
             qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_DCI ? IBGDA_MLX5_QPC_ST_DCI
                                                          : IBGDA_MLX5_QPC_ST_RC);
    DEVX_SET(qpc, qp_context, pm_state, MLX5_QPC_PM_STATE_MIGRATED);
    DEVX_SET(qpc, qp_context, pd, device->qp_shared_object.pdn);
    DEVX_SET(qpc, qp_context, uar_page, uar_mobject->uar->page_id);  // BF register
    DEVX_SET(qpc, qp_context, cqn_snd, send_cq->cqn);
    DEVX_SET(qpc, qp_context, cqn_rcv, qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_RC ? recv_cq->cqn : device->qp_shared_object.rcqn);
    DEVX_SET(qpc, qp_context, log_sq_size, IBGDA_ILOG2_OR0(num_wqebb));
    DEVX_SET(qpc, qp_context, cs_req, 0);                                     // Disable CS Request
    DEVX_SET(qpc, qp_context, cs_res, 0);                                     // Disable CS Response
    DEVX_SET(qpc, qp_context, dbr_umem_valid, IBGDA_MLX5_UMEM_VALID_ENABLE);  // Enable dbr_umem_id
    DEVX_SET64(
        qpc, qp_context, dbr_addr,
        ep->qp_ctrl
            .dbr_offset);  // Offset of dbr_umem_id (behavior changed because of dbr_umem_valid)
    DEVX_SET(qpc, qp_context, dbr_umem_id, ep->qp_ctrl.dbr_mobject->umem->umem_id);  // DBR buffer
    DEVX_SET(qpc, qp_context, user_index, qp_idx);
    DEVX_SET(qpc, qp_context, page_offset, 0);
    if (shared_rq || qp_type != NVSHMEMI_IBGDA_DEVICE_QP_TYPE_RC) {
        DEVX_SET(qpc, qp_context, rq_type, IBGDA_SRQ_TYPE_VALUE);        // Shared Receive Queue, DC must use this.
        DEVX_SET(qpc, qp_context, srqn_rmpn_xrqn, device->qp_shared_object.srqn);
        DEVX_SET(qpc, qp_context, log_rq_size, 0);
    } else {
        DEVX_SET(qpc, qp_context, rq_type, 0);        // Regular recv queue
        DEVX_SET(qpc, qp_context, log_rq_size, IBGDA_ILOG2(num_recv_wqe)); // 4 wqe
        DEVX_SET(qpc, qp_context, log_rq_stride, IBGDA_ILOG2(recv_wqe_size) - 4); // max recv wqe size = 16B
    }

    ep->devx_qp = mlx5dv_ftable.mlx5dv_internal_devx_obj_create(context, cmd_in, sizeof(cmd_in), cmd_out, sizeof(cmd_out));
    NVSHMEMI_NULL_ERROR_JMP(
        ep->devx_qp, status, NVSHMEMX_ERROR_INTERNAL, out,
        "IBGDA QP create failed: type %s qp_idx %u device %s port %d link_layer %s "
        "lid %u qp_depth %zu qpc_st %u rq_type %u log_sq_size %u log_rq_size %u "
        "pdn %d srqn %d scqn %u rcqn %d wq_umem_id %u dbr_umem_id %u wq_offset %ld "
        "dbr_offset %ld devx_status 0x%x syndrome 0x%x errno %d (%s)\n",
        ibgda_qp_type_name(qp_type), qp_idx, device->common_device.dev->name, portid,
        nvshmemt_ib_common_link_layer_name(device->common_device.port_attr[portid - 1].link_layer),
        device->common_device.port_attr[portid - 1].lid, num_wqebb, DEVX_GET(qpc, qp_context, st),
        DEVX_GET(qpc, qp_context, rq_type), DEVX_GET(qpc, qp_context, log_sq_size),
        DEVX_GET(qpc, qp_context, log_rq_size), device->qp_shared_object.pdn,
        device->qp_shared_object.srqn, send_cq->cqn, device->qp_shared_object.rcqn,
        ep->qp_ctrl.wq_mobject->umem->umem_id, ep->qp_ctrl.dbr_mobject->umem->umem_id,
        (long)ep->qp_ctrl.wq_offset, (long)ep->qp_ctrl.dbr_offset,
        DEVX_GET(create_qp_out, cmd_out, status), DEVX_GET(create_qp_out, cmd_out, syndrome), errno,
        strerror(errno));

    ep->qpn = DEVX_GET(create_qp_out, cmd_out, qpn);
    ep->portid = portid;

    if (shared_rq || qp_type != NVSHMEMI_IBGDA_DEVICE_QP_TYPE_RC) {
      ep->sq_cnt = num_wqebb;
      ep->sq_buf_offset = 0;

      ep->rq_cnt = num_recv_wqe;
      ep->rq_buf_offset = num_wqebb * 64;
    } else {
      ep->sq_cnt = num_wqebb;
      ep->sq_buf_offset = num_recv_wqe * recv_wqe_size;

      ep->rq_cnt = num_recv_wqe;
      ep->rq_buf_offset = 0;
    }

    ep->uar_mobject = uar_mobject;

    ep->send_cq = send_cq;
    ep->recv_cq = recv_cq;

    ep->qp_type = qp_type;

    ep->user_index = qp_idx;

    *ep_ptr = ep;

out:
    if (status) {
        if (uar_mobject) ibgda_unmap_and_free_qp_uar(uar_mobject);
        if (send_cq) ibgda_destroy_cq(send_cq);
        if (recv_cq) ibgda_destroy_cq(recv_cq);
        if (ep) free(ep);
    }

    return status;
}


static int ibgda_mlx5_destroy_cq(struct ibgda_cq *cq) {
    int status = cq->devx_cq ? mlx5dv_ftable.mlx5dv_internal_devx_obj_destroy(cq->devx_cq) : 0;
    if (status) NVSHMEMI_ERROR_PRINT("mlx5 destroy_cq failed.\n");
    if (cq->uar) mlx5dv_ftable.mlx5dv_internal_devx_free_uar(cq->uar);
    int buffer_status = ibgda_destroy_cq_mobjects(cq);
    if (!status) status = buffer_status;
    free(cq);
    return status ? NVSHMEMX_ERROR_INTERNAL : NVSHMEMX_SUCCESS;
}

static int ibgda_mlx5_create_qp_shared(nvshmemt_ibgda_state_t *, struct ibgda_device *device,
                                       int, int) {
    return ibgda_mlx5_create_qp_shared_objects(device);
}

static int ibgda_mlx5_destroy_ep(struct ibgda_ep *ep) {
    if (ep->qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_DCT) {
        if (ep->ib_qp && ftable.destroy_qp(ep->ib_qp))
            NVSHMEMI_ERROR_PRINT("ibv_destroy_qp failed.\n");
    } else {
        if (ep->devx_qp) mlx5dv_ftable.mlx5dv_internal_devx_obj_destroy(ep->devx_qp);
        ibgda_unmap_and_free_qp_uar(ep->uar_mobject);
    }
    return NVSHMEMX_SUCCESS;
}

static void ibgda_mlx5_populate_device_qp(nvshmemi_ibgda_device_qp_t *dev_qp,
                                         const struct ibgda_device *device,
                                         const struct ibgda_ep *ep, int ep_idx) {
    const struct ibgda_qp_control_structures *qp_ctrl = &ep->qp_ctrl;
    assert(qp_ctrl->wq_mobject->has_gpu_mapping);
    dev_qp->data_path_type = QP_DATA_PATH_MLX5;
    uintptr_t ibuf_dci_start;
    size_t size_per_dci = NVSHMEMI_IBGDA_IBUF_SLOT_SIZE *
        (ibgda_num_fetch_slots_per_dci + IBGDA_IBUF_RESERVED_SLOTS);
    bool mp_flag = device->enable_multi_path;
    dev_qp->tx_wq.wqe =
        (void *)((uintptr_t)qp_ctrl->wq_mobject->aligned.gpu_ptr + qp_ctrl->wq_offset + ep->sq_buf_offset);

    if (ibgda_nic_handler == IBGDA_NIC_HANDLER_GPU) {
        assert(qp_ctrl->dbr_mobject->has_gpu_mapping);
        dev_qp->tx_wq.dbrec = (__be32 *)((uintptr_t)qp_ctrl->dbr_mobject->aligned.gpu_ptr +
                                         qp_ctrl->dbr_offset + sizeof(__be32));

        assert(ep->uar_mobject->has_gpu_mapping);
        dev_qp->tx_wq.bf = (void *)ep->uar_mobject->aligned.gpu_ptr;
    } else {
        if (ep->qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_DCI) {
            dev_qp->tx_wq.bf = (void *)((uintptr_t)qp_ctrl->prod_idx_mobject->aligned.gpu_ptr +
                                        (device->dci.num_eps + ep_idx) * sizeof(uint64_t));
        } else {
            dev_qp->tx_wq.bf = (void *)((uintptr_t)qp_ctrl->prod_idx_mobject->aligned.gpu_ptr);
        }
    }

    dev_qp->tx_wq.nwqes = ep->sq_cnt;
    if (ep->qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_RC) {
        /* With multi-path the RQ is allocated at twice the depth, but only half of
           it may be consumed. */
        dev_qp->rx_wq.nwqes = mp_flag ? ep->rq_cnt / 2 : ep->rq_cnt;
        dev_qp->rx_wq.wqe = (void *)((uintptr_t)qp_ctrl->wq_mobject->aligned.gpu_ptr + qp_ctrl->wq_offset + ep->rq_buf_offset);
        dev_qp->rx_wq.dbrec = (__be32 *)((uintptr_t)qp_ctrl->dbr_mobject->aligned.gpu_ptr + qp_ctrl->dbr_offset);
        dev_qp->rx_wq.bf = (void *)ep->uar_mobject->aligned.gpu_ptr;
    }

    ibuf_dci_start = (uintptr_t)device->dci.dci_ctrl.internal_buf.mem_object->aligned.gpu_ptr;

    if (ep->qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_DCI) {
        dev_qp->ibuf.buf = (void *)(ibuf_dci_start + (size_per_dci * ep->user_index));
        dev_qp->ibuf.nslots = ibgda_num_fetch_slots_per_dci;
        dev_qp->ibuf.lkey = htobe32(device->dci.dci_ctrl.internal_buf.mem_handle->lkey);
        dev_qp->ibuf.rkey = htobe32(device->dci.dci_ctrl.internal_buf.mem_handle->rkey);
    } else if (ep->qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_RC) {
        dev_qp->ibuf.buf = (void *)(ep->qp_ctrl.internal_buf.mem_object->aligned.gpu_ptr);
        dev_qp->ibuf.nslots = ibgda_num_fetch_slots_per_rc;
        dev_qp->ibuf.lkey = htobe32(ep->qp_ctrl.internal_buf.mem_handle->lkey);
        dev_qp->ibuf.rkey = htobe32(ep->qp_ctrl.internal_buf.mem_handle->rkey);
    }

}

static int ibgda_mlx5_reg_mem_handle(nvshmemt_ibgda_state_t *state,
                                       struct ibgda_device *device,
                                       nvshmem_mem_handle_t *handle, void *buf, size_t length,
                                       bool local_only, void *alias_va_ptr) {
    return nvshmemt_mlx5_reg_mem_handle(
        &ftable, &mlx5dv_ftable, device->common_device.pd, handle, buf, length, local_only,
        state->dmabuf_support_for_data_buffers, ibgda_hggc_syms, state->common.log_level,
        state->common.options->IB_ENABLE_RELAXED_ORDERING,
        device->common_device.data_direct, alias_va_ptr);
}

static __be32 ibgda_mlx5_device_key(uint32_t key) { return htobe32(key); }

static int ibgda_mlx5_destroy_dct_shared_objects(struct ibgda_device *device) {
    int status = 0;

    if (device->dct.ah) {
        status = ftable.destroy_ah(device->dct.ah);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "destroy_ah failed.\n");
    }
    if (device->dct.send_cq) {
        status = ftable.destroy_cq(device->dct.send_cq);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                              "destroy_cq failed for send_cq.\n");
    }
    if (device->dct.recv_cq) {
        status = ftable.destroy_cq(device->dct.recv_cq);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                              "destroy_cq failed for recv_cq.\n");
    }
    if (device->dct.srq) {
        status = ftable.destroy_srq(device->dct.srq);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                              "destroy_srq failed for dct.srq.\n");
    }
    if (device->dct.pd) {
        status = ftable.dealloc_pd(device->dct.pd);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                              "ibv_dealloc_pd failed for dct.pd.\n");
    }

out:
    return status;
}

static int ibgda_mlx5_create_dct_shared_objects(nvshmemt_ibgda_state_t *ibgda_state,
                                           struct ibgda_device *device, int portid) {
    int status = 0;

    const struct ibv_port_attr *port_attr = device->common_device.port_attr + (portid - 1);
    const struct ibgda_traffic_class_config *tclass =
        mlx5_get_traffic_class_config(device, portid);
    struct ibv_context *context = device->common_device.context;

    struct ibv_pd *pd = NULL;
    struct ibv_parent_domain_init_attr pd_init_attr;

    struct ibv_srq *srq = NULL;
    struct ibv_srq_init_attr srq_init_attr;

    struct ibv_cq *send_cq = NULL;
    struct ibv_cq *recv_cq = NULL;

    struct ibv_ah *ah = NULL;
    struct mlx5dv_ah dah = {};
    struct ibv_ah_attr ah_attr;
    struct mlx5dv_obj dv = {};

    memset(&ah_attr, 0, sizeof(ah_attr));

    auto set_grh_fields = [&]() {
        ah_attr.is_global = 1;
        ah_attr.grh.dgid.global.subnet_prefix =
            device->common_device.gid_info[portid - 1].local_gid.global.subnet_prefix;
        ah_attr.grh.dgid.global.interface_id =
            device->common_device.gid_info[portid - 1].local_gid.global.interface_id;
        ah_attr.grh.flow_label = 0;
        ah_attr.grh.sgid_index = device->common_device.gid_info[portid - 1].local_gid_index;
        ah_attr.grh.traffic_class = tclass->value;
        ah_attr.grh.hop_limit = IBGDA_GRH_HOP_LIMIT;
    };

    bool support_half_av_seg;
    int hca_support_compact_address_vector;

    uint8_t cmd_cap_in[DEVX_ST_SZ_BYTES(query_hca_cap_in)] = {
        0,
    };
    uint8_t cmd_cap_out[DEVX_ST_SZ_BYTES(query_hca_cap_out)] = {
        0,
    };
    void *cap;

    DEVX_SET(query_hca_cap_in, cmd_cap_in, opcode, MLX5_CMD_OP_QUERY_HCA_CAP);
    DEVX_SET(
        query_hca_cap_in, cmd_cap_in, op_mod,
        MLX5_SET_HCA_CAP_OP_MOD_GENERAL_DEVICE | (MLX5_CAP_GENERAL << 1) | HCA_CAP_OPMOD_GET_CUR);

    status = mlx5dv_ftable.mlx5dv_internal_devx_general_cmd(context, cmd_cap_in, sizeof(cmd_cap_in), cmd_cap_out,
                                     sizeof(cmd_cap_out));
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                          "mlx5dv_devx_general_cmd for hca cap failed.\n");

    cap = DEVX_ADDR_OF(query_hca_cap_out, cmd_cap_out, capability.cmd_hca_cap);
    hca_support_compact_address_vector = DEVX_GET(cmd_hca_cap, cap, compact_address_vector);

    memset(&pd_init_attr, 0, sizeof(pd_init_attr));
    memset(&srq_init_attr, 0, sizeof(srq_init_attr));

    pd_init_attr.pd = device->common_device.pd;
    pd = ibv_alloc_parent_domain(context, &pd_init_attr);
    NVSHMEMI_NULL_ERROR_JMP(pd, status, NVSHMEMX_ERROR_INTERNAL, out,
                            "ibv_alloc_parent_domain failed.\n");

    srq_init_attr.attr.max_wr = ibgda_srq_depth;
    srq_init_attr.attr.max_sge = 1;

    srq = ftable.create_srq(pd, &srq_init_attr);
    NVSHMEMI_NULL_ERROR_JMP(srq, status, NVSHMEMX_ERROR_INTERNAL, out, "ibv_create_srq failed.\n");

    send_cq = ftable.create_cq(context, ibgda_srq_depth, NULL, NULL, 0);
    NVSHMEMI_NULL_ERROR_JMP(send_cq, status, NVSHMEMX_ERROR_INTERNAL, out,
                            "ibv_create_cq for send_cq failed.\n");

    recv_cq = ftable.create_cq(context, ibgda_srq_depth, NULL, NULL, 0);
    NVSHMEMI_NULL_ERROR_JMP(recv_cq, status, NVSHMEMX_ERROR_INTERNAL, out,
                            "ibv_create_cq for recv_cq failed.\n");

    /* GRH is needed for RoCE (lid == 0) and GRH-only IB ports. For other IB ports, the
     * DCT self-AH uses LID routing; the connecting RC initiator independently determines
     * GRH need via subnet comparison. If an OFED stack rejects the IB LID-only AH, retry
     * with GRH below. */
    if (ibgda_state->common.options->IB_FORCE_GRH || port_attr->lid == 0 ||
        nvshmemt_ib_common_port_requires_grh(port_attr)) {
        set_grh_fields();
        support_half_av_seg = false;
    } else {
        /* Pure IB without GRH. */
        assert(port_attr->link_layer == IBV_LINK_LAYER_INFINIBAND);
        ah_attr.dlid = port_attr->lid; /* self-AH for DCT: local LID is correct here */
        ah_attr.is_global = 0;
        support_half_av_seg = hca_support_compact_address_vector;
    }
    ah_attr.sl = ibgda_state->common.options->IB_SL;
    ah_attr.src_path_bits = 0;
    ah_attr.port_num = portid;

    ah = ftable.create_ah(device->common_device.pd, &ah_attr);
    if (!ah && errno == EINVAL && port_attr->link_layer == IBV_LINK_LAYER_INFINIBAND &&
        !ah_attr.is_global) {
        set_grh_fields();
        support_half_av_seg = false;
        ah = ftable.create_ah(device->common_device.pd, &ah_attr);
    }
    if (!ah) {
        if (ah_attr.is_global) {
            NVSHMEMI_ERROR_JMP(
                status, NVSHMEMX_ERROR_INTERNAL, out,
                "IBGDA AH create failed during DCT setup: device %s port %d link_layer %s "
                "lid %u local_gid 0x%llx:0x%llx gid_index %d sl %d traffic_class %d "
                "errno %d (%s)\n",
                device->common_device.dev->name, portid,
                nvshmemt_ib_common_link_layer_name(port_attr->link_layer), port_attr->lid,
                (unsigned long long)ah_attr.grh.dgid.global.subnet_prefix,
                (unsigned long long)ah_attr.grh.dgid.global.interface_id,
                device->common_device.gid_info[portid - 1].local_gid_index,
                ibgda_state->common.options->IB_SL, tclass->value,
                errno, strerror(errno));
        } else {
            NVSHMEMI_ERROR_JMP(
                status, NVSHMEMX_ERROR_INTERNAL, out,
                "IBGDA AH create failed during DCT setup: device %s port %d link_layer %s "
                "lid %u dlid %u sl %d errno %d (%s)\n",
                device->common_device.dev->name, portid,
                nvshmemt_ib_common_link_layer_name(port_attr->link_layer), port_attr->lid,
                ah_attr.dlid, ibgda_state->common.options->IB_SL, errno, strerror(errno));
        }
    }

    dv.ah.in = ah;
    dv.ah.out = &dah;
    status = mlx5dv_ftable.mlx5dv_internal_init_obj(&dv, MLX5DV_OBJ_AH);
    if (status) {
        if (ah_attr.is_global) {
            NVSHMEMI_ERROR_JMP(
                status, NVSHMEMX_ERROR_INTERNAL, out,
                "IBGDA AH mlx5dv initialization failed during DCT setup: device %s port %d "
                "link_layer %s lid %u local_gid 0x%llx:0x%llx gid_index %d status %d (%s)\n",
                device->common_device.dev->name, portid,
                nvshmemt_ib_common_link_layer_name(port_attr->link_layer), port_attr->lid,
                (unsigned long long)ah_attr.grh.dgid.global.subnet_prefix,
                (unsigned long long)ah_attr.grh.dgid.global.interface_id,
                device->common_device.gid_info[portid - 1].local_gid_index, status,
                strerror(status));
        } else {
            NVSHMEMI_ERROR_JMP(
                status, NVSHMEMX_ERROR_INTERNAL, out,
                "IBGDA AH mlx5dv initialization failed during DCT setup: device %s port %d "
                "link_layer %s lid %u dlid %u status %d (%s)\n",
                device->common_device.dev->name, portid,
                nvshmemt_ib_common_link_layer_name(port_attr->link_layer), port_attr->lid,
                ah_attr.dlid, status, strerror(status));
        }
    }

    device->dct.pd = pd;
    device->dct.srq = srq;
    device->dct.send_cq = send_cq;
    device->dct.recv_cq = recv_cq;
    device->dct.ah = ah;
    memcpy(&device->dct.dah, &dah, sizeof(dah));
    memcpy(&device->dct.ah_attr, &ah_attr, sizeof(ah_attr));
    device->support_half_av_seg = support_half_av_seg;
out:
    if (status) {
        if (ah) ftable.destroy_ah(ah);
        if (recv_cq) ftable.destroy_cq(recv_cq);
        if (send_cq) ftable.destroy_cq(send_cq);
        if (srq) ftable.destroy_srq(srq);
        if (pd) ftable.dealloc_pd(pd);
    }
    return status;
}

static int ibgda_mlx5_create_dct(nvshmemt_ibgda_state_t *ibgda_state, struct ibgda_ep **ep_ptr,
                            const struct ibgda_device *device, int portid) {
    int status = 0;
    int flags;

    struct ibgda_ep *ep = NULL;
    struct ibv_qp *ib_qp = NULL;

    struct ibv_qp_init_attr_ex ib_qp_attr_ex;
    struct mlx5dv_qp_init_attr dv_init_attr;
    struct ibv_qp_attr ib_qp_attr;

    const struct ibv_port_attr *port_attr = device->common_device.port_attr + (portid - 1);
    const int pkey_index = ibgda_state->common.options->IB_PKEY_INDEX;

    if (pkey_index < 0 || pkey_index >= port_attr->pkey_tbl_len) {
        NVSHMEMI_ERROR_JMP(
            status, NVSHMEMX_ERROR_INVALID_VALUE, out,
            "Invalid NVSHMEM_IB_PKEY_INDEX %d for IBGDA DCT: expected 0 <= "
            "NVSHMEM_IB_PKEY_INDEX < pkey_tbl_len (%hu); device %s port %d link_layer %s "
            "lid %hu\n", pkey_index, port_attr->pkey_tbl_len, device->common_device.dev->name,
            portid, nvshmemt_ib_common_link_layer_name(port_attr->link_layer), port_attr->lid);
    }

    memset(&ib_qp_attr_ex, 0, sizeof(ib_qp_attr_ex));
    memset(&dv_init_attr, 0, sizeof(dv_init_attr));

    ep = (struct ibgda_ep *)calloc(1, sizeof(struct ibgda_ep));
    NVSHMEMI_NULL_ERROR_JMP(ep, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "Unable to allocate mem for ep.\n");

    dv_init_attr.comp_mask = MLX5DV_QP_INIT_ATTR_MASK_DC;
    dv_init_attr.dc_init_attr.dc_type = MLX5DV_DCTYPE_DCT;
    dv_init_attr.dc_init_attr.dct_access_key = IBGDA_DC_ACCESS_KEY;

    ib_qp_attr_ex.pd = device->dct.pd;
    ib_qp_attr_ex.comp_mask = IBV_QP_INIT_ATTR_PD;
    ib_qp_attr_ex.qp_type = IBV_QPT_DRIVER;
    ib_qp_attr_ex.srq = device->dct.srq;
    ib_qp_attr_ex.send_cq = device->dct.send_cq;
    ib_qp_attr_ex.recv_cq = device->dct.recv_cq;

    ib_qp_attr_ex.cap.max_send_wr = ibgda_state->common.options->QP_DEPTH;
    ib_qp_attr_ex.cap.max_recv_wr = ibgda_state->common.options->QP_DEPTH;
    ib_qp_attr_ex.cap.max_send_sge = 1;
    ib_qp_attr_ex.cap.max_recv_sge = 1;
    ib_qp_attr_ex.cap.max_inline_data = NVSHMEMI_IBGDA_MAX_INLINE_SIZE;

    ib_qp = mlx5dv_ftable.mlx5dv_internal_create_qp(device->common_device.context, &ib_qp_attr_ex, &dv_init_attr);
    NVSHMEMI_NULL_ERROR_JMP(
        ib_qp, status, NVSHMEMX_ERROR_INTERNAL, out,
        "IBGDA QP create failed: type DCT device %s port %d link_layer %s lid %u "
        "qp_type %d qp_depth %d srq_depth %d max_send_wr %u max_recv_wr %u "
        "max_send_sge %u max_recv_sge %u max_inline_data %u errno %d (%s)\n",
        device->common_device.dev->name, portid,
        nvshmemt_ib_common_link_layer_name(port_attr->link_layer), port_attr->lid,
        ib_qp_attr_ex.qp_type, ibgda_qp_depth, ibgda_srq_depth, ib_qp_attr_ex.cap.max_send_wr,
        ib_qp_attr_ex.cap.max_recv_wr, ib_qp_attr_ex.cap.max_send_sge,
        ib_qp_attr_ex.cap.max_recv_sge, ib_qp_attr_ex.cap.max_inline_data, errno, strerror(errno));

    // RST2INIT
    memset(&ib_qp_attr, 0, sizeof(ib_qp_attr));
    ib_qp_attr.qp_state = IBV_QPS_INIT;
    ib_qp_attr.pkey_index = static_cast<uint16_t>(pkey_index);
    ib_qp_attr.port_num = portid;
    ib_qp_attr.qp_access_flags = IBV_ACCESS_REMOTE_WRITE | IBV_ACCESS_REMOTE_READ |
                                 IBV_ACCESS_LOCAL_WRITE | IBV_ACCESS_REMOTE_ATOMIC;

    status = ftable.modify_qp(ib_qp, &ib_qp_attr,
                              IBV_QP_STATE | IBV_QP_PKEY_INDEX | IBV_QP_PORT | IBV_QP_ACCESS_FLAGS);
    NVSHMEMI_NZ_ERROR_JMP(
        status, NVSHMEMX_ERROR_INTERNAL, out,
        "IBGDA QP modify RESET->INIT failed: type DCT device %s port %d link_layer %s "
        "lid %u local_qpn %u pkey_index %u access_flags %d status %d (%s)\n",
        device->common_device.dev->name, portid,
        nvshmemt_ib_common_link_layer_name(port_attr->link_layer), port_attr->lid, ib_qp->qp_num,
        ib_qp_attr.pkey_index, ib_qp_attr.qp_access_flags, status, strerror(status));

    // INIT2RTR
    memset(&ib_qp_attr, 0, sizeof(ib_qp_attr));
    ib_qp_attr.qp_state = IBV_QPS_RTR;
    ib_qp_attr.path_mtu = port_attr->active_mtu;
    ib_qp_attr.min_rnr_timer = 12;
    memcpy(&ib_qp_attr.ah_attr, &device->dct.ah_attr, sizeof(ib_qp_attr.ah_attr));
    flags = IBV_QP_STATE | IBV_QP_AV | IBV_QP_PATH_MTU | IBV_QP_MIN_RNR_TIMER;

    status = ftable.modify_qp(ib_qp, &ib_qp_attr, flags);
    if (status) {
        if (ib_qp_attr.ah_attr.is_global) {
            NVSHMEMI_ERROR_JMP(
                status, NVSHMEMX_ERROR_INTERNAL, out,
                "IBGDA QP modify INIT->RTR failed: type DCT device %s port %d link_layer %s "
                "local_qpn %u lid %u local_gid 0x%llx:0x%llx gid_index %d path_mtu %d "
                "min_rnr_timer %d av_is_global %d av_hop_limit %u sl %d traffic_class %d "
                "flags %d status %d (%s)\n",
                device->common_device.dev->name, portid,
                nvshmemt_ib_common_link_layer_name(port_attr->link_layer), ib_qp->qp_num,
                port_attr->lid,
                (unsigned long long)ib_qp_attr.ah_attr.grh.dgid.global.subnet_prefix,
                (unsigned long long)ib_qp_attr.ah_attr.grh.dgid.global.interface_id,
                device->common_device.gid_info[portid - 1].local_gid_index, ib_qp_attr.path_mtu,
                ib_qp_attr.min_rnr_timer, ib_qp_attr.ah_attr.is_global,
                ib_qp_attr.ah_attr.grh.hop_limit, ib_qp_attr.ah_attr.sl,
                ib_qp_attr.ah_attr.grh.traffic_class, flags, status, strerror(status));
        } else {
            NVSHMEMI_ERROR_JMP(
                status, NVSHMEMX_ERROR_INTERNAL, out,
                "IBGDA QP modify INIT->RTR failed: type DCT device %s port %d link_layer %s "
                "local_qpn %u lid %u path_mtu %d min_rnr_timer %d av_is_global %d av_dlid %u "
                "sl %d flags %d status %d (%s)\n",
                device->common_device.dev->name, portid,
                nvshmemt_ib_common_link_layer_name(port_attr->link_layer), ib_qp->qp_num,
                port_attr->lid, ib_qp_attr.path_mtu, ib_qp_attr.min_rnr_timer,
                ib_qp_attr.ah_attr.is_global, ib_qp_attr.ah_attr.dlid, ib_qp_attr.ah_attr.sl, flags,
                status, strerror(status));
        }
    }

    ep->qp_type = NVSHMEMI_IBGDA_DEVICE_QP_TYPE_DCT;

    ep->ib_qp = ib_qp;
    ep->qpn = ib_qp->qp_num;
    ep->portid = portid;

    *ep_ptr = ep;

out:
    if (status) {
        if (ib_qp) {
            int _status = ftable.destroy_qp(ib_qp);
            if (_status) NVSHMEMI_ERROR_PRINT("ibv_destroy_qp for dct failed.\n");
        }
        if (ep) free(ep);
    }
    return status;
}

static int ibgda_mlx5_get_dct_handle(struct ibgda_dct_handle *dct_handle, const struct ibgda_ep *ep,
                                const struct ibgda_device *device) {
    assert(ep->qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_DCT);

    memcpy(&dct_handle->dev_dct, device->dct.dah.av, sizeof(dct_handle->dev_dct));
    // Don't do htobe32 here as we need to determine whether the ext field should be set or not.
    dct_handle->dev_dct.dqp_dct = ep->qpn;
    dct_handle->dev_dct.key.dc_key = htobe64(IBGDA_DC_ACCESS_KEY);
    dct_handle->support_half_av_seg = device->support_half_av_seg;

    return 0;
}

static void ibgda_mlx5_populate_device_cq(nvshmemi_ibgda_device_cq_t *out,
                                          const struct ibgda_cq *cq) {
    assert(cq->dbr_mobject->has_gpu_mapping);
    out->dbrec = (__be32 *)((uintptr_t)cq->dbr_mobject->aligned.gpu_ptr + cq->dbr_offset);
}

static void ibgda_mlx5_populate_device_dct(nvshmemi_ibgda_device_dct_t *out,
                                            const struct ibgda_device *device) {
    int portid = device->dct.ah_attr.port_num;
    if (portid >= 1 && portid <= MAX_NUM_PORTS &&
        device->common_device.port_attr[portid - 1].link_layer == IBV_LINK_LAYER_ETHERNET) {
        out->tclass = static_cast<uint8_t>(mlx5_get_traffic_class_config(device, portid)->value);
    }
}

static bool mlx5_runtime_available(void) {
#ifdef NVSHMEM_USE_MLX5DV
    return mlx5dv_handle && mlx5dv_ftable.mlx5dv_internal_devx_umem_reg &&
           mlx5dv_ftable.mlx5dv_internal_devx_umem_dereg &&
           mlx5dv_ftable.mlx5dv_internal_devx_query_eqn &&
           mlx5dv_ftable.mlx5dv_internal_devx_alloc_uar &&
           mlx5dv_ftable.mlx5dv_internal_devx_free_uar &&
           mlx5dv_ftable.mlx5dv_internal_devx_obj_create &&
           mlx5dv_ftable.mlx5dv_internal_devx_obj_modify &&
           mlx5dv_ftable.mlx5dv_internal_devx_obj_destroy &&
           mlx5dv_ftable.mlx5dv_internal_devx_general_cmd &&
           mlx5dv_ftable.mlx5dv_internal_init_obj &&
           mlx5dv_ftable.mlx5dv_internal_create_qp;
#else
    return false;
#endif
}

static void mlx5_runtime_init(int log_level, bool disable_data_direct) {
#ifdef NVSHMEM_USE_MLX5DV
    const int status = nvshmemt_mlx5dv_ftable_init(&mlx5dv_handle, &mlx5dv_ftable, log_level);
    if (status || !mlx5_runtime_available()) {
        NVSHMEMI_WARN_PRINT(
            "Unable to initialize the complete dynamic mlx5dv table; MLX5 IBGDA is unavailable.\n");
    }
    const bool data_direct_ops_available =
        mlx5dv_ftable.mlx5dv_internal_is_supported &&
        mlx5dv_ftable.mlx5dv_internal_get_data_direct_sysfs_path &&
        mlx5dv_ftable.mlx5dv_internal_reg_dmabuf_mr;
    if (disable_data_direct || !data_direct_ops_available) {
        mlx5dv_ftable.mlx5dv_internal_is_supported = NULL;
        mlx5dv_ftable.mlx5dv_internal_get_data_direct_sysfs_path = NULL;
        mlx5dv_ftable.mlx5dv_internal_reg_dmabuf_mr = NULL;
    }
    if (disable_data_direct) {
        INFO(log_level, "directNIC features disabled via SAILSHMEM_DISABLE_DATA_DIRECT=1");
    }
#else
    (void)disable_data_direct;
    INFO(log_level, "directNIC features are disabled");
#endif
}

static void mlx5_runtime_fini(void) {
#ifdef NVSHMEM_USE_MLX5DV
    if (mlx5dv_handle) {
        nvshmemt_mlx5dv_ftable_fini(&mlx5dv_handle);
        mlx5dv_handle = NULL;
    }
#endif
}

static bool mlx5_check_device_caps(struct ibv_context *context) {
    return nvshmemt_ib_common_query_mlx5_caps(context, &mlx5dv_ftable);
}

static int mlx5_check_extended_atomics(struct ibv_context *context) {
    int status = nvshmemt_ib_common_check_nic_ext_atomic_support(context, &mlx5dv_ftable);
    if (status) {
        NVSHMEMI_WARN_PRINT("Check the PCI_ATOMIC_MODE value in the NIC firmware.\n");
    }
    return status;
}

static int mlx5_query_atomic_endianness(uint32_t *size, struct ibv_context *context) {
    return nvshmemt_ib_common_query_endianness_conversion_size(size, context, &mlx5dv_ftable);
}

static bool mlx5_supports_qp_ooo(struct ibv_context *context) {
    return nvshmemt_ib_is_qpt_ooo_supported(context, &mlx5dv_ftable) > 0;
}

static int mlx5_get_pci_path(struct ibgda_device *device, char **pci_path, int log_level) {
    return nvshmemt_ib_iface_get_mlx_path(device->common_device.dev, device->common_device.context, pci_path,
                                          &ftable, &mlx5dv_ftable, &device->common_device.data_direct,
                                          log_level);
}

static void mlx5_progress_ring_doorbell(struct ibgda_ep *ep, uint64_t producer_index) {
    __be32 *dbrec = (__be32 *)((uintptr_t)ep->qp_ctrl.dbr_mobject->aligned.cpu_ptr +
                                ep->qp_ctrl.dbr_offset * sizeof(__be32));
    __be64 *bf = (__be64 *)ep->uar_mobject->aligned.cpu_ptr;
    struct mlx5_wqe_ctrl_seg ctrl_seg = {};
    __be64 bf_value;
    ctrl_seg.qpn_ds = htobe32(ep->qpn << 8);
    ctrl_seg.opmod_idx_opcode = htobe32(producer_index << 8);
    memcpy(&bf_value, &ctrl_seg, sizeof(bf_value));
    ibgda_write_once(dbrec, htobe32(producer_index & 0xffff));
    std::atomic_thread_fence(std::memory_order_release);
    ibgda_write_once(bf, bf_value);
}

const ibgda_nic_ops *ibgda_get_mlx5_ops() {
    static const ibgda_nic_ops ops = {
        NIC_PROVIDER_MLX5, nullptr, nullptr, nullptr,
        ibgda_mlx5_create_cq, ibgda_mlx5_destroy_cq,
        nullptr, ibgda_mlx5_create_qp_shared, ibgda_mlx5_create_qp,
        ibgda_mlx5_qp_rst2init, ibgda_dci_init2rtr, ibgda_mlx5_rc_init2rtr,
        ibgda_mlx5_qp_rtr2rts, ibgda_mlx5_destroy_ep,
        ibgda_mlx5_reg_mem_handle, ibgda_mlx5_device_key,
        ibgda_mlx5_populate_device_qp, true, ibgda_mlx5_populate_device_cq,
        ibgda_mlx5_create_dct_shared_objects, ibgda_mlx5_destroy_dct_shared_objects,
        ibgda_mlx5_create_dct, ibgda_mlx5_get_dct_handle,
        ibgda_check_nic_mapping_memtypes, ibgda_check_gpu_mapping_nic_uar,
        NVSHMEMI_IBGDA_DEVICE_MLX5, false, 0,
        mlx5_resolve_traffic_class, ibgda_mlx5_populate_device_dct, nullptr,
        mlx5_runtime_init, mlx5_runtime_fini, mlx5_runtime_available,
        mlx5_check_device_caps, mlx5_check_extended_atomics, mlx5_query_atomic_endianness,
        mlx5_supports_qp_ooo, mlx5_progress_ring_doorbell, mlx5_get_pci_path};
    return &ops;
}
