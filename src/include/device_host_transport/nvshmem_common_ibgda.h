/*
 * Copyright (c) 2016-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef _NVSHMEMI_IBGDA_COMMON_H_
#define _NVSHMEMI_IBGDA_COMMON_H_

#define NVSHMEMI_IBGDA_QP_MANAGEMENT_PADDING 24
#define NVSHMEMI_IBGDA_STATE_PADDING 64

#define NVSHMEMI_IBGDA_STATE_PADDING_V2 56

#define NVSHMEMI_IBGDA_SCALAR_INVALID -1
#define NVSHMEMI_IBGDA_USSCALAR_INVALID 0xFFFF
#define NVSHMEMI_IBGDA_USCALAR_INVALID 0xFFFFFFFF
#define NVSHMEMI_IBGDA_ULSCALAR_INVALID 0xFFFFFFFFFFFFFFFF

#include <infiniband/mlx5dv.h>  // for mlx5_wqe_av
#include <linux/types.h>        // for __be32

/* A QP's wire format is independent of its RC/DC transport role.  Keep the
 * values used by the deployed multi-NIC device ABI, including the reserved
 * TSOE slot. */
typedef enum {
    QP_DATA_PATH_INVALID = 0,
    QP_DATA_PATH_MLX5,
    QP_DATA_PATH_TSOE,
    QP_DATA_PATH_EIC,
    QP_DATA_PATH_TROCE,
} qp_data_path_type_t;
#if !defined __HGGCCC_RTC__
#include <stddef.h>  // for size_t
#include <stdint.h>  // for uint64_t, uint32_t, uint16_t, uint8_t
#include <limits.h>

#define nvshmemi_init_ibgda_device_cq(cq)                            \
    do {                                                             \
        cq.version = (1 << 16) + sizeof(nvshmemi_ibgda_device_cq_t); \
        cq.cqe = NULL;                                               \
        cq.prod_idx = NULL;                                          \
        cq.cons_idx = NULL;                                          \
        cq.resv_head = NULL;                                         \
        cq.ready_head = NULL;                                        \
        cq.cqn = NVSHMEMI_IBGDA_USCALAR_INVALID;                     \
        cq.ncqes = NVSHMEMI_IBGDA_USCALAR_INVALID;                   \
        cq.qpn = NVSHMEMI_IBGDA_USCALAR_INVALID;                     \
        cq.depth = 0;                                                \
        cq.qp_type = NVSHMEMI_IBGDA_DEVICE_QP_TYPE_MAX;              \
        cq.dbrec = NULL;                                             \
    } while (0);
#define nvshmemi_init_ibgda_device_qp_management(qp_man)                            \
    do {                                                                            \
        qp_man.version = (1 << 16) + sizeof(nvshmemi_ibgda_device_qp_management_t); \
        qp_man.post_send_lock = NVSHMEMI_IBGDA_SCALAR_INVALID;                      \
        qp_man.tx_wq.resv_head = NVSHMEMI_IBGDA_ULSCALAR_INVALID;                   \
        qp_man.tx_wq.ready_head = NVSHMEMI_IBGDA_ULSCALAR_INVALID;                  \
        qp_man.tx_wq.prod_idx = NVSHMEMI_IBGDA_ULSCALAR_INVALID;                    \
        qp_man.tx_wq.cons_idx = NVSHMEMI_IBGDA_ULSCALAR_INVALID;                    \
        qp_man.tx_wq.get_head = NVSHMEMI_IBGDA_ULSCALAR_INVALID;                    \
        qp_man.tx_wq.get_tail = NVSHMEMI_IBGDA_ULSCALAR_INVALID;                    \
        qp_man.rx_wq.resv_head = NVSHMEMI_IBGDA_ULSCALAR_INVALID;                    \
        qp_man.rx_wq.cons_idx = NVSHMEMI_IBGDA_ULSCALAR_INVALID;                    \
        qp_man.ibuf.head = NVSHMEMI_IBGDA_ULSCALAR_INVALID;                         \
        qp_man.ibuf.tail = NVSHMEMI_IBGDA_ULSCALAR_INVALID;                         \
        qp_man.poll_cq_lock = 0;                                                    \
        qp_man.atomic_issue_lock = 0;                                               \
        qp_man.atomic_add.posted = 0;                                               \
        qp_man.atomic_add.completed = 0;                                            \
    } while (0);
