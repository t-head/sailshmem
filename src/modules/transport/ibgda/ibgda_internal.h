/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 * See LICENSE.txt for more license information
 */

/* IBGDA transport-private types shared by the common path and NIC providers. */
#ifndef NVSHMEM_IBGDA_INTERNAL_H
#define NVSHMEM_IBGDA_INTERNAL_H

/*
 * Copyright (c) 2022-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#include <assert.h>  // for assert
#include <atomic>
#include <hggc.h>                                        // for HGGC_SUCCESS, HGdevice, HGd...
#include <hggc_runtime.h>                                // for hggcFree, hggcMalloc, hggcM...
#include <endian.h>                                      // for htobe32, htobe64
#include <errno.h>                                       // for ENOMEM
#include <dlfcn.h>
#include <linux/types.h>                                 // for __be32
#include <math.h>                                        // for ceil, log2
#include <stddef.h>                                      // for NULL, size_t, offsetof
#include <stdint.h>                                      // for uint8_t, uint64_t, uint32_t
#include <stdio.h>                                       // for fprintf, stderr, printf
#include <stdlib.h>                                      // for free, calloc, malloc, posix...
#include <unistd.h>                                      // for _SC_PAGESIZE
#include <string.h>                                      // for memset, memcpy, strcmp, strstr
#include <sys/types.h>                                   // for off_t
#include <algorithm>                                     // for for_each, remove_if, max
#include <cctype>                                        // for tolower, isspace
#include <mutex>                                         // for lock_guard, mutex
#include <new>                                           // for nothrow
#include <string>                                        // for basic_string, string, opera...
#include <vector>                                        // for vector
#include "device_host_transport/nvshmem_common_ibgda.h"  // for nvshmemi_ibgda_device_state_t
#include "internal/host_transport/hggcwrap.h"            // for HGPFN, nvshmemi_hggc_fn_table
#include "bootstrap_host_transport/env_defs_internal.h"  // for nvshmemi_options_s, nvshmem...
#include "non_abi/nvshmemx_error.h"                      // for NVSHMEMX_ERROR_INTERNAL
#include "non_abi/nvshmem_build_options.h"               // IWYU pragma: keep
#include "non_abi/nvshmem_version.h"
#include "infiniband/mlx5dv.h"  // for DEVX_SET, DEVX_ST_SZ_BYTES
#include "infiniband/verbs.h"   // for ibv_ah_attr, ibv_port_attr
#include "mlx5_ifc.h"           // for mlx5_ifc_qpc_bits, mlx5_ifc...
#include "mlx5_prm.h"           // for mlx5_ifc_cqc_bits, mlx5_ifc...
#include "internal/bootstrap_host_transport/nvshmemi_bootstrap_defines.h"  // for bootstrap_handle_t
#include "internal/host_transport/nvshmemi_transport_defines.h"  // for nvshmem_mem_handle_t, NVSHM...
#include "internal/host_transport/transport.h"  // for nvshmem_transport, nvshmem_...
#include "transport_common.h"                   // for nvshmemt_ibv_function_table
#include "transport_ib_common.h"                // for nvshmemt_ib_common_mem_handle
#include "transport_mlx5_common.h"              // for nvshmemt_ib_common_check_ni...
#include "nic_detect.h"
#include "nic_provider.h"
#include "ibgda_mtu.h"
#include "internal/host/drv_eit/drv_uuid.h"

#if __has_include("infiniband/fic2dv.h")
#include "infiniband/fic2dv.h"
#define IBGDA_HAVE_FIC2DV 1
#else
#define IBGDA_HAVE_FIC2DV 0
#endif

#include "troce_ibgda.h"  // for nvshmemt_troce_function_table
#include <unordered_map>  // for unordered_map

#ifdef NVSHMEM_USE_GDRCOPY
#include "transport_gdr_common.h"
#endif

#define HGGC_RUNTIME_ERROR_STRING(result)                                         \
    do {                                                                          \
        if (unlikely(hggcSuccess != result)) {                                    \
            fprintf(stderr, "[%s:%d] hggc failed with %s \n", __FILENAME__, __LINE__, \
                    hggcGetErrorString(result));                                  \
        }                                                                         \
    } while (0)

#define NVSHMEMI_IBGDA_CQE_SIZE 64
#define NVSHMEMI_IBGDA_MAX_INLINE_SIZE (8 * 32)

#define MAX_NUM_HCAS 48
#define MAX_NUM_PORTS 4
#define MAX_NUM_PES_PER_NODE 32

#define IBGDA_DC_ACCESS_KEY 0x5623CEAF

#define IBGDA_MLX5_QPC_ATOMIC_MODE_UP_TO_64BIT 0x3
#define IBGDA_DBRSIZE 8
#define IBGDA_SRQ_TYPE_VALUE 0x1

#define IBGDA_LOG_MAX_MSG_SIZE 30  // 30 is max allowed on IB QPs
#define IBGDA_MIN_RNR_NAK 12

#define IBGDA_GRH_HOP_LIMIT 255

#define IBGDA_ROCE_V1_UDP_SPORT_BASE 0x0000
#define IBGDA_ROCE_V2_UDP_SPORT_BASE 0xC000

// First slot is reserved for non-fetch operations.
#define IBGDA_IBUF_RESERVED_SLOTS 1

#define IBGDA_GPAGE_BITS 16
#define IBGDA_GPAGE_SIZE (1ULL << IBGDA_GPAGE_BITS)
#define IBGDA_GPAGE_OFF (IBGDA_GPAGE_SIZE - 1)
#define IBGDA_GPAGE_MASK (~(IBGDA_GPAGE_OFF))

static inline const char *ibgda_qp_type_name(nvshmemi_ibgda_device_qp_type_t qp_type) {
    switch (qp_type) {
        case NVSHMEMI_IBGDA_DEVICE_QP_TYPE_DCI:
            return "DCI";
        case NVSHMEMI_IBGDA_DEVICE_QP_TYPE_DCT:
            return "DCT";
        case NVSHMEMI_IBGDA_DEVICE_QP_TYPE_RC:
            return "RC";
        default:
            return "unknown";
    }
}

static inline uint64_t ibgda_read_once(const uint64_t *p) {
    return *static_cast<const volatile uint64_t *>(p);
}

static inline void ibgda_write_once(__be32 *p, uint32_t v) { *static_cast<volatile __be32 *>(p) = v; }

static inline void ibgda_write_once(__be64 *p, __be64 v) { *static_cast<volatile __be64 *>(p) = v; }

static inline size_t ibgda_round_up(size_t v, size_t size) { return ((v + size - 1) / size) * size; }

static constexpr int ibgda_round_up_pow2(int n) {
    assert(n >= 1);
    int pow2 = 1;
    while (pow2 < n) pow2 <<= 1;
    return pow2;
}

static constexpr int ibgda_round_up_pow2_or_0(int n) {
    return (n == 0) ? 0 : ibgda_round_up_pow2(n);
}

template <typename T>
inline T IBGDA_ILOG2(T _n) {
    return (T)ceil(log2((double)_n));
}

#define IBGDA_ILOG2_OR0(_n) (((_n) == 0) ? 0 : IBGDA_ILOG2(_n))

enum { IBGDA_MLX5_QPC_ST_RC = 0x0, IBGDA_MLX5_QPC_ST_DCI = 0x5 };

enum {
    IBGDA_MLX5_UMEM_VALID_DISABLE = 0x0,
    IBGDA_MLX5_UMEM_VALID_ENABLE = 0x1,
};

enum { IBGDA_MLX5_NC_UAR_SIZE = 8 };

typedef enum {
    IBGDA_NIC_MAPPING_MEMTYPE_REQUEST_AUTO = 0,
    IBGDA_NIC_MAPPING_MEMTYPE_REQUEST_GPUMEM,
    IBGDA_NIC_MAPPING_MEMTYPE_REQUEST_HOSTMEM,
} ibgda_nic_mapping_memtype_reqeust_t;

typedef enum {
    IBGDA_MEM_TYPE_HOST = 0,
    IBGDA_MEM_TYPE_GPU = 1,
    IBGDA_MEM_TYPE_NIC = 2,
} ibgda_mem_type_t;

typedef enum {
    IBGDA_NIC_HANDLER_AUTO = 0,
    IBGDA_NIC_HANDLER_GPU,
    IBGDA_NIC_HANDLER_CPU_GDRCOPY,
    IBGDA_NIC_HANDLER_CPU_HOST_MEMORY,
} ibgda_nic_handler_t;

struct ibgda_mem_object {
    ibgda_mem_type_t mem_type;
    struct {
        void *cpu_ptr;
        void *gpu_ptr;
        size_t size;
    } base;
    struct {
        void *cpu_ptr;
        void *gpu_ptr;
        size_t size;
    } aligned;
    union {
        struct mlx5dv_devx_umem *umem;
        struct mlx5dv_devx_uar *uar;
        void *troce_reg;
    };
    bool has_cpu_mapping : 1;
    bool has_gpu_mapping : 1;
    bool has_nic_mapping : 1;
#ifdef NVSHMEM_USE_GDRCOPY
    gdr_mh_t mh;
#endif
};

typedef enum {
    IBGDA_MLX5 = 0,
    IBGDA_TROCE,
    IBGDA_EIC,
} ibgda_nic_type_t;

struct ibgda_cq {
    union {
        struct mlx5dv_devx_obj *devx_cq;
        struct ibv_cq *troce_cq; // troce
        struct ibv_cq *eic_cq;
    };
    uint32_t cqn;
    uint32_t num_cqe;
    struct ibgda_mem_object *cq_mobject;
    struct ibgda_mem_object *dbr_mobject;
    struct mlx5dv_devx_uar *uar;
    off_t cq_offset;
    off_t dbr_offset;
    struct troce_cq_context *cq_ctx;
    ibgda_nic_type_t device_type;
    bool eic_owns_cq_mobject;
};

struct ibgda_internal_buffer {
    struct ibgda_mem_object *mem_object;
    struct nvshmemt_ib_common_mem_handle *mem_handle;
};

struct ibgda_qp_control_structures {
    struct ibgda_internal_buffer internal_buf;
    struct ibgda_mem_object *prod_idx_mobject;
    uint64_t *prod_idx_cache;
    uint64_t *prod_idx_snapshot;
    union {
        struct {
            struct ibgda_mem_object *wq_mobject;
            struct ibgda_mem_object *dbr_mobject;
            off_t wq_offset;
            off_t dbr_offset;
        };
        struct {
            struct ibgda_mem_object *sq_mobject;
            struct ibgda_mem_object *rq_mobject;
            off_t sq_offset;
            off_t rq_offset;
            struct troce_qp_context *qp_ctx;
        };  // troce
    };
};

struct ibgda_ep {
    nvshmemi_ibgda_device_qp_type_t qp_type;
    struct ibgda_qp_control_structures qp_ctrl;

    union {
        struct mlx5dv_devx_obj *devx_qp;
        struct ibv_qp *ib_qp;
        struct ibv_qp *troce_qp; // troce rc qp
    };
    uint32_t qpn;
    int portid;

    size_t sq_cnt;
    off_t sq_buf_offset;
    size_t rq_cnt;
    off_t rq_buf_offset;

    struct ibgda_mem_object *uar_mobject;

    struct ibgda_cq *send_cq;
    struct ibgda_cq *recv_cq;
    struct ibv_ah *ah;

    uint32_t user_index;
    uint8_t tc;
    bool eic_owns_wq_mobject;
    bool eic_shared_internal_buf;
    size_t eic_internal_buf_offset;
};

struct ibgda_mem_handle {
    struct nvshmemt_ib_common_mem_handle dev_mem_handles[NVSHMEMI_IBGDA_MAX_DEVICES_PER_PE];
    int num_devs;
};

struct ibgda_dct_handle {
    nvshmemi_ibgda_device_dct_t dev_dct;
    bool support_half_av_seg;
};

struct ibgda_rc_handle {
    uint32_t qpn;
    uint16_t lid;
    enum ibv_mtu mtu;
    uint32_t troce_masked;  // Former alignment gap before spn.
    // RoCE
    uint64_t spn;
    uint64_t iid;
};

struct ibgda_traffic_class_config {
    int value;
    bool global_override;
    bool initialized;
};

struct ibgda_device {
    struct nvshmemt_ib_common_device common_device;
    struct {
        int num_eps;
        struct ibgda_ep **eps;
        struct ibgda_dct_handle *dct_handles;
        struct ibv_pd *pd; /* parent domain */
        struct ibv_srq *srq;
        struct ibv_cq *send_cq;
        struct ibv_cq *recv_cq;
        struct ibv_ah *ah;
        struct mlx5dv_ah dah;
        struct ibv_ah_attr ah_attr;
    } dct;
    struct {
        struct ibv_srq *srq;
        struct ibv_cq *recv_cq;
        size_t wq_buf_size_per_qp;
        struct ibgda_mem_object *wq_mobject;
        off_t cur_wq_off;
        struct ibgda_internal_buffer internal_buf;
        size_t internal_buf_size_per_qp;
        size_t cur_internal_buf_off;
        int pdn;
        int srqn;
        int rcqn;
        struct ibgda_mem_object *prod_idx_mobject;
        uint64_t *prod_idx_cache;
        uint64_t *prod_idx_snapshot;

        // troce
        struct ibgda_mem_object *sq_mobject;
        struct ibgda_mem_object *rq_mobject;
        size_t sq_buf_size_per_qp;
        size_t rq_buf_size_per_qp;
        off_t cur_sq_off;
        off_t cur_rq_off;
    } qp_shared_object;  // For DCI and RC
    /* EIC and TROCE can slice a shared CQ backing buffer. MLX5 allocates per CQ. */
    struct {
        size_t cq_buf_size_per_cq;
        struct ibgda_mem_object *cq_mobject;
        struct ibgda_mem_object *dbr_mobject;
        off_t cur_cq_off;
        off_t cur_dbr_off;
    } cq_shared_object;
    struct {
        struct ibgda_qp_control_structures dci_ctrl;
        struct ibgda_ep **eps;
        int num_eps;
        int num_shared_eps;
        nvshmemi_ibgda_device_qp_map_type_t map_by;
        off_t cur_wq_off;
        off_t cur_dbr_off;
    } dci;
    struct {
        struct ibgda_ep **eps;
        int num_eps_per_pe;
        nvshmemi_ibgda_device_qp_map_type_t map_by;
    } rc;
    bool support_nic_buf_on_gpumem;
    bool support_nic_buf_on_hostmem;
    bool support_half_av_seg;
    ibgda_nic_handler_t nic_handler;
    bool data_direct;
    bool is_troce;
    bool is_eic;
    bool enable_multi_path;
    struct ibgda_traffic_class_config traffic_class[MAX_NUM_PORTS];
};