#define nvshmemi_init_ibgda_device_qp(qp)                            \
    do {                                                             \
        qp.version = (1 << 16) + sizeof(nvshmemi_ibgda_device_qp_t); \
        qp.qp_type = NVSHMEMI_IBGDA_DEVICE_QP_TYPE_MAX;              \
        qp.qpn = NVSHMEMI_IBGDA_USCALAR_INVALID;                     \
        qp.dev_idx = NVSHMEMI_IBGDA_USCALAR_INVALID;                 \
        qp.data_path_type = QP_DATA_PATH_INVALID;                    \
        qp.depth = 0;                                                \
        qp.ibuf.nslots = NVSHMEMI_IBGDA_USCALAR_INVALID;             \
        qp.ibuf.buf = NULL;                                          \
        qp.ibuf.lkey = NVSHMEMI_IBGDA_USCALAR_INVALID;               \
        qp.ibuf.rkey = NVSHMEMI_IBGDA_USCALAR_INVALID;               \
        qp.tx_wq.nwqes = NVSHMEMI_IBGDA_USSCALAR_INVALID;            \
        qp.tx_wq.wqe = NULL;                                         \
        qp.tx_wq.dbrec = NULL;                                       \
        qp.tx_wq.bf = NULL;                                          \
        qp.tx_wq.cq = NULL;                                          \
        nvshmemi_init_ibgda_device_qp_management(qp.mvars);          \
    } while (0);
#define nvshmemi_init_ibgda_device_local_only_memhandle(mhandle)                          \
    do {                                                                                  \
        mhandle.version = (1 << 16) + sizeof(nvshmemi_ibgda_device_local_only_mhandle_t); \
        mhandle.is_sysmem_scope = false;                                                  \
        mhandle.start = NVSHMEMI_IBGDA_ULSCALAR_INVALID;                                  \
        mhandle.end = NVSHMEMI_IBGDA_ULSCALAR_INVALID;                                    \
        mhandle.next = NULL;                                                              \
        for (int i = 0; i < NVSHMEMI_IBGDA_MAX_DEVICES_PER_PE; i++) {                     \
            mhandle.lkeys[i] = NVSHMEMI_IBGDA_USCALAR_INVALID;                            \
        }                                                                                 \
    } while (0);
#define nvshmemi_init_ibgda_device_state(state)                            \
    do {                                                                   \
        state.version = (1 << 16) + sizeof(nvshmemi_ibgda_device_state_t); \
        state.num_shared_dcis = NVSHMEMI_IBGDA_USCALAR_INVALID;            \
        state.num_exclusive_dcis = NVSHMEMI_IBGDA_USCALAR_INVALID;         \
        state.dci_map_type = NVSHMEMI_IBGDA_DEVICE_QP_MAP_TYPE_INVALID;    \
        state.ndcts_per_pe = NVSHMEMI_IBGDA_USCALAR_INVALID;               \
        state.num_qp_groups = NVSHMEMI_IBGDA_USCALAR_INVALID;              \
        state.num_dct_groups = NVSHMEMI_IBGDA_USCALAR_INVALID;             \
        state.num_rc_per_pe = NVSHMEMI_IBGDA_USCALAR_INVALID;              \
        state.rc_map_type = NVSHMEMI_IBGDA_DEVICE_QP_MAP_TYPE_INVALID;     \
        state.num_requests_in_batch = NVSHMEMI_IBGDA_USCALAR_INVALID;      \
        state.log2_hgmem_granularity = NVSHMEMI_IBGDA_ULSCALAR_INVALID;    \
        state.num_devices_initialized = NVSHMEMI_IBGDA_SCALAR_INVALID;     \
        state.num_default_rc_per_pe = NVSHMEMI_IBGDA_SCALAR_INVALID;       \
        state.nic_buf_on_gpumem = false;                                   \
        state.support_half_av_seg = false;                                 \
        state.may_skip_cst = false;                                        \
        state.globalmem.qp_group_switches = NULL;                          \
        state.globalmem.cqs = NULL;                                        \
        state.globalmem.dcis = NULL;                                       \
        state.globalmem.rcs = NULL;                                        \
        state.globalmem.local_only_mhandle_head = NULL;                    \
        state.globalmem.dcts = NULL;                                       \
        state.globalmem.lkeys = NULL;                                      \
        state.globalmem.rkeys = NULL;                                      \
        state.extra = NULL;                                                \
        state.has_write_imm_recv_qps = 0;                                  \
    } while (0);

#else
#include <hggc/std/cstddef>
#include "hggc/std/cstdint"
#include <hggc/std/climits>
#endif

#define NVSHMEMI_IBGDA_MIN_QP_DEPTH 128
#define NVSHMEMI_IBGDA_MAX_QP_DEPTH 32768
#define NVSHMEMI_IBGDA_IBUF_SLOT_SIZE 256  // 32 threads * sizeof(uint64_t)

#define NVSHMEMI_IBGDA_MAX_CONST_LKEYS 64
#define NVSHMEMI_IBGDA_MAX_CONST_RKEYS 64
#define NVSHMEMI_IBGDA_MAX_CONST_DCTS 128

/* This is determined by the size of nvshmem_mem_handle_t*/
#define NVSHMEMI_IBGDA_MAX_DEVICES_PER_PE 15

typedef enum {
    NVSHMEMI_IBGDA_DEVICE_QP_TYPE_DCI = 1,
    NVSHMEMI_IBGDA_DEVICE_QP_TYPE_DCT = 2,
    NVSHMEMI_IBGDA_DEVICE_QP_TYPE_RC = 3,
    NVSHMEMI_IBGDA_DEVICE_QP_TYPE_TROCE_RC = 4,
    NVSHMEMI_IBGDA_DEVICE_QP_TYPE_MAX = INT_MAX,
} nvshmemi_ibgda_device_qp_type_t;

typedef enum {
    NVSHMEMI_IBGDA_DEVICE_QP_MAP_TYPE_CTA = 0,
    NVSHMEMI_IBGDA_DEVICE_QP_MAP_TYPE_SM,
    NVSHMEMI_IBGDA_DEVICE_QP_MAP_TYPE_WARP,
    NVSHMEMI_IBGDA_DEVICE_QP_MAP_TYPE_DCT,
    NVSHMEMI_IBGDA_DEVICE_QP_MAP_TYPE_INVALID = INT_MAX
} nvshmemi_ibgda_device_qp_map_type_t;

typedef enum : uint8_t {
    NVSHMEMI_IBGDA_DEVICE_MLX5 = 0,
    NVSHMEMI_IBGDA_DEVICE_TROCE,
    NVSHMEMI_IBGDA_DEVICE_EIC,
} nvshmemi_ibgda_device_type_t;

typedef struct {
    int version;
    nvshmemi_ibgda_device_qp_type_t qp_type;
    __be32 *dbrec;
    void *cqe;
    uint64_t *prod_idx;
    uint64_t *cons_idx;
    uint64_t *resv_head;
    uint64_t *ready_head;
    uint32_t cqn;
    uint32_t ncqes;
    uint32_t qpn;
    uint32_t depth;  // EIC CQ depth; occupies the original alignment slot.
    uint64_t *cq_tail;
} nvshmemi_ibgda_device_cq_v1;
static_assert(sizeof(nvshmemi_ibgda_device_cq_v1) == 80, "ibgda_device_cq_v1 must be 80 bytes.");

typedef nvshmemi_ibgda_device_cq_v1 nvshmemi_ibgda_device_cq_t;