struct nvshmemt_ibgda_device_state_cache {
    nvshmemi_ibgda_device_qp_t *dci_h;
    nvshmemi_ibgda_device_dct_t *dct_h;
    nvshmemi_ibgda_device_cq_t *cq_h;
    nvshmemi_ibgda_device_qp_t *rc_h;
    bool dct_is_setup;
};
typedef struct nvshmemt_ibgda_device_state_cache *nvshmemt_ibgda_device_state_cache_t;

typedef struct {
    struct nvshmemt_ib_common_state common;
    nvshmemt_ibgda_device_state_cache_t device_state_cache;
    int *selected_dev_ids;
    int n_devs_selected;
    bool hggc_support_dmabuf;
    bool dmabuf_support_for_data_buffers;
    bool dmabuf_support_for_control_buffers;
    hggcStream_t my_stream;

    // Cached HGGC information (computed once)
    HGdevice cached_gpu_device_id;
    int cached_warp_size;
    int cached_mtpb;
    int cached_mpc;

    // Global flags
    bool support_half_av_seg;
    bool skip_cst;
    bool connect_endpoints_first_call;
    int last_device_index;  // For round-robin device selection
    int cur_qp_index;       // for rc qpair indexing
    int last_num_rcs;
    int last_num_cqs;
    std::mutex rc_endpoint_lock;
} nvshmemt_ibgda_state_t;