// Variables for queue management.
// They are always in global memory.
typedef struct {
    int version;
    int post_send_lock;
    struct {
        // All indexes are in wqebb unit
        uint64_t resv_head;   // last reserved wqe idx + 1
        uint64_t ready_head;  // last ready wqe idx + 1
        uint64_t prod_idx;    // posted wqe idx + 1 (producer index + 1)
        uint64_t cons_idx;    // polled wqe idx + 1 (consumer index + 1)
        uint64_t get_head;    // last wqe idx + 1 with a "fetch" operation (g, get, amo_fetch)
        uint64_t get_tail;    // last wqe idx + 1 polled with cst; get_tail > get_head is possible
        uint64_t cq_tail;
    } tx_wq;
    struct {
        uint64_t resv_head;   // last reserved wqe idx + 1
        uint64_t cons_idx;    // polled wqe idx + 1 (consumer index + 1)
    } rx_wq;
    struct {
        uint64_t head;
        uint64_t tail;
    } ibuf;
    // EIC queue polling and atomic completion state fits the original tail.
    int poll_cq_lock;
    int atomic_issue_lock;
    struct {
        uint64_t posted;
        uint64_t completed;
    } atomic_add;
} __attribute__((__aligned__(8))) nvshmemi_ibgda_device_qp_management_v1;
static_assert(sizeof(nvshmemi_ibgda_device_qp_management_v1) == 120,
              "ibgda_device_qp_management_v1 must be 120 bytes.");
static_assert(offsetof(nvshmemi_ibgda_device_qp_management_v1, version) == 0,
              "ibgda_device_qp_management_v1 version ABI offset changed.");
static_assert(offsetof(nvshmemi_ibgda_device_qp_management_v1, post_send_lock) == 4,
              "ibgda_device_qp_management_v1 post_send_lock ABI offset changed.");
static_assert(offsetof(nvshmemi_ibgda_device_qp_management_v1, tx_wq) == 8,
              "ibgda_device_qp_management_v1 tx_wq ABI offset changed.");
static_assert(offsetof(nvshmemi_ibgda_device_qp_management_v1, rx_wq) == 64,
              "ibgda_device_qp_management_v1 rx_wq ABI offset changed.");
static_assert(offsetof(nvshmemi_ibgda_device_qp_management_v1, ibuf) == 80,
              "ibgda_device_qp_management_v1 ibuf ABI offset changed.");
static_assert(offsetof(nvshmemi_ibgda_device_qp_management_v1, poll_cq_lock) == 96,
              "ibgda_device_qp_management_v1 poll_cq_lock ABI offset changed.");
static_assert(offsetof(nvshmemi_ibgda_device_qp_management_v1, atomic_issue_lock) == 100,
              "ibgda_device_qp_management_v1 atomic_issue_lock ABI offset changed.");
static_assert(offsetof(nvshmemi_ibgda_device_qp_management_v1, atomic_add) == 104,
              "ibgda_device_qp_management_v1 atomic_add ABI offset changed.");

typedef nvshmemi_ibgda_device_qp_management_v1 nvshmemi_ibgda_device_qp_management_t;

typedef struct nvshmemi_ibgda_device_qp {
    int version;
    nvshmemi_ibgda_device_qp_type_t qp_type;
    uint32_t qpn;
    uint32_t dev_idx;
    union {
        uint32_t traffic_class;
        struct {
            uint8_t tc;
            uint8_t atomic_sqe_counter;
            uint8_t data_path_type;
            uint8_t traffic_class_reserved;
        };
    };
    uint32_t depth;  // EIC SQ depth.
    struct {
        uint32_t nslots;  // num slots for fetch; always a power of 2
        void *buf;        // first NVSHMEMI_IBGDA_IBUF_SLOT_SIZE is for non-fetch
        __be32 lkey;
        __be32 rkey;
    } ibuf;  // Internal buffer
    struct {
        uint16_t nwqes;  // num wqes; some wqes may consume n wqebbs
        void *wqe;
        __be32 *dbrec;
        void *bf;
        nvshmemi_ibgda_device_cq_t *cq;
        // May point to mvars.prod_idx or internal prod_idx
        uint64_t *prod_idx;
    } tx_wq;
    struct {
        uint16_t nwqes;
        uint64_t tail;
        void *wqe;
        __be32 *dbrec;
        void *bf;
        nvshmemi_ibgda_device_cq_t *cq;
        // May point to mvars.prod_idx or internal prod_idx
        uint64_t *prod_idx;
    } rx_wq;
    nvshmemi_ibgda_device_qp_management_v1 mvars;  // management variables
    struct {
        void *buf;
        uint32_t nslots;
        __be32 lkey;
    } signal_staging;
} nvshmemi_ibgda_device_qp_v1;
static_assert(sizeof(nvshmemi_ibgda_device_qp_v1) == 288, "ibgda_device_qp_v1 must be 288 bytes.");