struct ibgda_device_local_only_mhandle_cache {
    nvshmemi_ibgda_device_local_only_mhandle_t mhandle;
    void *
        dev_ptr;  // Ptr to GPU buffer that contains a copy of this mhandle. CPU cannot dereference.
};

static inline int ibgda_resolve_qp_pkey_index(const struct ibv_port_attr &port_attr, int pkey_index,
                                              uint16_t *out_pkey_index) {
    if (port_attr.link_layer != IBV_LINK_LAYER_INFINIBAND) {
        *out_pkey_index = 0;
        return NVSHMEMX_SUCCESS;
    }
    if (pkey_index < 0 || pkey_index >= port_attr.pkey_tbl_len) {
        return NVSHMEMX_ERROR_INVALID_VALUE;
    }
    *out_pkey_index = static_cast<uint16_t>(pkey_index);
    return NVSHMEMX_SUCCESS;
}

inline constexpr int IBGDA_RC_RTS_ATTR_MASK = IBV_QP_STATE | IBV_QP_TIMEOUT | IBV_QP_RETRY_CNT |
                                             IBV_QP_RNR_RETRY | IBV_QP_SQ_PSN |
                                             IBV_QP_MAX_QP_RD_ATOMIC;

static inline struct ibv_qp_attr ibgda_rc_rts_attr(const struct nvshmemi_options_s &options,
                                                   const struct ibv_device_attr &device_attr) {
    struct ibv_qp_attr attr = {};
    attr.qp_state = IBV_QPS_RTS;
    attr.timeout = static_cast<uint8_t>(options.IB_TIMEOUT);
    attr.retry_cnt = static_cast<uint8_t>(options.IB_RETRY_CNT);
    attr.rnr_retry = 7;
    attr.sq_psn = 0;
    attr.max_rd_atomic = device_attr.max_qp_rd_atom;
    return attr;
}

#endif  // NVSHMEM_IBGDA_INTERNAL_H