typedef nvshmemi_ibgda_device_qp_v1 nvshmemi_ibgda_device_qp_t;

typedef struct mlx5_wqe_av nvshmemi_ibgda_device_dct_t;

typedef struct nvshmemi_ibgda_device_local_only_mhandle {
    int version;
    bool is_sysmem_scope;
    uint64_t start;
    uint64_t end;
    struct nvshmemi_ibgda_device_local_only_mhandle *next;
    __be32 lkeys[NVSHMEMI_IBGDA_MAX_DEVICES_PER_PE];
} nvshmemi_ibgda_device_local_only_mhandle_v1;
static_assert(sizeof(nvshmemi_ibgda_device_local_only_mhandle_v1) == 96,
              "ibgda_device_local_only_mhandle_v1 must be 96 bytes.");

typedef nvshmemi_ibgda_device_local_only_mhandle_v1 nvshmemi_ibgda_device_local_only_mhandle_t;

// This is a stable structure.
typedef struct {
    __be32 key;
    uint64_t next_addr;  // end of this address range + 1
} nvshmemi_ibgda_device_key_t;

typedef struct {
    int version;
    uint32_t num_shared_dcis;
    uint32_t num_exclusive_dcis;
    nvshmemi_ibgda_device_qp_map_type_t dci_map_type;
    uint32_t ndcts_per_pe;
    uint32_t num_qp_groups;
    uint32_t num_dct_groups;
    uint32_t num_rc_per_pe;
    nvshmemi_ibgda_device_qp_map_type_t rc_map_type;
    uint32_t num_requests_in_batch; /* always a power of 2 */
    size_t log2_hgmem_granularity;
    int num_devices_initialized;
    bool nic_buf_on_gpumem;
    bool support_half_av_seg;
    bool may_skip_cst;
    bool use_async_postsend;

    struct {
        // lkeys[idx] gives the lkey of chunk idx.
        nvshmemi_ibgda_device_key_t lkeys[NVSHMEMI_IBGDA_MAX_CONST_LKEYS];

        // rkeys[idx * npes + pe] gives rkey of chunck idx targeting peer pe.
        nvshmemi_ibgda_device_key_t rkeys[NVSHMEMI_IBGDA_MAX_CONST_RKEYS];

        nvshmemi_ibgda_device_dct_t dcts[NVSHMEMI_IBGDA_MAX_CONST_DCTS];
    } constmem;

    struct {
        uint8_t *qp_group_switches;
        nvshmemi_ibgda_device_cq_t *cqs;  // For both dcis and rcs. CQs for DCIs come first.
        nvshmemi_ibgda_device_qp_t *dcis;
        nvshmemi_ibgda_device_qp_t *rcs;
        nvshmemi_ibgda_device_local_only_mhandle *local_only_mhandle_head;

        // For dcts that cannot be contained in constmem.lkeys.
        // dcts[idx - NVSHMEMI_IBGDA_MAX_CONST_DCTS] gives the dct of idx.
        nvshmemi_ibgda_device_dct_t *dcts;

        // For lkeys that cannot be contained in constmem.lkeys.
        // lkeys[idx - NVSHMEMI_IBGDA_MAX_CONST_LKEYS] gives the lkey of chunk idx.
        nvshmemi_ibgda_device_key_t *lkeys;

        // For rkeys that cannot be contained in constmem.rkeys.
        // rkeys[(idx * npes + pe) - NVSHMEMI_IBGDA_MAX_CONST_RKEYS] gives rkey of chunck idx
        // targeting peer pe.
        nvshmemi_ibgda_device_key_t *rkeys;
    } globalmem;

    void *extra;
    uint8_t reserved[NVSHMEMI_IBGDA_STATE_PADDING];
} nvshmemi_ibgda_device_state_v1;
static_assert(sizeof(nvshmemi_ibgda_device_state_v1) == 8384,
              "ibgda_device_state_v1 must be 8384 bytes.");

typedef struct {
    int version;
    uint32_t num_shared_dcis;
    uint32_t num_exclusive_dcis;
    nvshmemi_ibgda_device_qp_map_type_t dci_map_type;
    uint32_t ndcts_per_pe;
    uint32_t num_qp_groups;
    uint32_t num_dct_groups;
    uint32_t num_rc_per_pe;
    nvshmemi_ibgda_device_qp_map_type_t rc_map_type;
    uint32_t num_requests_in_batch; /* always a power of 2 */
    size_t log2_hgmem_granularity;
    int num_devices_initialized;
    bool nic_buf_on_gpumem;
    bool support_half_av_seg;
    bool may_skip_cst;
    bool use_async_postsend;

    struct {
        // lkeys[idx] gives the lkey of chunk idx.
        nvshmemi_ibgda_device_key_t lkeys[NVSHMEMI_IBGDA_MAX_CONST_LKEYS];

        // rkeys[idx * npes + pe] gives rkey of chunck idx targeting peer pe.
        nvshmemi_ibgda_device_key_t rkeys[NVSHMEMI_IBGDA_MAX_CONST_RKEYS];

        nvshmemi_ibgda_device_dct_t dcts[NVSHMEMI_IBGDA_MAX_CONST_DCTS];
    } constmem;

    struct {
        uint8_t *qp_group_switches;
        nvshmemi_ibgda_device_cq_t *cqs;  // For both dcis and rcs. CQs for DCIs come first.
        nvshmemi_ibgda_device_qp_t *dcis;
        nvshmemi_ibgda_device_qp_t *rcs;
        nvshmemi_ibgda_device_local_only_mhandle *local_only_mhandle_head;

        // For dcts that cannot be contained in constmem.lkeys.
        // dcts[idx - NVSHMEMI_IBGDA_MAX_CONST_DCTS] gives the dct of idx.
        nvshmemi_ibgda_device_dct_t *dcts;

        // For lkeys that cannot be contained in constmem.lkeys.
        // lkeys[idx - NVSHMEMI_IBGDA_MAX_CONST_LKEYS] gives the lkey of chunk idx.
        nvshmemi_ibgda_device_key_t *lkeys;

        // For rkeys that cannot be contained in constmem.rkeys.
        // rkeys[(idx * npes + pe) - NVSHMEMI_IBGDA_MAX_CONST_RKEYS] gives rkey of chunck idx
        // targeting peer pe.
        nvshmemi_ibgda_device_key_t *rkeys;
    } globalmem;
    int num_default_rc_per_pe;
    void *extra;
    nvshmemi_ibgda_device_type_t device_type;
    uint8_t has_write_imm_recv_qps;
    uint8_t troce_masked_atomics;
    uint8_t reserved[NVSHMEMI_IBGDA_STATE_PADDING_V2 - 3];
} nvshmemi_ibgda_device_state_v2;
static_assert(sizeof(nvshmemi_ibgda_device_state_v2) == 8384,
              "ibgda_device_state_v2 must be 8384 bytes.");

typedef nvshmemi_ibgda_device_state_v2 nvshmemi_ibgda_device_state_t;

#if defined(__HGGCCC_RDC__)
extern __constant__ nvshmemi_ibgda_device_state_t nvshmemi_ibgda_device_state_d;
#elif defined(__clang__) && !defined(__HGGC__)
#ifdef __HGGCCC__
// Clang HGGC mode: use __constant__ only (avoid address_space to fix LLVM21)
extern __constant__ nvshmemi_ibgda_device_state_t nvshmemi_ibgda_device_state_d;
#else
// Plain Clang-to-HGTIX bitcode: use address_space(4) only
extern __attribute__((address_space(4))) nvshmemi_ibgda_device_state_t nvshmemi_ibgda_device_state_d;
#endif
#elif defined(__HGGC_ARCH__)
// hggc device compilation (non-RDC mode)
extern __constant__ nvshmemi_ibgda_device_state_t nvshmemi_ibgda_device_state_d;
#endif

#endif /* _NVSHMEMI_IBGDA_COMMON_H_ */
