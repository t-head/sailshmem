/*
 * Copyright (c) 2016-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#include <assert.h>
#include <errno.h>   // for EINVAL
#include <stdint.h>  // IWYU pragma: keep
// IWYU pragma: no_include <bits/stdint-uintn.h>
#include <hggc.h>
#include <hggc_runtime.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
// IWYU pragma: no_include <mm_malloc.h>
#include <string.h>
#include <unistd.h>
#include <atomic>
#include <cstddef>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "internal/host_transport/hggcwrap.h"
#include "bootstrap_host_transport/env_defs_internal.h"
#ifdef NVSHMEM_USE_GDRCOPY
#include "gdrapi.h"
#endif
#include "infiniband/verbs.h"
#include "non_abi/nvshmem_build_options.h"
#include "device_host_transport/nvshmem_constants.h"
#include "device_host_transport/nvshmem_common_transport.h"
#include "internal/bootstrap_host_transport/nvshmemi_bootstrap_defines.h"
#include "internal/host_transport/nvshmemi_transport_defines.h"
#include "non_abi/nvshmemx_error.h"
#include "non_abi/nvshmem_version.h"
#include "internal/host_transport/transport.h"
#include "transport_common.h"
#ifdef NVSHMEM_USE_GDRCOPY
#include "transport_gdr_common.h"
#endif
#include "transport_ib_common.h"
#include "ibrc_nic_ops.h"
#include "ibrc_troce_atomic.h"
#include "troce_version.h"
#include "nic_provider.h"

#ifdef NVSHMEM_X86_64
#include <immintrin.h>  // IWYU pragma: keep
#endif
// IWYU pragma: no_include <xmmintrin.h>

bool ibrc_use_rq;
int ibrc_rq_depth;

// Helper functions to access qp_depth and srq_depth from state
static inline int get_ibrc_qp_depth(nvshmemt_ib_common_state_t state) { return state->qp_depth; }

static inline int get_ibrc_srq_depth(nvshmemt_ib_common_state_t state) { return state->srq_depth; }

#define IBRC_SRQ_MASK(state) (get_ibrc_srq_depth(state) - 1)
#define IBRC_REQUEST_QUEUE_MASK(state) (get_ibrc_qp_depth(state) - 1)
#define IBRC_BUF_SIZE 64

#if defined(NVSHMEM_X86_64)
#define IBRC_CACHELINE 64
#elif defined(NVSHMEM_PPC64LE)
#define IBRC_CACHELINE 128
#elif defined(NVSHMEM_AARCH64)
#define IBRC_CACHELINE 64
#else
#error Unknown cache line size
#endif

#define MAX_NUM_HCAS 48
#define MAX_NUM_PORTS 4
#define MAX_NUM_PES_PER_NODE 32
#ifdef NVSHMEM_USE_GDRCOPY
#define BAR_READ_BUFSIZE (2 * 1024 * 1024)
#else
#define BAR_READ_BUFSIZE (sizeof(uint64_t))
#endif
#define IBRC_GRH_HOP_LIMIT 255

// Enum values are now defined in transport_ib_common.h

#ifdef NVSHMEM_USE_GDRCOPY
struct ibrc_gdrcopy_mapping {
    void *cpu_ptr_base = nullptr;
    gdr_mh_t mh{};
    bool pinned = false;
    bool mapped = false;
};
#endif

struct ibrc_request {
    struct ibv_send_wr sr;
    struct ibv_send_wr *bad_sr;
    struct ibv_sge sge;
};

struct ibrc_atomic_op {
    nvshmemi_amo_t op; /* high bit (NVSHMEMI_AMO_FLOAT_BIT) encodes float type */
    void *addr;
    void *retaddr;
    uint32_t retrkey;
    uint64_t retflag;
    uint32_t elembytes;
    uint64_t compare;
    uint64_t swap_add;
};

typedef struct ibrc_buf {
    struct ibv_recv_wr rwr;
    struct ibv_recv_wr *bad_rwr;
    struct ibv_sge sge;
    int qp_num;
    int *posted_count;  // Counter of the RQ or SRQ that owns this posted WR.
    alignas(64) char buf[IBRC_BUF_SIZE];
} ibrc_buf_t;
static_assert(offsetof(ibrc_buf_t, buf) % 64 == 0,
              "IBRC receive buffer must be aligned for EIC");
static_assert(sizeof(ibrc_buf_t) % 64 == 0,
              "IBRC receive pool stride must preserve EIC alignment");
ibrc_buf_t *bpool;
size_t bpool_size;
static std::vector<void *> bpool_free;
static std::deque<void *> bqueue_toprocess;

struct ibrc_send_cq {
    struct ibv_cq *cq;
    size_t reserved_send_wr;
    struct ibrc_send_cq *next;
};

struct ibrc_device {
    struct nvshmemt_ib_common_device common_device;
    nic_provider_type_t provider_type;
    uint32_t troce_masked;
    bool multi_path_supported;
    // bpool information
    struct ibv_srq *srq;
    int srq_posted;
    struct ibv_mr *bpool_mr;
    struct ibv_cq *recv_cq;
    struct ibrc_send_cq *send_cqs;
    struct ibrc_send_cq *send_cq_tail;
};

struct ibrc_ep {
    struct nvshmemt_ib_common_ep common_ep; /* Must be first for casting */
    int devid;
    int portid;
    struct ibv_qp *qp;
    struct ibv_cq *send_cq;
    struct ibv_cq *recv_cq;
    struct ibrc_request *req;
    int rq_posted;
    bool sync_signal_requires_quiet;
    volatile uint64_t ep_atomics_issued;
    volatile uint64_t ep_atomics_acked;
};

typedef struct ibrc_mem_handle_info {
    struct ibv_mr *mr;
    void *ptr;
    size_t size;
    void *cpu_ptr;  // CPU-accessible pointer: set via GDRCopy map or directly for SYSMEM
#ifdef NVSHMEM_USE_GDRCOPY
    ibrc_gdrcopy_mapping gdrcopy;
#endif
} ibrc_mem_handle_info_t;
ibrc_mem_handle_info_t *dummy_local_mem;
pthread_mutex_t ibrc_mutex_recv_progress;
pthread_mutex_t ibrc_mutex_send_progress;

static std::map<unsigned int, long unsigned int> qp_map;
static uint64_t connected_qp_count;

static int use_ib_native_atomics = 1;
/* Maximum number of RDMA Read & Atomic operations that can be outstanding per QP */
static int nvshmemt_ibrc_max_rd_atomic = INT_MAX;
static bool use_gdrcopy = 0;
static std::atomic<bool> use_cpu_atomics{
    false};  // true when send-based atomics are possible (GDRCopy or SYSMEM)
static volatile uint64_t atomics_received = 0;
static volatile uint64_t atomics_processed = 0;
static volatile uint64_t atomics_issued = 0;
static volatile uint64_t atomics_completed = 0;
static volatile uint64_t atomics_acked = 0;
static bool is_egm = false;
#ifdef NVSHMEM_USE_GDRCOPY
static gdr_t gdr_desc;
static struct gdrcopy_function_table gdrcopy_ftable;
static void *gdrcopy_handle = NULL;

static int nvshmemt_ibrc_release_gdrcopy_mapping(ibrc_mem_handle_info_t &handle_info) {
    int status = 0;
    int first_error = 0;
    auto &mapping = handle_info.gdrcopy;

    if (mapping.mapped) {
        status = gdrcopy_ftable.unmap(gdr_desc, mapping.mh, mapping.cpu_ptr_base,
                                      handle_info.size);
        if (status == 0) {
            mapping.mapped = false;
            mapping.cpu_ptr_base = nullptr;
        } else if (!first_error) {
            first_error = status;
        }
    }

    if (mapping.pinned) {
        status = gdrcopy_ftable.unpin_buffer(gdr_desc, mapping.mh);
        if (status == 0) {
            mapping.pinned = false;
            mapping.mh = {};
            if (first_error) {
                mapping.mapped = false;
                mapping.cpu_ptr_base = nullptr;
            }
        } else if (!first_error) {
            first_error = status;
        }
    }

    return first_error;
}
#endif

static struct nvshmemt_ibv_function_table ftable;
static void *ibv_handle;

static const struct ibrc_nic_ops *ibrc_ops;

int progress_send(nvshmemt_ib_common_state_t ibrc_state);
int progress_recv_wrapper(nvshmem_transport_t tcurr, nvshmemt_ib_wait_predicate_t wait_predicate);

// Allocate memory to be potentially ibv_reg_mr'd. This needs to be
// // allocated on separate pages as those pages will be marked DONTFORK
// // and if they are shared, that could cause a crash in a child process
static int nvshmemi_ib_malloc_debug(void **ptr, size_t size, int log_level, const char *filefunc,
                                    int line) {
    size_t page_size = sysconf(_SC_PAGESIZE);
    void *p;
    int size_aligned = ROUNDUP(size, page_size);
    int ret = posix_memalign(&p, page_size, size_aligned);
    if (ret != 0) return -1;
    memset(p, 0, size);
    *ptr = p;
    INFO(log_level, "%s:%d Ib Alloc Size %ld pointer %p", filefunc, line, size, *ptr);
    return 0;
}
#define nvshmemi_ib_malloc(...) nvshmemi_ib_malloc_debug(__VA_ARGS__, __FILENAME__, __LINE__)

ibrc_mem_handle_info_t *get_mem_handle_info(nvshmem_transport_t t, void *gpu_ptr) {
    nvshmemt_ib_common_state_t ibrc_state = (nvshmemt_ib_common_state_t)t->state;

    return (ibrc_mem_handle_info_t *)nvshmemt_mem_handle_cache_get(t, ibrc_state->cache, gpu_ptr);
}

inline int refill_rq(struct ibrc_device *device, struct ibrc_ep *ep) {
    int status = 0;

    while ((ep->rq_posted < ibrc_rq_depth) && !bpool_free.empty()) {
        ibrc_buf_t *buf = (ibrc_buf_t *)bpool_free.back();

        buf->posted_count = &ep->rq_posted;
        buf->rwr.next = NULL;
        buf->rwr.wr_id = (uint64_t)buf;
        buf->rwr.sg_list = &(buf->sge);
        buf->rwr.num_sge = 1;

        buf->sge.addr = (uint64_t)buf->buf;
        buf->sge.length = IBRC_BUF_SIZE;
        buf->sge.lkey = device->bpool_mr->lkey;

        status = ibv_post_recv(ep->qp, &buf->rwr, &buf->bad_rwr);
        NVSHMEMT_ERRNO_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                    "ibv_post_recv failed \n");

        bpool_free.pop_back();
        ep->rq_posted++;
    }

out:
    return status;
}

static const char *ibrc_wc_status_string(enum ibv_wc_status status) {
    switch (status) {
        case IBV_WC_SUCCESS:
            return "success";
        case IBV_WC_LOC_LEN_ERR:
            return "local length error";
        case IBV_WC_LOC_QP_OP_ERR:
            return "local QP operation error";
        case IBV_WC_LOC_PROT_ERR:
            return "local protection error";
        case IBV_WC_WR_FLUSH_ERR:
            return "work request flushed error";
        case IBV_WC_MW_BIND_ERR:
            return "memory window bind error";
        case IBV_WC_BAD_RESP_ERR:
            return "bad response error";
        case IBV_WC_LOC_ACCESS_ERR:
            return "local access error";
        case IBV_WC_REM_INV_REQ_ERR:
            return "remote invalid request error";
        case IBV_WC_REM_ACCESS_ERR:
            return "remote access error";
        case IBV_WC_REM_OP_ERR:
            return "remote operation error";
        case IBV_WC_RETRY_EXC_ERR:
            return "transport retry counter exceeded";
        case IBV_WC_RNR_RETRY_EXC_ERR:
            return "RNR retry counter exceeded";
        case IBV_WC_REM_ABORT_ERR:
            return "remote aborted error";
        case IBV_WC_GENERAL_ERR:
            return "general error";
        default:
            return "unknown completion error";
    }
}

inline int refill_srq(struct ibrc_device *device, nvshmemt_ib_common_state_t ibrc_state) {
    int status = 0;

    while ((device->srq_posted < get_ibrc_srq_depth(ibrc_state)) && !bpool_free.empty()) {
        ibrc_buf_t *buf = (ibrc_buf_t *)bpool_free.back();

        buf->posted_count = &device->srq_posted;
        buf->rwr.next = NULL;
        buf->rwr.wr_id = (uint64_t)buf;
        buf->rwr.sg_list = &(buf->sge);
        buf->rwr.num_sge = 1;

        buf->sge.addr = (uint64_t)buf->buf;
        buf->sge.length = IBRC_BUF_SIZE;
        buf->sge.lkey = device->bpool_mr->lkey;

        status = ibv_post_srq_recv(device->srq, &buf->rwr, &buf->bad_rwr);
        NVSHMEMT_ERRNO_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                    "ibv_post_srq_recv failed \n");

        bpool_free.pop_back();
        device->srq_posted++;
    }

out:
    return status;
}

int nvshmemt_ibrc_show_info(struct nvshmem_transport * /*transport*/, int /*style*/) {
    NVSHMEMI_ERROR_PRINT("ibrc show info not implemented");
    return 0;
}

int nvshmemt_ibrc_can_reach_peer(int *access, struct nvshmem_transport_pe_info * /*peer_info*/,
                                 nvshmem_transport_t /*t*/) {
    int status = 0;

    *access = NVSHMEM_TRANSPORT_CAP_CPU_WRITE | NVSHMEM_TRANSPORT_CAP_CPU_READ |
              NVSHMEM_TRANSPORT_CAP_CPU_ATOMICS;

    return status;
}

static int ensure_rq_buffer_pool_capacity(nvshmem_transport_t t,
                                          nvshmemt_ib_common_state_t ibrc_state,
                                          int ep_count) {
    int status = 0;
    size_t peer_count;
    size_t qp_count;
    size_t required_buffers;
    size_t target_buffers;
    ibrc_buf_t *new_bpool = NULL;

    if (!ibrc_use_rq) return 0;
    if (!t || t->n_pes < 1 || ep_count < 1 || ibrc_rq_depth < 1) {
        NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INVALID_VALUE, out,
                           "invalid RQ capacity inputs: n_pes=%d ep_count=%d rq_depth=%d\n",
                           t ? t->n_pes : -1, ep_count, ibrc_rq_depth);
    }

    /* Include self: collective SIGNAL_ADD can use the proxy even when the
     * payload is copied locally. Its loopback endpoints need ordinary RQs. */
    peer_count = (size_t)t->n_pes;
    if (peer_count && (size_t)ep_count > (SIZE_MAX - 1) / peer_count) {
        NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INVALID_VALUE, out,
                           "RQ QP count overflow: peers=%zu ep_count=%d\n", peer_count,
                           ep_count);
    }
    /* One additional QP is reserved for setup_cst_loopback(). */
    qp_count = peer_count * (size_t)ep_count + 1;
    if ((size_t)ibrc_rq_depth > SIZE_MAX / qp_count) {
        NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INVALID_VALUE, out,
                           "RQ buffer count overflow: qps=%zu rq_depth=%d\n", qp_count,
                           ibrc_rq_depth);
    }
    required_buffers = qp_count * (size_t)ibrc_rq_depth;

    if (bpool_size >= required_buffers) return 0;

    if (ibrc_state->ep || ibrc_state->options->RQ_TOTAL_BUFF_DEPTH_provided) {
        NVSHMEMI_ERROR_JMP(
            status, NVSHMEMX_ERROR_INVALID_VALUE, out,
            "SAILSHMEM_RQ_TOTAL_BUFF_DEPTH is too small for the initial per-QP RQs: "
            "required=%zu actual=%zu (qps=%zu rq_depth=%d)\n",
            required_buffers, bpool_size, qp_count, ibrc_rq_depth);
    }

    /* Keep one spare buffer so a receive being processed does not immediately
     * prevent the completed QP from being refilled. */
    if (required_buffers == SIZE_MAX) {
        NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INVALID_VALUE, out,
                           "RQ buffer reserve overflow\n");
    }
    target_buffers = required_buffers + 1;
    if (target_buffers > SIZE_MAX / sizeof(*new_bpool)) {
        NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INVALID_VALUE, out,
                           "RQ buffer allocation size overflow: buffers=%zu\n", target_buffers);
    }

    status = nvshmemi_ib_malloc((void **)&new_bpool, target_buffers * sizeof(*new_bpool),
                                ibrc_state->log_level);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                          "unable to grow RQ buffer pool to %zu buffers\n", target_buffers);

    bpool_free.clear();
    free(bpool);
    bpool = new_bpool;
    new_bpool = NULL;
    bpool_size = target_buffers;
    for (size_t i = 0; i < bpool_size; ++i) {
        bpool_free.push_back((void *)(bpool + i));
    }
    INFO(ibrc_state->log_level,
         "IBRC: grew default RQ buffer pool to %zu buffers (initial requirement=%zu)",
         bpool_size, required_buffers);

out:
    if (new_bpool) free(new_bpool);
    return status;
}

static int ibrc_connect_endpoints(nvshmem_transport_t t, int *selected_dev_ids,
                                  int num_selected_devs, int *out_qp_indices, int num_qps) {
    auto *state = static_cast<nvshmemt_ib_common_state_t>(t->state);
    // EIC has no SRQ. Reserve its initial self/peer/CST receive buffers before
    // registration; preserve rebase's dynamic-QP path and other providers.
    if (ibrc_ops->preallocate_initial_rq && !state->ep) {
        int64_t ep_count =
            int64_t(state->options->IBRC_PROXY_EP_NUM > 0 ? state->options->IBRC_PROXY_EP_NUM : 1) +
            (num_qps > 0 ? num_qps : state->options->IB_NUM_RC_PER_DEVICE);
        if (ep_count < 1 || ep_count > INT_MAX) return NVSHMEMX_ERROR_INVALID_VALUE;
        int status = ensure_rq_buffer_pool_capacity(t, state, static_cast<int>(ep_count));
        if (status) return status;
    }
    if (ibrc_ops->provider == NIC_PROVIDER_TROCE && !state->ep && num_selected_devs > 0) {
        auto *device = static_cast<ibrc_device *>(state->devices) + state->dev_ids[selected_dev_ids[0]];
        t->atomics_complete_on_quiet = device->troce_masked == TROCE_MASKED_V1;
    }
    int status = nvshmemt_ib_common_connect_endpoints(t, selected_dev_ids, num_selected_devs,
                                                       out_qp_indices, num_qps);
    if (status || state->cst_ep) return status;

    if (ibrc_ops->provider == NIC_PROVIDER_TROCE)
        INFO(state->log_level, "TROCE IBRC masked negotiated=%d", t->atomics_complete_on_quiet);
    // Keep the one-time CST QP out of the per-peer data QP allocation sequence.
    return nvshmemt_ib_common_setup_cst_loopback(state->selected_dev_id, t);
}

/* Common PCI enumeration delegates the selected provider's path policy. */
static int ibrc_get_pci_path(
    struct ibv_device *dev, struct ibv_context *ctx,
    const struct nvshmemt_ibv_function_table *verbs, char **path, bool *data_direct,
    int log_level, void *) {
    return ibrc_ops->get_pci_path(dev, ctx, verbs, path, data_direct, log_level);
}

/* Reserve the software posting limit, not the provider's rounded SQ allocation.
 * Capacity-based partitioning leaves one CQE spare and uses the capacity
 * returned by create_cq(). Single-CQ providers retain their shared CQ.
 * Dynamic endpoint creation can overlap send progress; protect CQ publication
 * and reservations with the same mutex used by progress_send(). */
static bool send_cq_has_room(const struct ibrc_send_cq *entry, size_t send_wr) {
    if (!entry || !entry->cq || entry->cq->cqe <= 1) return false;
    const size_t capacity = (size_t)entry->cq->cqe - 1;
    return entry->reserved_send_wr <= capacity &&
           send_wr <= capacity - entry->reserved_send_wr;
}

static int get_send_cq(struct ibrc_device *device, int qp_depth, struct ibrc_send_cq **result) {
    int status = 0;
    struct ibrc_send_cq *entry = NULL;
    int requested_cqe = 0;
    if (qp_depth < 1) return NVSHMEMX_ERROR_INVALID_VALUE;
    pthread_mutex_lock(&ibrc_mutex_send_progress);
    entry = device->send_cq_tail;
    if (entry && (ibrc_ops->use_single_send_cq ||
                  send_cq_has_room(entry, (size_t)qp_depth))) goto reserve;

    entry = (struct ibrc_send_cq *)calloc(1, sizeof(*entry));
    NVSHMEMI_NULL_ERROR_JMP(entry, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "send CQ state allocation failed\n");
    requested_cqe = ibrc_ops->cq_size(device->common_device.device_attr.max_cqe);
    entry->cq = ftable.create_cq(device->common_device.context, requested_cqe, NULL, NULL, 0);
    NVSHMEMT_ERRNO_NULL_ERROR_JMP(entry->cq, status, NVSHMEMX_ERROR_INTERNAL, out,
                                  "send CQ creation failed\n");
    if (!ibrc_ops->use_single_send_cq && !send_cq_has_room(entry, (size_t)qp_depth)) {
        NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INVALID_VALUE, out,
                           "QP depth %d exceeds send CQ capacity %d with one CQE reserved\n",
                           qp_depth, entry->cq->cqe);
    }
    if (device->send_cq_tail) {
        device->send_cq_tail->next = entry;
    } else {
        device->send_cqs = entry;
    }
    device->send_cq_tail = entry;

reserve:
    entry->reserved_send_wr += (size_t)qp_depth;
    *result = entry;

out:
    if (status) {
        if (entry) {
            if (entry->cq) {
                int cleanup_status = ftable.destroy_cq(entry->cq);
                if (cleanup_status)
                    NVSHMEMI_WARN_PRINT("IBRC: failed to destroy unassigned send CQ %p: %d\n",
                                        (void *)entry->cq, cleanup_status);
            }
            free(entry);
        }
    }
    pthread_mutex_unlock(&ibrc_mutex_send_progress);
    return status;
}

static void release_send_cq(struct ibrc_send_cq *entry, int qp_depth) {
    pthread_mutex_lock(&ibrc_mutex_send_progress);
    assert(entry->reserved_send_wr >= (size_t)qp_depth);
    entry->reserved_send_wr -= (size_t)qp_depth;
    pthread_mutex_unlock(&ibrc_mutex_send_progress);
}

static int ep_create(void **ep_ptr, int devid, nvshmem_transport_t t) {
    int status = 0;
    struct ibrc_ep *ep = NULL;
    struct ibrc_send_cq *send_cq = NULL;
    struct ibrc_ep **my_ep_ptr = (struct ibrc_ep **)ep_ptr;
    struct ibv_qp_init_attr init_attr;
    struct ibv_qp_attr attr;
    bool multi_path_created = false;
    int flags;
    nvshmemt_ib_common_state_t ibrc_state = (nvshmemt_ib_common_state_t)t->state;
    struct ibrc_device *device =
        ((struct ibrc_device *)ibrc_state->devices + ibrc_state->dev_ids[devid]);
    int portid = ibrc_state->port_ids[devid];
    const struct ibv_port_attr *port_attr = device->common_device.port_attr + (portid - 1);
    const int pkey_index = ibrc_state->options->IB_PKEY_INDEX;
    const int qp_depth = get_ibrc_qp_depth(ibrc_state);
    struct ibv_context *context = device->common_device.context;
    struct ibv_pd *pd = device->common_device.pd;

    if (pkey_index < 0 || pkey_index >= port_attr->pkey_tbl_len) {
        NVSHMEMI_ERROR_JMP(
            status, NVSHMEMX_ERROR_INVALID_VALUE, out,
            "Invalid NVSHMEM_IB_PKEY_INDEX %d for IBRC QP: expected 0 <= "
            "NVSHMEM_IB_PKEY_INDEX < pkey_tbl_len (%hu); pe %d device %s devid %d port %d "
            "link_layer %s lid %hu\n", pkey_index, port_attr->pkey_tbl_len, t->my_pe,
            device->common_device.dev->name, ibrc_state->dev_ids[devid], portid,
            nvshmemt_ib_common_link_layer_name(port_attr->link_layer), port_attr->lid);
    }

    // algining ep structure to prevent split tranactions when accessing head_op_id and
    // tail_op_id which can be used in inter-thread synchronization
    // TODO: use atomic variables instead to rely on language memory model guarantees
    status = posix_memalign((void **)&ep, IBRC_CACHELINE, sizeof(struct ibrc_ep));
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out, "ep allocation failed \n");
    memset((void *)ep, 0, sizeof(struct ibrc_ep));

    status = get_send_cq(device, qp_depth, &send_cq);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                          "send cq allocation failed \n");
    ep->send_cq = send_cq->cq;

    if (ibrc_use_rq) {
        if (!device->recv_cq) {
            device->recv_cq = ftable.create_cq(
                context, ibrc_ops->cq_size(device->common_device.device_attr.max_cqe),
                NULL, NULL, 0);
            NVSHMEMT_ERRNO_NULL_ERROR_JMP(device->recv_cq, status, NVSHMEMX_ERROR_INTERNAL, out,
                                          "recv cq creation failed \n");
        }
    } else if (!device->srq) {
        struct ibv_srq_init_attr srq_init_attr;
        memset(&srq_init_attr, 0, sizeof(srq_init_attr));

        srq_init_attr.attr.max_wr = get_ibrc_srq_depth(ibrc_state);
        srq_init_attr.attr.max_sge = 1;

        device->srq = ftable.create_srq(pd, &srq_init_attr);
        NVSHMEMT_ERRNO_NULL_ERROR_JMP(device->srq, status, NVSHMEMX_ERROR_INTERNAL, out,
                                      "ibv_create_srq failed \n");

        device->recv_cq = ftable.create_cq(context, get_ibrc_srq_depth(ibrc_state), NULL, NULL, 0);
        NVSHMEMT_ERRNO_NULL_ERROR_JMP(device->recv_cq, status, NVSHMEMX_ERROR_INTERNAL, out,
                                      "ibv_create_cq failed \n");
    }
    assert(device->recv_cq != NULL);
    ep->recv_cq = device->recv_cq;

    memset(&init_attr, 0, sizeof(struct ibv_qp_init_attr));
    if (ibrc_use_rq) {
        init_attr.send_cq = ep->send_cq;
        init_attr.recv_cq = ep->recv_cq;
        init_attr.qp_type = IBV_QPT_RC;
        init_attr.cap.max_send_wr = qp_depth;
        init_attr.cap.max_recv_wr = ibrc_rq_depth;
        init_attr.cap.max_send_sge = 1;
        init_attr.cap.max_recv_sge = 1;
        init_attr.cap.max_inline_data = ibrc_ops->max_inline_size;
    } else {
        init_attr.srq = device->srq;
        init_attr.send_cq = ep->send_cq;
        init_attr.recv_cq = ep->recv_cq;
        init_attr.qp_type = IBV_QPT_RC;
        init_attr.cap.max_send_wr = qp_depth;
        init_attr.cap.max_recv_wr = 0;
        init_attr.cap.max_send_sge = 1;
        init_attr.cap.max_recv_sge = 0;
        init_attr.cap.max_inline_data = ibrc_ops->max_inline_size;
    }

    if (ibrc_state->options->IBRC_ENABLE_MULTI_PATH && device->multi_path_supported &&
        ibrc_ops->create_multi_path_qp) {
        ep->qp = ibrc_ops->create_multi_path_qp(
            pd, &init_attr, ibrc_state->log_level);
    }
    multi_path_created = ep->qp != nullptr;
    if (!ep->qp) ep->qp = ftable.create_qp(pd, &init_attr);
    NVSHMEMT_ERRNO_NULL_ERROR_JMP(
        ep->qp, status, NVSHMEMX_ERROR_INTERNAL, out,
        "IBRC QP create failed: pe %d device %s devid %d port %d link_layer %s lid %u "
        "qp_type %d qp_depth %d srq_depth %d max_send_wr %u max_recv_wr %u "
        "max_send_sge %u max_recv_sge %u max_inline_data %u\n",
        t->my_pe, device->common_device.dev->name, ibrc_state->dev_ids[devid], portid,
        nvshmemt_ib_common_link_layer_name(device->common_device.port_attr[portid - 1].link_layer),
        device->common_device.port_attr[portid - 1].lid, init_attr.qp_type,
        qp_depth, get_ibrc_srq_depth(ibrc_state), init_attr.cap.max_send_wr,
        init_attr.cap.max_recv_wr, init_attr.cap.max_send_sge, init_attr.cap.max_recv_sge,
        init_attr.cap.max_inline_data);

    memset(&attr, 0, sizeof(struct ibv_qp_attr));
    attr.qp_state = IBV_QPS_INIT;
    attr.pkey_index = static_cast<uint16_t>(pkey_index);
    attr.port_num = portid;
    attr.qp_access_flags = IBV_ACCESS_REMOTE_WRITE | IBV_ACCESS_REMOTE_READ |
                           IBV_ACCESS_LOCAL_WRITE;
    if (ibrc_ops->has_remote_atomic) attr.qp_access_flags |= IBV_ACCESS_REMOTE_ATOMIC;
    flags = IBV_QP_STATE | IBV_QP_PKEY_INDEX | IBV_QP_PORT | IBV_QP_ACCESS_FLAGS;

    status = ftable.modify_qp(ep->qp, &attr, flags);
    NVSHMEMT_ERRNO_NZ_ERROR_JMP(
        status, NVSHMEMX_ERROR_INTERNAL, out,
        "IBRC QP modify RESET->INIT failed: pe %d device %s devid %d port %d "
        "link_layer %s lid %u local_qpn %u pkey_index %u access_flags %d flags %d "
        "\n",
        t->my_pe, device->common_device.dev->name, ibrc_state->dev_ids[devid], portid,
        nvshmemt_ib_common_link_layer_name(device->common_device.port_attr[portid - 1].link_layer),
        device->common_device.port_attr[portid - 1].lid, ep->qp->qp_num, attr.pkey_index,
        attr.qp_access_flags, flags);
    if (multi_path_created) {
        INFO(ibrc_state->log_level, "IBRC: RC QP %u initialized with provider multi-path support",
             ep->qp->qp_num);
    }

    ep->req =
        (struct ibrc_request *)malloc(sizeof(struct ibrc_request) * qp_depth);
    NVSHMEMI_NULL_ERROR_JMP(ep->req, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "req allocation failed \n");

    /* Initialize common_ep fields */
    ep->common_ep.head_op_id = 0;
    ep->common_ep.tail_op_id = 0;
    ep->sync_signal_requires_quiet =
        ibrc_ops->sync_signal_requires_quiet || multi_path_created;
    ep->common_ep.transport = t;

    ep->devid = ibrc_state->dev_ids[devid];
    ep->portid = portid;

    // Publish dynamic endpoints under the lock used by completion lookup.
    pthread_mutex_lock(&ibrc_mutex_send_progress);
    qp_map.insert(std::make_pair((unsigned int)ep->qp->qp_num, (long unsigned int)ep));
    pthread_mutex_unlock(&ibrc_mutex_send_progress);

    *my_ep_ptr = ep;

out:
    if (status) {
        if (ep) {
            bool qp_destroyed = true;
            if (ep->qp) {
                int cleanup_status = ftable.destroy_qp(ep->qp);
                if (cleanup_status) {
                    NVSHMEMI_WARN_PRINT("IBRC: failed to destroy partially initialized QP %p: "
                                        "%d; retaining send CQ reservation\n",
                                        (void *)ep->qp, cleanup_status);
                    qp_destroyed = false;
                }
            }
            if (send_cq && qp_destroyed) release_send_cq(send_cq, qp_depth);
            free(ep->req);
            free(ep);
        }
    }
    return status;
}

static int ep_connect(struct ibrc_ep *ep, struct nvshmemt_ib_common_ep_handle *ep_handle) {
    int status = 0;
    struct ibv_qp_attr attr;
    int flags;
    int devid = ep->devid;
    int portid = ep->portid;
    nvshmem_transport_t t = (nvshmem_transport_t)ep->common_ep.transport;
    nvshmemt_ib_common_state_t ibrc_state = (nvshmemt_ib_common_state_t)t->state;
    struct ibrc_device *device = ((struct ibrc_device *)ibrc_state->devices + devid);
    struct ibv_port_attr *port_attr = device->common_device.port_attr + (portid - 1);

    memset(&attr, 0, sizeof(struct ibv_qp_attr));
    attr.qp_state = IBV_QPS_RTR;
    attr.path_mtu = port_attr->active_mtu < ep_handle->mtu ? port_attr->active_mtu : ep_handle->mtu;
    if (device->provider_type == NIC_PROVIDER_TROCE) {
        static_assert(sizeof(nvshmemt_ib_common_ep_handle) == 32 &&
                      offsetof(nvshmemt_ib_common_ep_handle, spn) == 16, "RC handle ABI changed");
        // A late QP must not change the completion protocol already on the GPU.
        if (ibrc_state->cst_ep && t->atomics_complete_on_quiet &&
            ep_handle->troce_masked != TROCE_MASKED_V1)
            return NVSHMEMX_ERROR_NOT_SUPPORTED;
        if (!ibrc_state->cst_ep)
            t->atomics_complete_on_quiet =
                troce_masked_agreed(t->atomics_complete_on_quiet, ep_handle->troce_masked);
    }
    attr.dest_qp_num = ep_handle->qpn;
    attr.rq_psn = 0;

    auto set_grh_fields = [&]() {
        attr.ah_attr.is_global = 1;
        attr.ah_attr.grh.dgid.global.subnet_prefix = ep_handle->spn;
        attr.ah_attr.grh.dgid.global.interface_id = ep_handle->iid;
        attr.ah_attr.grh.flow_label = 0;
        attr.ah_attr.grh.sgid_index = device->common_device.gid_info[portid - 1].local_gid_index;
        attr.ah_attr.grh.hop_limit = IBRC_GRH_HOP_LIMIT;
        attr.ah_attr.grh.traffic_class = ibrc_state->options->IB_TRAFFIC_CLASS;
    };

    if (port_attr->link_layer == IBV_LINK_LAYER_INFINIBAND) {
        struct nvshmemt_ib_qp_path path = nvshmemt_ib_select_qp_path(
            &device->common_device.gid_info[portid - 1].local_gid, port_attr->lid, ep_handle->lid,
            ep_handle->spn, ep_handle->iid);
        attr.ah_attr.dlid = path.dlid;
        /* GRH is needed for GRH-only ports, cross-subnet IB, and ambiguous same-LID paths. */
        if (ibrc_state->options->IB_FORCE_GRH ||
            nvshmemt_ib_common_port_requires_grh(port_attr) || path.grh_required) {
            set_grh_fields();
        } else {
            attr.ah_attr.is_global = 0;
        }
    } else if (port_attr->link_layer == IBV_LINK_LAYER_ETHERNET) {
        ib_get_gid_index(&ftable, device->common_device.context, portid, port_attr,
                         &device->common_device.gid_info[portid - 1].local_gid_index,
                         ibrc_state->log_level, ibrc_state->options);
        ftable.query_gid(device->common_device.context, portid,
                         device->common_device.gid_info[portid - 1].local_gid_index,
                         &device->common_device.gid_info[portid - 1].local_gid);
        set_grh_fields();
    }
    attr.max_dest_rd_atomic = nvshmemt_ibrc_max_rd_atomic;
    attr.min_rnr_timer = 12;
    attr.ah_attr.sl = ibrc_state->options->IB_SL;
    attr.ah_attr.src_path_bits = 0;
    attr.ah_attr.port_num = portid;
    flags = IBV_QP_STATE | IBV_QP_AV | IBV_QP_PATH_MTU | IBV_QP_DEST_QPN | IBV_QP_RQ_PSN |
            IBV_QP_MIN_RNR_TIMER | IBV_QP_MAX_DEST_RD_ATOMIC;

    status = ftable.modify_qp(ep->qp, &attr, flags);
    if (status) {
        if (attr.ah_attr.is_global) {
            NVSHMEMI_ERROR_JMP(
                status, NVSHMEMX_ERROR_INTERNAL, out,
                "IBRC QP modify INIT->RTR failed: pe %d device %s devid %d port %d link_layer %s "
                "local_qpn %u remote_qpn %u lid %u remote_lid %u remote_gid 0x%llx:0x%llx "
                "gid_index %d path_mtu %d rq_psn %u max_dest_rd_atomic %d min_rnr_timer %d "
                "av_is_global %d av_hop_limit %u sl %d traffic_class %d flags %d status %d (%s)\n",
                t->my_pe, device->common_device.dev->name, devid, portid,
                nvshmemt_ib_common_link_layer_name(port_attr->link_layer), ep->qp->qp_num,
                ep_handle->qpn, port_attr->lid, ep_handle->lid,
                (unsigned long long)attr.ah_attr.grh.dgid.global.subnet_prefix,
                (unsigned long long)attr.ah_attr.grh.dgid.global.interface_id,
                device->common_device.gid_info[portid - 1].local_gid_index, attr.path_mtu,
                attr.rq_psn, attr.max_dest_rd_atomic, attr.min_rnr_timer, attr.ah_attr.is_global,
                attr.ah_attr.grh.hop_limit, attr.ah_attr.sl, attr.ah_attr.grh.traffic_class, flags,
                status, strerror(status));
        } else {
            NVSHMEMI_ERROR_JMP(
                status, NVSHMEMX_ERROR_INTERNAL, out,
                "IBRC QP modify INIT->RTR failed: pe %d device %s devid %d port %d link_layer %s "
                "local_qpn %u remote_qpn %u lid %u remote_lid %u path_mtu %d rq_psn %u "
                "max_dest_rd_atomic %d min_rnr_timer %d av_is_global %d av_dlid %u sl %d "
                "flags %d status %d (%s)\n",
                t->my_pe, device->common_device.dev->name, devid, portid,
                nvshmemt_ib_common_link_layer_name(port_attr->link_layer), ep->qp->qp_num,
                ep_handle->qpn, port_attr->lid, ep_handle->lid, attr.path_mtu, attr.rq_psn,
                attr.max_dest_rd_atomic, attr.min_rnr_timer, attr.ah_attr.is_global,
                attr.ah_attr.dlid, attr.ah_attr.sl, flags, status, strerror(status));
        }
    }

    memset(&attr, 0, sizeof(struct ibv_qp_attr));
    attr.qp_state = IBV_QPS_RTS;
    attr.sq_psn = 0;
    attr.timeout = (ibrc_ops->default_timeout >= 0 &&
                    !ibrc_state->options->IB_TIMEOUT_provided)
                       ? ibrc_ops->default_timeout : ibrc_state->options->IB_TIMEOUT;
    attr.retry_cnt = ibrc_state->options->IB_RETRY_CNT;
    attr.rnr_retry = 7;
    attr.max_rd_atomic = nvshmemt_ibrc_max_rd_atomic;
    flags = IBV_QP_STATE | IBV_QP_SQ_PSN | IBV_QP_TIMEOUT | IBV_QP_RETRY_CNT | IBV_QP_RNR_RETRY |
            IBV_QP_MAX_QP_RD_ATOMIC;

    status = ftable.modify_qp(ep->qp, &attr, flags);
    NVSHMEMT_ERRNO_NZ_ERROR_JMP(
        status, NVSHMEMX_ERROR_INTERNAL, out,
        "IBRC QP modify RTR->RTS failed: pe %d device %s devid %d port %d local_qpn %u "
        "remote_qpn %u sq_psn %u timeout %d retry_cnt %d rnr_retry %d max_rd_atomic %d "
        "flags %d\n",
        t->my_pe, device->common_device.dev->name, devid, portid, ep->qp->qp_num, ep_handle->qpn,
        attr.sq_psn, attr.timeout, attr.retry_cnt, attr.rnr_retry, attr.max_rd_atomic, flags);

    // register and post receive buffer pool
    if (!device->bpool_mr) {
        device->bpool_mr = ftable.reg_mr(
            device->common_device.pd, bpool, bpool_size * sizeof(ibrc_buf_t),
            IBV_ACCESS_LOCAL_WRITE | IBV_ACCESS_REMOTE_WRITE | IBV_ACCESS_REMOTE_READ);
        NVSHMEMI_NULL_ERROR_JMP(device->bpool_mr, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                                "mem registration failed \n");

        if (!ibrc_use_rq) {
            assert(device->srq != NULL);
            status = refill_srq(device, ibrc_state);
            NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "refill_srq failed \n");
        }
    }
    if (ibrc_use_rq) {
        status = refill_rq(device, ep);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "refill_rq failed \n");
    }

    connected_qp_count++;
out:
    return status;
}

int ep_get_handle(struct nvshmemt_ib_common_ep_handle *ep_handle, struct ibrc_ep *ep) {
    int status = 0;
    nvshmem_transport_t t = (nvshmem_transport_t)ep->common_ep.transport;
    nvshmemt_ib_common_state_t ibrc_state = (nvshmemt_ib_common_state_t)t->state;
    struct ibrc_device *device = ((struct ibrc_device *)ibrc_state->devices + ep->devid);

    ep_handle->lid = device->common_device.port_attr[ep->portid - 1].lid;
    ep_handle->qpn = ep->qp->qp_num;
    ep_handle->troce_masked = device->troce_masked;
    ep_handle->mtu = device->common_device.port_attr[ep->portid - 1].active_mtu;
    /* Always store GID info so IB peers with GRH routing can exchange it. */
    ep_handle->spn = device->common_device.gid_info[ep->portid - 1].local_gid.global.subnet_prefix;
    ep_handle->iid = device->common_device.gid_info[ep->portid - 1].local_gid.global.interface_id;

    return status;
}

int nvshmemt_ibrc_get_mem_handle(nvshmem_mem_handle_t *mem_handle, void *buf, size_t length,
                                 nvshmem_transport_t t, bool local_only) {
    int status = 0;
    struct nvshmem_transport *transport = (struct nvshmem_transport *)t;
    nvshmemt_ib_common_state_t ibrc_state = (nvshmemt_ib_common_state_t)transport->state;
    struct ibrc_device *device = ((struct ibrc_device *)ibrc_state->devices +
                                  ibrc_state->dev_ids[ibrc_state->selected_dev_id]);
    std::unique_ptr<ibrc_mem_handle_info_t> handle_info;
    struct nvshmemt_ib_common_mem_handle *handle;
    bool is_sysmem = false;
    const auto cache_granularity = 1ULL << t->log2_hgmem_granularity;
    auto *cached_ptr_end = static_cast<char *>(buf);

    if (ibrc_ops->max_reg_mr_length && length > ibrc_ops->max_reg_mr_length) {
        NVSHMEMI_ERROR_PRINT("IBRC provider %s cannot register a %zu-byte MR (limit %zu)\n",
                            nic_provider_to_string(ibrc_ops->provider), length,
                            ibrc_ops->max_reg_mr_length);
        return NVSHMEMX_ERROR_INVALID_VALUE;
    }

    /*
     * In cases where same physical memory has been mapped to multiple VAs (say VA1 and VA2)
     * e.g., user buffers mmapped into symmetric heap. Using VA2 for buffer registration
     * and gdrcopy.pin_buffer is unsupported in RM/nv-p2p (Ref nvbug 507809).
     * We need to use VA1 (first mapped address mapped) as a work around.
     * For an mmapped buffer, buf is VA2, we track the VA2->VA1 mapping during mmap call
     * alias_va_ptr will hold the VA1 address, if applicable
     */
    void *alias_va_ptr = NULL;
    if (transport->alias_va_map != NULL && transport->alias_va_map->count(buf)) {
        INFO(ibrc_state->log_level, "IBRC: alias va found for buf: %p, alias va: %p", buf,
             transport->alias_va_map->operator[](buf));
        alias_va_ptr = transport->alias_va_map->operator[](buf);
    }

    INFO(ibrc_state->log_level, "[%d] IBRC: device used %s, data_direct support: %d",
         transport->my_pe, device->common_device.dev->name, device->common_device.data_direct);
    {
        const struct ibrc_mem_registration_context context = {
            &ftable, ibrc_state->table, device->common_device.pd, local_only,
            ibrc_state->dmabuf_support, ibrc_state->options->IB_ENABLE_RELAXED_ORDERING,
            device->common_device.data_direct, alias_va_ptr, ibrc_state->log_level};
        status = ibrc_ops->reg_mem_handle(&context, buf, length,
            reinterpret_cast<struct nvshmemt_ib_common_mem_handle *>(mem_handle));
    }
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                          "Unable to register memory handle.");

    handle = (struct nvshmemt_ib_common_mem_handle *)mem_handle;

    if (!local_only) {
        handle_info = std::make_unique<ibrc_mem_handle_info_t>();

        handle_info->mr = handle->mr;
        handle_info->ptr = buf;
        handle_info->size = length;
    }

    /* For SYSMEM heap, the buffer is directly CPU-accessible without GDRCopy.
     * Set cpu_ptr so the send-based atomic path can use it, and skip GDRCopy
     * pin (which would fail on system memory). */
    if (!local_only && handle_info) {
        hggcPointerAttributes attrs;
        if (hggcPointerGetAttributes(&attrs, buf) == hggcSuccess &&
            attrs.type != hggcMemoryTypeDevice) {
            handle_info->cpu_ptr = buf;
            if (!use_cpu_atomics) {
                use_cpu_atomics = true;
                ibrc_state->ib_transport_ftable->progress_recv = progress_recv_wrapper;
            }
            is_sysmem = true;
        }
    }

#ifdef NVSHMEM_USE_GDRCOPY
    /* we track if the memory handle is EGM based so that GDRCOPY can be disabled*/
    is_egm = check_egm(buf, transport->egm_map);
    if (use_gdrcopy && !local_only && !is_egm && !is_sysmem) {
        void *gdr_buf = buf;

        // if applicable, alias_va_ptr (VA1) is only used for pin_buffer() and
        // computing the offset below off = gdr_buf - info.va
        // We use "buf" (VA2) everywhere else
        if (alias_va_ptr != NULL) {
            gdr_buf = alias_va_ptr;
        }

        auto &mapping = handle_info->gdrcopy;
        status = gdrcopy_ftable.pin_buffer(gdr_desc, reinterpret_cast<unsigned long>(gdr_buf),
                                           length, 0, 0, &mapping.mh);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "gdrcopy pin_buffer failed \n");
        mapping.pinned = true;

        status = gdrcopy_ftable.map(gdr_desc, mapping.mh, &mapping.cpu_ptr_base, length);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "gdrcopy map failed \n");
        mapping.mapped = true;

        gdr_info_t info;
        status = gdrcopy_ftable.get_info(gdr_desc, mapping.mh, &info);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "gdrcopy get_info failed \n");

        // remember that mappings start on a 64KB boundary, so let's
        // calculate the offset from the head of the mapping to the
        // beginning of the buffer
        const auto off = reinterpret_cast<uintptr_t>(gdr_buf) - info.va;
        handle_info->cpu_ptr =
            reinterpret_cast<void *>(reinterpret_cast<uintptr_t>(mapping.cpu_ptr_base) + off);
    }
#endif

    /* The memory handle cache is only used with GDRCopy.
     * Local memory is never used with GDRCopy so it doesn't need
     * to go into the cache.
     * This optimization allows us to greatly simplify the lookup of
     * mem handle info when using the dynamic heap.
     */
    if (!local_only) {
        // get_mem_handle is called on chunk size upto 2GB (MAX_HANDLE_LEN) but
        // is tracked at hgmem granularity (typically 512 MB), so if buffer size
        // is > 512 MB, we need to split them to ensure entries beyond first 512 MB
        // are added to cache.
        auto *curr_ptr = static_cast<char *>(buf);
        do {
            if (!ibrc_state->cache) {
                status = nvshmemt_mem_handle_cache_init(t, &ibrc_state->cache);
                NVSHMEMI_NZ_ERROR_JMP(status, status, out,
                                      "Unable to initialize mem handle cache in IB transport.");
            }
            status =
                nvshmemt_mem_handle_cache_add(t, ibrc_state->cache, curr_ptr, handle_info.get());
            NVSHMEMI_NZ_ERROR_JMP(status, status, out,
                                  "Unable to cache mem handle in IB transport.");
            cached_ptr_end = curr_ptr + cache_granularity;
            curr_ptr += cache_granularity;
        } while (curr_ptr < static_cast<char *>(buf) + length);
    }

    if (!dummy_local_mem) {
        dummy_local_mem = (ibrc_mem_handle_info_t *)malloc(sizeof(ibrc_mem_handle_info_t));
        NVSHMEMI_NULL_ERROR_JMP(dummy_local_mem, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                                "dummy_local_mem allocation failed\n");

        nvshmemi_ib_malloc(&dummy_local_mem->ptr, sizeof(uint64_t), ibrc_state->log_level);
        NVSHMEMI_NULL_ERROR_JMP(dummy_local_mem->ptr, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                                "dummy_mem allocation failed\n");

        int access_flags = IBV_ACCESS_LOCAL_WRITE | IBV_ACCESS_REMOTE_WRITE | IBV_ACCESS_REMOTE_READ;
        if (ibrc_ops->has_remote_atomic) access_flags |= IBV_ACCESS_REMOTE_ATOMIC;
        dummy_local_mem->mr = ftable.reg_mr(
            device->common_device.pd, dummy_local_mem->ptr, sizeof(uint64_t), access_flags);
        NVSHMEMI_NULL_ERROR_JMP(dummy_local_mem->mr, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                                "mem registration failed \n");
    }
out:
    if (status) {
#ifdef NVSHMEM_USE_GDRCOPY
        if (handle_info) {
            (void)nvshmemt_ibrc_release_gdrcopy_mapping(*handle_info);
        }
#endif
        if (handle_info) {
            if (!local_only && ibrc_state->cache != nullptr) {
                for (auto *cached_ptr = static_cast<char *>(buf); cached_ptr < cached_ptr_end;
                     cached_ptr += cache_granularity) {
                    nvshmemt_mem_handle_cache_remove(t, ibrc_state->cache, cached_ptr);
                }
            }
        }
        nvshmemt_ib_common_release_mem_handle(&ftable, mem_handle, ibrc_state->log_level);
    } else if (handle_info) {
        (void)handle_info.release();
    }
    return status;
}

int nvshmemt_ibrc_release_mem_handle(nvshmem_mem_handle_t *mem_handle, nvshmem_transport_t t) {
    struct nvshmemt_ib_common_mem_handle *handle;
    struct ibrc_mem_handle_info *handle_info = nullptr;
    nvshmemt_ib_common_state_t state;
    void *addr;
    int status = 0;
    std::unique_ptr<ibrc_mem_handle_info_t> handle_info_owner;

    state = (nvshmemt_ib_common_state_t)t->state;
    handle = (struct nvshmemt_ib_common_mem_handle *)mem_handle;
    addr = handle->buf;

    if (!handle->local_only) {
        handle_info =
            (ibrc_mem_handle_info_t *)nvshmemt_mem_handle_cache_get(t, state->cache, addr);
    }

    status = nvshmemt_ib_common_release_mem_handle(&ftable, mem_handle, state->log_level);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "Unable to dereg memory.\n");
    if (handle_info) {
        handle_info->mr = nullptr;
    }

    if (handle_info) {
#ifdef NVSHMEM_USE_GDRCOPY
        /* we track if the memory handle is EGM based so that GDRCOPY can be disabled*/
        is_egm = check_egm(addr, t->egm_map);

        if (use_gdrcopy && !is_egm) {
            status = nvshmemt_ibrc_release_gdrcopy_mapping(*handle_info);
            NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                  "gdrcopy cleanup failed\n");
        }
#endif

        if (state->cache != nullptr) {
            auto *curr_ptr = static_cast<char *>(addr);
            const auto cache_granularity = 1ULL << t->log2_hgmem_granularity;
            const auto *end = static_cast<char *>(addr) + handle_info->size;
            do {
                nvshmemt_mem_handle_cache_remove(t, state->cache, curr_ptr);
                curr_ptr += cache_granularity;
            } while (curr_ptr < end);
        }

        handle_info_owner.reset(handle_info);
    }
out:
    return status;
}

static int destroy_cqs(struct ibrc_device *device, int devid) {
    int first_error = 0;
    /* A receive CQ may alias any send CQ; destroy shared CQs only once. */
    bool recv_cq_shared = false;
    for (struct ibrc_send_cq *entry = device->send_cqs; entry; entry = entry->next) {
        if (entry->cq == device->recv_cq) {
            recv_cq_shared = true;
            break;
        }
    }
    if (device->recv_cq && !recv_cq_shared) {
        first_error = ftable.destroy_cq(device->recv_cq);
        if (first_error)
            NVSHMEMI_WARN_PRINT("IBRC: device %d failed to destroy receive CQ %p: %d\n",
                                devid, (void *)device->recv_cq, first_error);
    }
    device->recv_cq = nullptr;
    while (device->send_cqs) {
        struct ibrc_send_cq *entry = device->send_cqs;
        device->send_cqs = entry->next;
        int status = ftable.destroy_cq(entry->cq);
        if (status)
            NVSHMEMI_WARN_PRINT("IBRC: device %d failed to destroy send CQ %p: %d\n",
                                devid, (void *)entry->cq, status);
        if (status && !first_error) first_error = status;
        free(entry);
    }
    device->send_cq_tail = nullptr;
    return first_error;
}

static int destroy_device_resources(struct ibrc_device *device, int devid) {
    int first_error = 0;
    auto record_error = [&](int status, const char *resource, void *ptr) {
        if (!status) return;
        NVSHMEMI_WARN_PRINT("IBRC: device %d failed to release %s %p: %d\n",
                            devid, resource, ptr, status);
        if (!first_error) first_error = status;
    };
    if (device->bpool_mr) {
        record_error(ftable.dereg_mr(device->bpool_mr), "receive pool MR", device->bpool_mr);
        device->bpool_mr = nullptr;
    }
    if (device->srq) {
        record_error(ftable.destroy_srq(device->srq), "SRQ", device->srq);
        device->srq = nullptr;
    }
    int status = destroy_cqs(device, devid);
    if (status && !first_error) first_error = status;
    if (device->common_device.pd) {
        record_error(ftable.dealloc_pd(device->common_device.pd), "PD", device->common_device.pd);
        device->common_device.pd = nullptr;
    }
    if (device->common_device.context) {
        record_error(ftable.close_device(device->common_device.context), "context",
                      device->common_device.context);
        device->common_device.context = nullptr;
    }
    return first_error;
}

static int destroy_devices(nvshmemt_ib_common_state_t state) {
    int status = 0;
    for (int i = 0; i < state->n_dev_ids; i++) {
        int dev_id = state->dev_ids[i];
        int device_status =
            destroy_device_resources(&((struct ibrc_device *)state->devices)[dev_id], dev_id);
        if (device_status) status = NVSHMEMX_ERROR_INTERNAL;
    }
    return status;
}

int nvshmemt_ibrc_finalize(nvshmem_transport_t transport) {
    int status = 0;
    int cleanup_status = 0;
    size_t mem_handle_cache_size;
    nvshmemt_ib_common_state_t state;
    struct ibrc_mem_handle_info *handle_info, *previous_handle_info = nullptr;
    std::unique_ptr<ibrc_mem_handle_info_t> handle_info_owner;

    state = (nvshmemt_ib_common_state_t)transport->state;
    assert(state != nullptr);
    mem_handle_cache_size = nvshmemt_mem_handle_cache_get_size(state->cache);

    if (transport->device_pci_paths) {
        for (int i = 0; i < transport->n_devices; i++) {
            free(transport->device_pci_paths[i]);
        }
        free(transport->device_pci_paths);
    }
    if (state->ep) {
        for (int i = 0; i < state->ep_count; i++) {
            status = ftable.destroy_qp(((struct ibrc_ep *)state->ep[i])->qp);
            NVSHMEMT_ERRNO_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                        "ibv_destroy_qp failed \n");
        }
        free(state->ep);
    }

    if (state->cst_ep) {
        status = ftable.destroy_qp(((struct ibrc_ep *)state->cst_ep)->qp);
        NVSHMEMT_ERRNO_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                    "ibv_destroy_qp failed \n");
        free(state->cst_ep);
        state->cst_ep = NULL;
    }

    for (size_t i = 0; i < mem_handle_cache_size; i++) {
        handle_info =
            (struct ibrc_mem_handle_info *)nvshmemt_mem_handle_cache_get_by_idx(state->cache, i);
        if (handle_info && handle_info != previous_handle_info) {
#ifdef NVSHMEM_USE_GDRCOPY
            /* we track if the memory handle is EGM based so that GDRCOPY can be disabled*/
            is_egm = check_egm(handle_info->ptr, transport->egm_map);
            if (use_gdrcopy && !is_egm) {
                status = nvshmemt_ibrc_release_gdrcopy_mapping(*handle_info);
                NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                      "gdrcopy cleanup failed\n");
            }
#endif
            if (handle_info->mr) {
                status = ftable.dereg_mr(handle_info->mr);
                NVSHMEMT_ERRNO_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                            "ibv_dereg_mr failed \n");
                handle_info->mr = nullptr;
            }
            handle_info_owner.reset(handle_info);
        }
        previous_handle_info = handle_info;
    }

    nvshmemt_mem_handle_cache_fini(state->cache);

#ifdef NVSHMEM_USE_GDRCOPY
    if (use_gdrcopy) {
        nvshmemt_gdrcopy_ftable_fini(&gdrcopy_ftable, &gdr_desc, &gdrcopy_handle);
    }
#endif

    // clear qp map
    qp_map.clear();

    if (dummy_local_mem) {
        status = ftable.dereg_mr(dummy_local_mem->mr);
        NVSHMEMT_ERRNO_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "ibv_dereg_mr failed \n");
        free(dummy_local_mem);
        dummy_local_mem = NULL;
    }

    if (bpool != NULL) {
        while (!bpool_free.empty()) bpool_free.pop_back();

        free(bpool);
    }
    bqueue_toprocess.clear();

    status = pthread_mutex_destroy(&ibrc_mutex_send_progress);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "pthread_mutex_destroy failed\n");

    status = pthread_mutex_destroy(&ibrc_mutex_recv_progress);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "pthread_mutex_destroy failed\n");

#ifdef NVSHMEM_USE_GDRCOPY
    atomics_received = 0;
    atomics_processed = 0;
    atomics_issued = 0;
    atomics_completed = 0;
    atomics_acked = 0;
#endif
    connected_qp_count = 0;

    if (state->devices) {
        cleanup_status = destroy_devices(state);
        free(state->devices);
    }
    if (state->dev_ids) {
        free(state->dev_ids);
    }
    if (state->port_ids) {
        free(state->port_ids);
    }
    if (state->options) {
        free(state->options);
    }
    free(state);

    nvshmemt_ibv_ftable_fini(&ibv_handle);

    if (ibrc_ops && ibrc_ops->ftable_fini) ibrc_ops->ftable_fini();

    status = cleanup_status;
out:
    return status;
}

int poll_recv(nvshmemt_ib_common_state_t ibrc_state);

template <typename T>
int perform_gdrcopy_amo(struct ibrc_ep *ep, struct ibrc_atomic_op *op, void *ptr) {
    int status = 0;

    T old_value, new_value = {};
    // FIXME: gdrcopy causing duplicate copies for small transfers, using direct LD/ST until this
    // resolved
    // status = gdrcopy_ftable.copy_from_mapping(mh, &old_value, ptr, sizeof(T));
    // NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "gdr copy from mapping
    // failed\n");
    // assert size is 64-bit or smaller, issued as single tansaction
    static_assert(sizeof(T) <= 8, "static_assert(sizeof(T) >= 8) failed");
    old_value = *((volatile T *)ptr);

    bool is_float = (op->op & NVSHMEMI_AMO_FLOAT_BIT) != 0;
    nvshmemi_amo_t amo_op = (nvshmemi_amo_t)(op->op & ~NVSHMEMI_AMO_FLOAT_BIT);

    switch (amo_op) {
        case NVSHMEMI_AMO_SIGNAL:
        case NVSHMEMI_AMO_SIGNAL_SET:
        case NVSHMEMI_AMO_SET:
        case NVSHMEMI_AMO_SWAP: {
            /* The static_cast is used to truncate the uint64_t value of swap_add back to its
             * original length */
            new_value = static_cast<T>(op->swap_add);
            break;
        }
        case NVSHMEMI_AMO_ADD:
        case NVSHMEMI_AMO_SIGNAL_ADD:
        case NVSHMEMI_AMO_FETCH_ADD: {
            if (is_float) {
                new_value = nvshmemt_float_atomic_add<T>(old_value, op->swap_add);
            } else {
                new_value = old_value + static_cast<T>(op->swap_add);
            }
            break;
        }
        case NVSHMEMI_AMO_OR:
        case NVSHMEMI_AMO_FETCH_OR: {
            new_value = old_value | static_cast<T>(op->swap_add);
            break;
        }
        case NVSHMEMI_AMO_AND:
        case NVSHMEMI_AMO_FETCH_AND: {
            new_value = old_value & static_cast<T>(op->swap_add);
            break;
        }
        case NVSHMEMI_AMO_XOR:
        case NVSHMEMI_AMO_FETCH_XOR: {
            new_value = old_value ^ static_cast<T>(op->swap_add);
            break;
        }
        case NVSHMEMI_AMO_COMPARE_SWAP: {
            new_value = (old_value == static_cast<T>(op->compare)) ? static_cast<T>(op->swap_add)
                                                                   : old_value;
            break;
        }
        case NVSHMEMI_AMO_FETCH: {
            new_value = old_value;
            break;
        }
        default: {
            NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                               "RMA/AMO verb %d not implemented\n", op->op);
        }
    }

    // FIXME: gdrcopy causing duplicate copies for small transfers, using direct LD/ST until this
    // resolved status = gdrcopy_ftable.copy_to_mapping(mh, ptr, (void *)&new_value, sizeof(T));
    // NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "gdr copy to mapping failed\n");
    *((volatile T *)ptr) = new_value;
    STORE_BARRIER();
    {
        nvshmem_transport_t t = (nvshmem_transport_t)ep->common_ep.transport;
        nvshmemt_ib_common_state_t ibrc_state = (nvshmemt_ib_common_state_t)t->state;
        struct ibv_send_wr *sr, **bad_sr;
        struct ibv_sge *sge;
        int op_id;
        nvshmemi_amo_t ack;
        g_elem_t ret;

        // wait for one send request to become avaialble on the ep
        assert(get_ibrc_qp_depth(ibrc_state) >= 1);
        uint32_t outstanding_count = (get_ibrc_qp_depth(ibrc_state) - 1);
        while ((ep->common_ep.head_op_id - ep->common_ep.tail_op_id) > outstanding_count) {
            status = progress_send(ibrc_state);
            NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                  "progress_send failed, outstanding_count: %d\n",
                                  outstanding_count);

            // already in processing a recv request
            // only poll recv cq
            status = poll_recv(ibrc_state);
            NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                  "poll_recv failed, outstanding_count: %d\n", outstanding_count);
        }

        op_id = ep->common_ep.head_op_id &
                IBRC_REQUEST_QUEUE_MASK(ibrc_state);  // ep->common_ep.head_op_id % ibrc_qp_depth
        ep->common_ep.head_op_id = ep->common_ep.head_op_id + 1;

        sr = &(ep->req + op_id)->sr;
        bad_sr = &(ep->req + op_id)->bad_sr;
        sge = &(ep->req + op_id)->sge;

        memset(sr, 0, sizeof(ibv_send_wr));
        if (amo_op > NVSHMEMI_AMO_END_OF_NONFETCH) {
            ret.data = ret.flag = 0;
            ret.data = old_value;
            ret.flag = op->retflag;

            sr->next = NULL;
            sr->opcode = IBV_WR_RDMA_WRITE_WITH_IMM;
            sr->send_flags = IBV_SEND_SIGNALED | IBV_SEND_INLINE;
            sr->wr_id = NVSHMEMI_AMO_END_OF_NONFETCH;
            sr->num_sge = 1;
            sr->sg_list = sge;

            sr->imm_data = (uint32_t)NVSHMEMI_AMO_ACK;
            sr->wr.rdma.remote_addr = (uint64_t)op->retaddr;
            sr->wr.rdma.rkey = op->retrkey;
            sge->length = sizeof(g_elem_t);
            sge->addr = (uintptr_t)&ret;
            sge->lkey = 0;
        } else {
            ack = NVSHMEMI_AMO_ACK;

            sr->next = NULL;
            sr->opcode = IBV_WR_SEND;
            sr->send_flags = IBV_SEND_SIGNALED | IBV_SEND_INLINE;
            sr->wr_id = NVSHMEMI_AMO_ACK;
            sr->num_sge = 1;
            sr->sg_list = sge;

            // dummy send
            sge->length = sizeof(nvshmemi_amo_t);
            sge->addr = (uintptr_t)&ack;
            sge->lkey = 0;
        }

        status = ibv_post_send(ep->qp, sr, bad_sr);
        NVSHMEMT_ERRNO_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                    "ibv_post_send failed \n");
    }

out:
    return status;
}

int poll_recv(nvshmemt_ib_common_state_t ibrc_state) {
    int status = 0;
    int n_devs = ibrc_state->n_dev_ids;

    // poll all CQs available
    for (int i = 0; i < n_devs; i++) {
        struct ibv_wc wc;
        int devid = ibrc_state->dev_ids[i];
        struct ibrc_device *device = ((struct ibrc_device *)ibrc_state->devices + devid);

        if (!device->recv_cq) continue;

        int ne = ibv_poll_cq(device->recv_cq, 1, &wc);
        if (ne < 0) {
            status = ne;
            NVSHMEMT_ERRNO_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                        "ibv_poll_cq failed \n");
        } else if (ne) {
            assert(ne == 1);
            ibrc_buf_t *buf = (ibrc_buf_t *)wc.wr_id;
            --*buf->posted_count;
            if (unlikely(wc.status != IBV_WC_SUCCESS)) {
                bpool_free.push_back(buf);
                NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                   "IBRC receive completion status: %d (%s), "
                                   "qpn=%u vendor_err=0x%x wr_id=0x%llx",
                                   wc.status, ibrc_wc_status_string(wc.status), wc.qp_num,
                                   wc.vendor_err, static_cast<unsigned long long>(wc.wr_id));
            }
            unsigned int qp_num = wc.qp_num;
            struct ibrc_ep *ep = (struct ibrc_ep *)qp_map.find(qp_num)->second;
            if (wc.wc_flags & IBV_WC_WITH_IMM) {
                ep->ep_atomics_acked++;
                atomics_acked = atomics_acked + 1;
                TRACE(ibrc_state->log_level, "[%d] atomic acked : %lu \n", getpid(), atomics_acked);
                bpool_free.push_back((void *)buf);
            } else {
                struct ibrc_atomic_op *op = (struct ibrc_atomic_op *)buf->buf;
                if (op->op == NVSHMEMI_AMO_ACK) {
                    ep->ep_atomics_acked++;
                    atomics_acked = atomics_acked + 1;
                    TRACE(ibrc_state->log_level, "[%d] atomic acked : %lu \n", getpid(),
                          atomics_acked);
                    bpool_free.push_back((void *)buf);
                } else {
                    buf->qp_num = wc.qp_num;
                    atomics_received = atomics_received + 1;
                    TRACE(ibrc_state->log_level, "[%d] atomic received, enqueued : %lu \n",
                          getpid(), atomics_received);
                    bqueue_toprocess.push_back((void *)buf);
                }
            }

            if (ibrc_use_rq) {
                status = refill_rq(device, ep);
                NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "refill_sq failed \n");
            }
        }
        if (!ibrc_use_rq) {
            status = refill_srq(device, ibrc_state);
            NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "refill_srq failed \n");
        }
    }

out:
    return status;
}

int process_recv(nvshmem_transport_t t, nvshmemt_ib_common_state_t ibrc_state) {
    int status = 0;

    if (!bqueue_toprocess.empty()) {
        ibrc_buf_t *buf = (ibrc_buf_t *)bqueue_toprocess.front();
        struct ibrc_ep *ep = (struct ibrc_ep *)qp_map.find((unsigned int)buf->qp_num)->second;
        struct ibrc_atomic_op *op = (struct ibrc_atomic_op *)buf->buf;
        ibrc_mem_handle_info_t *mem_handle_info = get_mem_handle_info(t, (void *)op->addr);
        void *ptr = (void *)((uintptr_t)mem_handle_info->cpu_ptr +
                             ((uintptr_t)op->addr - (uintptr_t)mem_handle_info->ptr));

        switch (op->elembytes) {
            case 2:
                status = perform_gdrcopy_amo<uint16_t>(ep, op, ptr);
                break;
            case 4:
                status = perform_gdrcopy_amo<uint32_t>(ep, op, ptr);
                break;
            case 8:
                status = perform_gdrcopy_amo<uint64_t>(ep, op, ptr);
                break;
            default:
                NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                   "invalid element size encountered %u\n", op->elembytes);
        }
        bqueue_toprocess.pop_front();
        bpool_free.push_back((void *)buf);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "perform_gdrcopy_amo failed");
        atomics_processed = atomics_processed + 1;
        TRACE(ibrc_state->log_level, "[%d] atomic dequeued and processed : %lu \n", getpid(),
              atomics_processed);
    }

out:
    return status;
}

int progress_recv(nvshmem_transport_t t, nvshmemt_ib_common_state_t ibrc_state,
                  nvshmemt_ib_wait_predicate_t wait_predicate) {
    int status = 0;
    uint32_t outstanding_atomics;

    pthread_mutex_lock(&ibrc_mutex_recv_progress);
    if (wait_predicate == NVSHMEMT_IB_COMMON_WAIT_ALL) {
        outstanding_atomics = 0;
    } else if (wait_predicate == NVSHMEMT_IB_COMMON_WAIT_TWO ||
               wait_predicate == NVSHMEMT_IB_COMMON_WAIT_ANY) {
        outstanding_atomics = (ibrc_state->srq_depth / (connected_qp_count + 1));
    } else {
        outstanding_atomics = atomics_issued - atomics_acked;
    }

    do {
        status = poll_recv(ibrc_state);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "poll recv failed \n");

        status = process_recv(t, ibrc_state);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "process recv failed \n");

    } while ((atomics_issued - atomics_acked) > outstanding_atomics);

out:
    pthread_mutex_unlock(&ibrc_mutex_recv_progress);
    return status;
}

int progress_send(nvshmemt_ib_common_state_t ibrc_state) {
    int status = 0;
    int n_devs = ibrc_state->n_dev_ids;

    pthread_mutex_lock(&ibrc_mutex_send_progress);

    for (int i = 0; i < n_devs; i++) {
        struct ibv_wc wc;
        int devid = ibrc_state->dev_ids[i];
        struct ibrc_device *device = ((struct ibrc_device *)ibrc_state->devices + devid);

        for (struct ibrc_send_cq *entry = device->send_cqs; entry; entry = entry->next) {
            int ne = ibv_poll_cq(entry->cq, 1, &wc);
            if (ne < 0) {
                status = ne;
                NVSHMEMT_ERRNO_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                            "ibv_poll_cq failed \n");
            } else if (ne) {
                if (wc.status) {
                    status = wc.status;
                    NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                       "ibv_poll_cq failed, completion status: %d (%s), "
                                       "qpn=%u vendor_err=0x%x wr_id=0x%llx\n",
                                       wc.status, ibrc_wc_status_string(wc.status), wc.qp_num,
                                       wc.vendor_err, static_cast<unsigned long long>(wc.wr_id));
                }

                assert(ne == 1);
                if (wc.wr_id == NVSHMEMI_OP_AMO) {
                    atomics_completed++;
                    TRACE(ibrc_state->log_level, "[%d] atomic completed : %lu \n", getpid(),
                          atomics_completed);
                }

                struct ibrc_ep *ep = (struct ibrc_ep *)qp_map.find((unsigned int)wc.qp_num)->second;
                ep->common_ep.tail_op_id += ne;
            }
        }
    }

out:
    pthread_mutex_unlock(&ibrc_mutex_send_progress);
    return status;
}

int nvshmemt_ibrc_progress(nvshmem_transport_t t) {
    int status = 0;
    nvshmemt_ib_common_state_t ibrc_state = (nvshmemt_ib_common_state_t)t->state;

    status = progress_send(ibrc_state);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "progress_send failed, \n");

    if (use_gdrcopy || use_cpu_atomics) {
        status = progress_recv(t, ibrc_state, NVSHMEMT_IB_COMMON_WAIT_NONE);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "progress_recv failed, \n");
    }

out:
    return status;
}

/* Legacy/default requests follow the provider's first-proxy policy. Explicit
 * dynamic QP handles retain rebase's selected QP and flattened layout. */
static int ibrc_resolve_qp_index(nvshmemt_ib_common_state_t state, int qp_index) {
    if (ibrc_ops->force_first_proxy_ep && state->options->IBRC_USE_FIRST_PROXY_EP &&
        (qp_index == NVSHMEMX_QP_DEFAULT || qp_index == NVSHMEMX_QP_HOST ||
         NVSHMEMI_QP_IS_PROXY_EP(qp_index)))
        return NVSHMEMI_QP_PROXY_EP_ENCODE(0);
    return qp_index;
}

int nvshmemt_ibrc_rma(struct nvshmem_transport *tcurr, int pe, rma_verb_t verb,
                      rma_memdesc_t *remote, rma_memdesc_t *local, rma_bytesdesc_t bytesdesc,
                      int qp_index) {
    int status = 0;
    nvshmemt_ib_common_state_t ibrc_state = (nvshmemt_ib_common_state_t)tcurr->state;
    struct ibv_send_wr *sr, **bad_sr;
    struct ibrc_ep *ep;
    struct ibv_sge *sge;
    int op_id;

    int effective_qp_index = ibrc_resolve_qp_index(ibrc_state, qp_index);
    ep = (struct ibrc_ep *)nvshmemt_ib_common_get_ep_from_qp_index(tcurr,
                                                                    effective_qp_index, pe);
    if (unlikely(ep == nullptr)) {
        NVSHMEMI_ERROR_PRINT("Invalid QP index %d for PE %d\n", qp_index, pe);
        return NVSHMEMX_ERROR_INVALID_VALUE;
    }

    status = nvshmemt_ib_common_check_poll_avail(tcurr, ep, NVSHMEMT_IB_COMMON_WAIT_ANY);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "check_poll failed \n");

    op_id = ep->common_ep.head_op_id &
            IBRC_REQUEST_QUEUE_MASK(ibrc_state);  // ep->common_ep.head_op_id % ibrc_qp_depth

    sr = &(ep->req + op_id)->sr;
    bad_sr = &(ep->req + op_id)->bad_sr;
    sge = &(ep->req + op_id)->sge;

    memset(sr, 0, sizeof(ibv_send_wr));

    sr->next = NULL;
    sr->send_flags = IBV_SEND_SIGNALED;
    sr->wr_id = NVSHMEMI_OP_PUT;
    sr->num_sge = 1;
    sr->sg_list = sge;

    sr->wr.rdma.remote_addr = (uint64_t)remote->ptr;
    assert(remote->handle);
    sr->wr.rdma.rkey = ((struct nvshmemt_ib_common_mem_handle *)remote->handle)->rkey;
    sge->length = bytesdesc.nelems * bytesdesc.elembytes;
    sge->addr = (uintptr_t)local->ptr;
    /* local->handle is unset for p operations since they are sent by value. */
    if (likely(local->handle != NULL)) {
        sge->lkey = ((struct nvshmemt_ib_common_mem_handle *)local->handle)->lkey;
    }
    if (verb.desc == NVSHMEMI_OP_P) {
        sr->opcode = IBV_WR_RDMA_WRITE;
        sr->send_flags |= IBV_SEND_INLINE;
        sr->send_flags |= ibrc_ops->send_flags_for_hint(verb.ep_hint);
        TRACE(ibrc_state->log_level, "[PUT] remote_addr %p addr %p rkey %d lkey %d length %x",
              (void *)sr->wr.rdma.remote_addr, (void *)sge->addr, sr->wr.rdma.rkey, sge->lkey,
              sge->length);
    } else if (verb.desc == NVSHMEMI_OP_GET || verb.desc == NVSHMEMI_OP_G) {
        sr->opcode = IBV_WR_RDMA_READ;
        TRACE(ibrc_state->log_level, "[GET] remote_addr %p addr %p rkey %d lkey %d length %x",
              (void *)sr->wr.rdma.remote_addr, (void *)sge->addr, sr->wr.rdma.rkey, sge->lkey,
              sge->length);
    } else if (verb.desc == NVSHMEMI_OP_PUT) {
        sr->opcode = IBV_WR_RDMA_WRITE;
        sr->send_flags |= ibrc_ops->send_flags_for_hint(verb.ep_hint);
        TRACE(ibrc_state->log_level, "[PUT] remote_addr %p addr %p rkey %d lkey %d length %x",
              (void *)sr->wr.rdma.remote_addr, (void *)sge->addr, sr->wr.rdma.rkey, sge->lkey,
              sge->length);
    } else {
        NVSHMEMI_ERROR_PRINT("RMA/AMO verb not implemented\n");
        exit(-1);
    }

    TRACE(ibrc_state->log_level, "[%d] ibrc post_send dest handle %p rkey %x src handle %p lkey %x",
          getpid(), remote->handle, sr->wr.rdma.rkey, local->handle, sge->lkey);
    status = ibv_post_send(ep->qp, sr, bad_sr);
    NVSHMEMT_ERRNO_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "ibv_post_send failed \n");

    ep->common_ep.head_op_id = ep->common_ep.head_op_id + 1;

    if (unlikely(!verb.is_nbi && verb.desc != NVSHMEMI_OP_P)) {
        nvshmemt_ib_common_check_poll_avail(tcurr, ep, NVSHMEMT_IB_COMMON_WAIT_ALL /*1*/);
        NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "check_poll failed \n");
    }
    // end of post send sr thourgh ep qp

out:
    return status;
}

int nvshmemt_ibrc_amo(struct nvshmem_transport *tcurr, int pe, void * /*curetptr*/, amo_verb_t verb,
                      amo_memdesc_t *remote, amo_bytesdesc_t bytesdesc, int qp_index) {
    int status = 0;
    nvshmemt_ib_common_state_t ibrc_state = (nvshmemt_ib_common_state_t)tcurr->state;
    struct ibrc_ep *ep;
    struct ibv_send_wr *sr, **bad_sr;
    struct ibv_sge *sge;
    int op_id;
    struct ibrc_atomic_op op;
    ibrc_troce_wr ext;

    int effective_qp_index = ibrc_resolve_qp_index(ibrc_state, qp_index);
    ep = (struct ibrc_ep *)nvshmemt_ib_common_get_ep_from_qp_index(tcurr,
                                                                    effective_qp_index, pe);
    if (unlikely(ep == nullptr)) {
        NVSHMEMI_ERROR_PRINT("Invalid QP index %d for PE %d\n", qp_index, pe);
        return NVSHMEMX_ERROR_INVALID_VALUE;
    }

    status = nvshmemt_ib_common_check_poll_avail(tcurr, ep, NVSHMEMT_IB_COMMON_WAIT_ANY);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "check_poll failed \n");

    op_id = ep->common_ep.head_op_id &
            IBRC_REQUEST_QUEUE_MASK(ibrc_state);  // ep->common_ep.head_op_id % ibrc_qp_depth
    sr = &(ep->req + op_id)->sr;
    bad_sr = &(ep->req + op_id)->bad_sr;
    sge = &(ep->req + op_id)->sge;

    memset(sr, 0, sizeof(ibv_send_wr));
    memset(sge, 0, sizeof(ibv_sge));

    sr->num_sge = 1;
    sr->sg_list = sge;
    sr->wr_id = NVSHMEMI_OP_AMO;
    sr->next = NULL;

    if (use_ib_native_atomics) {
        if (verb.desc == NVSHMEMI_AMO_SIGNAL_ADD) {
            if (bytesdesc.elembytes == 8) {
                sr->opcode = IBV_WR_ATOMIC_FETCH_AND_ADD;
                sr->send_flags = IBV_SEND_SIGNALED;

                sr->wr.atomic.remote_addr = (uint64_t)remote->remote_memdesc.ptr;
                assert(remote->remote_memdesc.handle);
                sr->wr.atomic.rkey =
                    ((struct nvshmemt_ib_common_mem_handle *)remote->remote_memdesc.handle)->rkey;
                sr->wr.atomic.compare_add = remote->val;

                sge->length = bytesdesc.elembytes;
                sge->addr = (uintptr_t)dummy_local_mem->ptr;
                sge->lkey = dummy_local_mem->mr->lkey;
                goto post_op;
            }
        }
    }

    /* we track if the memory handle is EGM based so that GDRCOPY can be disabled*/
    is_egm = check_egm(remote->remote_memdesc.ptr, tcurr->egm_map);
    if (is_egm) {
        INFO(ibrc_state->log_level, "IBRC: buf: %p is egm, not using gdrcopy for atomics\n",
             remote->remote_memdesc.ptr);
    }
    // if gdrcopy or cpu-accessible memory is available, use send-based atomics
    // to guarantee atomicity across different ops
    if ((use_gdrcopy || use_cpu_atomics) && !is_egm && !tcurr->atomics_complete_on_quiet) {
        ibrc_mem_handle_info_t *mem_handle_info;

        // assuming GDRCopy availability is uniform on all nodes
        op.op = (nvshmemi_amo_t)(verb.desc | (verb.is_float ? NVSHMEMI_AMO_FLOAT_BIT : 0));
        op.addr = remote->remote_memdesc.ptr;
        op.retaddr = remote->retptr;
        op.retflag = remote->retflag;
        op.compare = remote->cmp;
        op.swap_add = remote->val;
        op.elembytes = bytesdesc.elembytes;

        // send rkey info
        if (verb.desc > NVSHMEMI_AMO_END_OF_NONFETCH) {
            mem_handle_info = get_mem_handle_info(tcurr, remote->retptr);
            op.retrkey = mem_handle_info->mr->rkey;
        }

        sr->opcode = IBV_WR_SEND;
        sr->send_flags = IBV_SEND_SIGNALED | IBV_SEND_INLINE;
        sge->length = sizeof(struct ibrc_atomic_op);
        assert(sge->length <= IBRC_BUF_SIZE);
        sge->addr = (uintptr_t)&op;
        sge->lkey = 0;

        ep->ep_atomics_issued++;
        atomics_issued = atomics_issued + 1;
        TRACE(ibrc_state->log_level, "[%d] atomic issued : %lu \n", getpid(), atomics_issued);
        goto post_op;
    }

    // Only the native path completes a fetch through the proxy quiet/CST
    // protocol. Keep put-with-signal and software atomics on their own paths.
    if (ibrc_ops->provider == NIC_PROVIDER_TROCE && tcurr->atomics_complete_on_quiet &&
        verb.desc != NVSHMEMI_AMO_SIGNAL && verb.desc != NVSHMEMI_AMO_SIGNAL_SET &&
        verb.desc != NVSHMEMI_AMO_SIGNAL_ADD) {
        troce_masked_atomic a;
        const auto size = bytesdesc.elembytes;
        const auto addr = (uintptr_t)remote->remote_memdesc.ptr;
        const bool fetch = verb.desc > NVSHMEMI_AMO_END_OF_NONFETCH;
        if (!troce_amo_aligned(addr, size) || !remote->remote_memdesc.handle ||
            (fetch && (!remote->retptr || !remote->ret_handle || (uintptr_t)remote->retptr % size)) ||
            !troce_masked_operands(a, verb.desc, size, verb.is_float, remote->val, remote->cmp))
            return NVSHMEMX_ERROR_INVALID_VALUE;
        ext = {};
        ext.wr = *sr;
        sr = &ext.wr;
        sr->send_flags = IBV_SEND_SIGNALED;
        sr->wr.rdma.remote_addr = addr;
        sr->wr.rdma.rkey = ((nvshmemt_ib_common_mem_handle *)remote->remote_memdesc.handle)->rkey;
        sge->length = size;
        sge->addr = (uintptr_t)(fetch ? remote->retptr : dummy_local_mem->ptr);
        sge->lkey = fetch ? ((nvshmemt_ib_common_mem_handle *)remote->ret_handle)->lkey
                          : dummy_local_mem->mr->lkey;
        ibrc_troce_encode(ext, a, size);
        TRACE(ibrc_state->log_level, "TROCE masked %s bytes=%d fetch=%d qp=%u pe=%d",
              a.cs ? "CS" : "FA", size, fetch, ep->qp->qp_num, pe);
        goto post_op;
    }

    if (use_ib_native_atomics) {
        /* INC has no dedicated verb: issue it as a fetch-and-add of 1. SNIC only
           exposes FA/CS, so INC has to be lowered here rather than in the proxy. */
        if (verb.desc == NVSHMEMI_AMO_ADD || verb.desc == NVSHMEMI_AMO_INC) {
            if (bytesdesc.elembytes == 8) {
                sr->opcode = IBV_WR_ATOMIC_FETCH_AND_ADD;
                sr->send_flags = IBV_SEND_SIGNALED;

                sr->wr.atomic.remote_addr = (uint64_t)remote->remote_memdesc.ptr;
                assert(remote->remote_memdesc.handle);
                sr->wr.atomic.rkey =
                    ((struct nvshmemt_ib_common_mem_handle *)remote->remote_memdesc.handle)->rkey;
                sr->wr.atomic.compare_add = (verb.desc == NVSHMEMI_AMO_INC) ? 1 : remote->val;

                sge->length = bytesdesc.elembytes;
                sge->addr = (uintptr_t)dummy_local_mem->ptr;
                sge->lkey = dummy_local_mem->mr->lkey;
                goto post_op;
            }
        }
    }

    /* SIGNAL is an RDMA write, including on providers without remote atomics. */
    if (verb.desc == NVSHMEMI_AMO_SIGNAL || verb.desc == NVSHMEMI_AMO_SIGNAL_SET) {
        if (verb.desc == NVSHMEMI_AMO_SIGNAL && ep->sync_signal_requires_quiet) {
            status = nvshmemt_ib_common_check_poll_avail(
                tcurr, ep, NVSHMEMT_IB_COMMON_WAIT_ALL);
            NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                                  "collective signal pre-send completion failed\n");
        }
        const uint64_t remote_addr = (uint64_t)remote->remote_memdesc.ptr;
        assert(remote->remote_memdesc.handle);
        const uint32_t rkey =
            ((struct nvshmemt_ib_common_mem_handle *)remote->remote_memdesc.handle)->rkey;
        if (ibrc_ops->prepare_signal_set_wr) {
            ibrc_ops->prepare_signal_set_wr(sr, sge, remote_addr, rkey,
                                            &remote->val, bytesdesc.elembytes);
            goto post_op;
        }

        sr->opcode = IBV_WR_RDMA_WRITE;
        sr->send_flags = IBV_SEND_SIGNALED | IBV_SEND_INLINE;
        sr->wr.rdma.remote_addr = remote_addr;
        sr->wr.rdma.rkey = rkey;
        sge->length = bytesdesc.elembytes;
        sge->addr = (uintptr_t)&remote->val;
        sge->lkey = 0;
        goto post_op;
    }

    NVSHMEMI_ERROR_EXIT("RMA/AMO verb %d not implemented\n", verb.desc);

post_op:
    status = ibv_post_send(ep->qp, sr, bad_sr);
    NVSHMEMT_ERRNO_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "ibv_post_send failed \n");

    ep->common_ep.head_op_id = ep->common_ep.head_op_id + 1;

out:
    return status;
}

int nvshmemt_ibrc_enforce_cst_at_target(struct nvshmem_transport *tcurr) {
    int status = 0;
    ibrc_mem_handle_info_t *mem_handle_info;
    nvshmemt_ib_common_state_t state;

    state = (nvshmemt_ib_common_state_t)tcurr->state;

    // pick the last region that was inserted
    mem_handle_info =
        (ibrc_mem_handle_info_t *)nvshmemt_mem_handle_cache_get_by_idx(state->cache, 0);
    assert(mem_handle_info != NULL);

#ifdef NVSHMEM_USE_GDRCOPY
    /* we track if the memory handle is EGM based so that GDRCOPY can be disabled*/
    is_egm = check_egm(mem_handle_info->ptr, tcurr->egm_map);
    if (use_gdrcopy && !is_egm && mem_handle_info->gdrcopy.mapped) {
        int temp;
        status = gdrcopy_ftable.copy_from_mapping(mem_handle_info->gdrcopy.mh, &temp,
                                                  mem_handle_info->cpu_ptr, sizeof(int));
        if (status == 0) {
            return NVSHMEMX_SUCCESS;
        }
        INFO(state->log_level, "GDRCopy CST read failed (%d), falling back to RDMA read", status);
        status = 0;
    }
#endif

    struct ibrc_ep *ep = (struct ibrc_ep *)state->cst_ep;
    struct ibv_send_wr *sr, **bad_sr;
    struct ibv_sge *sge;
    int op_id;

    op_id = ep->common_ep.head_op_id &
            IBRC_REQUEST_QUEUE_MASK(state);  // ep->common_ep.head_op_id % ibrc_qp_depth
    sr = &(ep->req + op_id)->sr;
    bad_sr = &(ep->req + op_id)->bad_sr;
    sge = &(ep->req + op_id)->sge;

    sr->next = NULL;
    sr->send_flags = IBV_SEND_SIGNALED;
    sr->num_sge = 1;
    sr->sg_list = sge;

    sr->opcode = IBV_WR_RDMA_READ;
    sr->wr.rdma.remote_addr = (uint64_t)mem_handle_info->ptr;
    sr->wr.rdma.rkey = mem_handle_info->mr->rkey;

    sge->length = sizeof(int);
    sge->addr = (uintptr_t)mem_handle_info->ptr;
    sge->lkey = mem_handle_info->mr->lkey;

    status = ibv_post_send(ep->qp, sr, bad_sr);
    NVSHMEMT_ERRNO_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "ibv_post_send failed \n");

    ep->common_ep.head_op_id = ep->common_ep.head_op_id + 1;

    status = nvshmemt_ib_common_check_poll_avail(tcurr, ep, NVSHMEMT_IB_COMMON_WAIT_ALL);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "check_poll failed \n");

out:
    return status;
}

int nvshmemt_ibrc_ep_get_handle(struct nvshmemt_ib_common_ep_handle *ep_handle_ptr,
                                struct ibrc_ep *ep) {
    int status = 0;

    status = ep_get_handle(ep_handle_ptr, ep);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "ep_get_handle failed \n");

out:
    return status;
}

int nvshmemt_ibrc_ep_destroy(struct ibrc_ep *ep) {
    int status = 0;

    status = nvshmemt_ib_common_check_poll_avail(ep->common_ep.transport,
                                                 (nvshmemt_ib_common_ep_ptr_t)ep,
                                                 NVSHMEMT_IB_COMMON_WAIT_ALL /*1*/);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "check_poll failed \n");

    // TODO: clean up qp, cq, etc.

out:
    return status;
}

int nvshmemt_ibrc_ep_connect(struct ibrc_ep *ep, struct nvshmemt_ib_common_ep_handle *ep_handle) {
    int status = 0;

    status = ep_connect(ep, ep_handle);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "ep_connect failed \n");

out:
    return status;
}

// Wrapper functions to match the function pointer signatures
int nvshmemt_ibrc_ep_get_handle_wrapper(struct nvshmemt_ib_common_ep_handle *ep_handle,
                                        nvshmemt_ib_common_ep_ptr_t ep) {
    return nvshmemt_ibrc_ep_get_handle(ep_handle, (struct ibrc_ep *)ep);
}

int nvshmemt_ibrc_ep_connect_wrapper(nvshmemt_ib_common_ep_ptr_t ep,
                                     struct nvshmemt_ib_common_ep_handle *ep_handle) {
    return nvshmemt_ibrc_ep_connect((struct ibrc_ep *)ep, ep_handle);
}

int progress_recv_wrapper(nvshmem_transport_t tcurr, nvshmemt_ib_wait_predicate_t wait_predicate) {
    nvshmemt_ib_common_state_t ibrc_state = (nvshmemt_ib_common_state_t)tcurr->state;
    return progress_recv(tcurr, ibrc_state, wait_predicate);
}

static int nvshmemt_ibrc_quiet(nvshmem_transport_t tcurr, int pe, int qp_index) {
    auto *state = static_cast<nvshmemt_ib_common_state_t>(tcurr->state);
    return nvshmemt_ib_common_quiet(tcurr, pe, ibrc_resolve_qp_index(state, qp_index));
}

static int ibrc_get_transport_attr(nvshmemt_ib_common_state_t state) {
    int attr = NVSHMEM_TRANSPORT_ATTR_CONNECTED;
    if (state->options->IBRC_PROXY_DISABLE_FENCE && !ibrc_ops->proxy_fence_requires_quiet)
        attr |= NVSHMEM_TRANSPORT_ATTR_SKIP_PROXY_POOL_FENCE;
    return attr;
}

static int nvshmemt_ibrc_fence(nvshmem_transport_t tcurr, int pe, int qp_index,
                               int is_multi) {
    auto *state = static_cast<nvshmemt_ib_common_state_t>(tcurr->state);
    const int effective_qp_index = ibrc_resolve_qp_index(state, qp_index);
    if (ibrc_ops->proxy_fence_requires_quiet &&
        (qp_index == NVSHMEMX_QP_HOST || qp_index == NVSHMEMX_QP_DEFAULT ||
         NVSHMEMI_QP_IS_PROXY_EP(qp_index))) {
        return nvshmemt_ib_common_quiet(tcurr, pe, effective_qp_index);
    }
    return nvshmemt_ib_common_fence(tcurr, pe, effective_qp_index, is_multi);
}

int nvshmemt_init(nvshmem_transport_t *t, struct nvshmemi_hggc_fn_table *table, int api_version) {
    int status = 0;
    struct nvshmem_transport *transport = NULL;
    nvshmemt_ib_common_state_t ibrc_state = NULL;
    struct ibv_device **dev_list = NULL;
    int num_devices;
    struct nvshmemt_ib_hca_filter hca_filter;
    nic_provider_type_t selected_provider = NIC_PROVIDER_UNKNOWN;
    connected_qp_count = 0;
    ibrc_ops = nullptr;
    use_ib_native_atomics = 1;
    nvshmemt_ibrc_max_rd_atomic = INT_MAX;
    use_cpu_atomics = false;

    if (NVSHMEM_TRANSPORT_MAJOR_VERSION(api_version) != NVSHMEM_TRANSPORT_PLUGIN_MAJOR_VERSION) {
        NVSHMEMI_ERROR_PRINT(
            "NVSHMEM provided an incompatible version of the transport interface. "
            "This transport supports transport API major version %d. Host has %d",
            NVSHMEM_TRANSPORT_PLUGIN_MAJOR_VERSION, NVSHMEM_TRANSPORT_MAJOR_VERSION(api_version));
        return NVSHMEMX_ERROR_INVALID_VALUE;
    }

    transport = (struct nvshmem_transport *)malloc(sizeof(struct nvshmem_transport));
    memset(transport, 0, sizeof(struct nvshmem_transport));
    transport->is_successfully_initialized =
        false; /* set it to true after everything has been successfully initialized */

    ibrc_state = (nvshmemt_ib_common_state_t)calloc(1, sizeof(struct nvshmemt_ib_common_state));
    NVSHMEMI_NULL_ERROR_JMP(ibrc_state, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "p2p state allocation failed \n");

    /* set selected device ID to -1 to indicate none is selected. */
    ibrc_state->selected_dev_id = -1;
    transport->state = (void *)ibrc_state;

    ibrc_state->options = (struct nvshmemi_options_s *)calloc(1, sizeof(struct nvshmemi_options_s));
    NVSHMEMI_NULL_ERROR_JMP(ibrc_state->options, status, NVSHMEMX_ERROR_INTERNAL, out,
                            "Unable to allocate options.");

    status = nvshmemi_env_options_init(ibrc_state->options);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                          "Unable to initialize transport options.");

    nvshmemt_ib_common_sanitize_timeout(ibrc_state->options);
    nvshmemt_ib_common_sanitize_retry_cnt(ibrc_state->options);

    ibrc_state->log_level = nvshmemt_common_get_log_level(ibrc_state->options);

    if (nvshmemt_ibv_ftable_init(&ibv_handle, &ftable, ibrc_state->log_level)) {
        NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out,
                           "Unable to dlopen libibverbs. Skipping devx transport.");
    }


    status = ftable.fork_init();
    if (status == EINVAL) {
        NVSHMEMI_WARN_PRINT("ibv_fork_init failed with error %d (Possible cause: RDMA resources "
                            "already allocated before this call)\n", status);
        status = 0;
    } else if (status != 0) {
        NVSHMEMI_ERROR_PRINT("ibv_fork_init failed with error %d (%s)\n", status, strerror(status));
        status = NVSHMEMX_ERROR_INTERNAL;
        goto out;
    }

    dev_list = ftable.get_device_list(&num_devices);
    NVSHMEMI_NULL_ERROR_JMP(dev_list, status, NVSHMEMX_ERROR_INTERNAL, out,
                            "get_device_list failed \n");

    ibrc_state->devices = calloc(MAX_NUM_HCAS, sizeof(struct ibrc_device));
    NVSHMEMI_NULL_ERROR_JMP(ibrc_state->devices, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "get_device_list failed \n");

    ibrc_state->dev_ids = (int *)malloc(MAX_NUM_PES_PER_NODE * sizeof(int));
    NVSHMEMI_NULL_ERROR_JMP(ibrc_state->dev_ids, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "malloc failed \n");

    ibrc_state->port_ids = (int *)malloc(MAX_NUM_PES_PER_NODE * sizeof(int));
    NVSHMEMI_NULL_ERROR_JMP(ibrc_state->port_ids, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "malloc failed \n");

    status = pthread_mutex_init(&ibrc_mutex_send_progress, NULL);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "pthread_mutex_init failed \n");

    status = pthread_mutex_init(&ibrc_mutex_recv_progress, NULL);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "pthread_mutex_init failed \n");

#ifdef NVSHMEM_USE_GDRCOPY
    if (ibrc_state->options->DISABLE_GDRCOPY) {
        use_gdrcopy = false;
    } else {
        use_gdrcopy = nvshmemt_gdrcopy_ftable_init(&gdrcopy_ftable, &gdr_desc, &gdrcopy_handle,
                                                   ibrc_state->log_level);
    }
    if (use_gdrcopy) {
        use_cpu_atomics = true;
    }
#else
#endif

    ibrc_state->table = table;
    ibrc_state->ib_transport_ftable =
        (nvshmemt_ib_common_ftable *)calloc(1, sizeof(struct nvshmemt_ib_common_ftable));
    NVSHMEMI_NULL_ERROR_JMP(ibrc_state->ib_transport_ftable, status, NVSHMEMX_ERROR_OUT_OF_MEMORY,
                            out, "p2p state allocation failed \n");

    ibrc_state->ib_transport_ftable->ep_create = ep_create;
    ibrc_state->ib_transport_ftable->ep_get_handle = nvshmemt_ibrc_ep_get_handle_wrapper;
    ibrc_state->ib_transport_ftable->ep_connect = nvshmemt_ibrc_ep_connect_wrapper;
    ibrc_state->ib_transport_ftable->progress = nvshmemt_ibrc_progress;
    // progress_recv is registered when send-based atomics are available
    // (GDRCopy or SYSMEM). For SYSMEM, this is set later in get_mem_handle.
    ibrc_state->ib_transport_ftable->progress_recv = NULL;
#ifdef NVSHMEM_USE_GDRCOPY
    if (use_gdrcopy) {
        ibrc_state->ib_transport_ftable->progress_recv = progress_recv_wrapper;
    }
#endif

    if (ibrc_state->options->DISABLE_IB_NATIVE_ATOMICS) {
        use_ib_native_atomics = 0;
    }
    ibrc_use_rq = ibrc_state->options->IBRC_USE_RQ;
    ibrc_rq_depth = ibrc_state->options->RQ_DEPTH;
    ibrc_state->srq_depth = ibrc_state->options->SRQ_DEPTH;
    if (ibrc_use_rq) {
        INFO(ibrc_state->log_level, "IBRC using per-QP RQ depth %d", ibrc_rq_depth);
    }
    ibrc_state->qp_depth = ibrc_state->options->QP_DEPTH;
    // qp_depth and srq_depth are now accessed directly from ibrc_state

    nvshmemt_ib_common_parse_hca_filter(hca_filter, *ibrc_state);

    status = nvshmemt_ib_common_enumerate_devices(&ftable, *ibrc_state, sizeof(struct ibrc_device),
                                                  hca_filter, dev_list, num_devices);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "Device enumeration failed.\n");

    for (int i = 0; i < ibrc_state->n_dev_ids; i++) {
        struct ibrc_device *dev =
            &((struct ibrc_device *)ibrc_state->devices)[ibrc_state->dev_ids[i]];
        const char *name = ftable.get_device_name(dev->common_device.dev);
        dev->provider_type = nic_detect_provider(name, dev->common_device.context);
        if (dev->provider_type == NIC_PROVIDER_UNKNOWN ||
            (selected_provider != NIC_PROVIDER_UNKNOWN &&
             selected_provider != dev->provider_type)) {
            NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INVALID_VALUE, out,
                               "IBRC selected unsupported or mixed NIC providers\n");
        }
        selected_provider = dev->provider_type;
        if (selected_provider == NIC_PROVIDER_TROCE && use_ib_native_atomics && !use_gdrcopy) {
            // SYSMEM and GDRCopy must keep their active-message return flags.
            const char *heap = nvshmemi_getenv("HEAP_KIND", false);
            if ((!heap || strcasecmp(heap, "SYSMEM")) &&
                troce_masked_capability(dev->common_device.device_attr) == TROCE_MASKED_V1 &&
                ibrc_troce_has_ext_wr(dev->common_device.context)) {
                dev->troce_masked = TROCE_MASKED_V1;
                transport->atomic_host_endian_min_size = 4;  // Both masked widths return host order.
            }
        }
        nvshmemt_ibrc_max_rd_atomic =
            std::min(nvshmemt_ibrc_max_rd_atomic, dev->common_device.device_attr.max_qp_rd_atom);
    }
    ibrc_ops = ibrc_ops_for_provider(selected_provider);
    if (!ibrc_ops) {
        NVSHMEMI_ERROR_JMP(status, NVSHMEMX_ERROR_INVALID_VALUE, out,
                           "IBRC has no implementation for selected NIC provider\n");
    }
    status = ibrc_ops->ftable_init(ibrc_state->log_level, ibrc_state->options->DISABLE_DATA_DIRECT);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "Provider runtime init failed.\n");
    if (!ibrc_use_rq && !ibrc_ops->has_srq) {
        NVSHMEMI_WARN_PRINT("IBRC provider %s requires per-QP RQ; overriding IBRC_USE_RQ=0\n",
                            nic_provider_to_string(selected_provider));
        ibrc_use_rq = true;
    }
    if (!ibrc_ops->has_remote_atomic && !ibrc_ops->has_simulated_atomic)
        use_ib_native_atomics = 0;
    if (ibrc_state->options->IBRC_ENABLE_MULTI_PATH) {
        for (int i = 0; i < ibrc_state->n_dev_ids; ++i) {
            struct ibrc_device *dev =
                &((struct ibrc_device *)ibrc_state->devices)[ibrc_state->dev_ids[i]];
            if (!dev->multi_path_supported && ibrc_ops->query_multi_path_support) {
                dev->multi_path_supported = ibrc_ops->query_multi_path_support(
                    dev->common_device.context, ibrc_state->log_level);
            }
        }
    }

    nvshmemt_ib_common_log_device_assignment(*ibrc_state);

    status = nvshmemt_ib_common_discover_pci_paths(
        transport, *ibrc_state, sizeof(struct ibrc_device), &ftable, ibrc_get_pci_path);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "PCI path discovery failed.\n");

    for (int i = 0; i < transport->n_devices; i++) {
        if (((struct ibrc_device *)ibrc_state->devices)[ibrc_state->dev_ids[i]]
                .common_device.data_direct &&
            !ibrc_state->options->IB_NUM_RC_PER_DEVICE_provided) {
            ibrc_state->options->IB_NUM_RC_PER_DEVICE = 8;
            INFO(ibrc_state->log_level,
                 "Setting IB_NUM_RC_PER_DEVICE = 8 as data direct device is detected");
        }
    }

    nvshmemt_ib_common_warn_missing_hcas(hca_filter);

    // allocate buffer pool
    if (ibrc_use_rq) {
        bpool_size = ibrc_state->options->RQ_TOTAL_BUFF_DEPTH; // can not acquire total pes in init stage
    } else {
        bpool_size = ibrc_state->srq_depth;
    }
    nvshmemi_ib_malloc((void **)&bpool, bpool_size * sizeof(ibrc_buf_t), ibrc_state->log_level);
    NVSHMEMI_NULL_ERROR_JMP(bpool, status, NVSHMEMX_ERROR_OUT_OF_MEMORY, out,
                            "buf poll allocation failed \n");
    for (int i = 0; i < bpool_size; i++) {
        bpool_free.push_back((void *)(bpool + i));
    }

    transport->host_ops.can_reach_peer = nvshmemt_ibrc_can_reach_peer;
    transport->host_ops.connect_endpoints = ibrc_connect_endpoints;
    transport->host_ops.get_mem_handle = nvshmemt_ibrc_get_mem_handle;
    transport->host_ops.release_mem_handle = nvshmemt_ibrc_release_mem_handle;
    transport->host_ops.rma = nvshmemt_ibrc_rma;
    transport->host_ops.amo = nvshmemt_ibrc_amo;
    transport->host_ops.fence = nvshmemt_ibrc_fence;
    transport->host_ops.quiet = nvshmemt_ibrc_quiet;
    transport->host_ops.finalize = nvshmemt_ibrc_finalize;
    transport->host_ops.show_info = nvshmemt_ibrc_show_info;
    transport->host_ops.progress = nvshmemt_ibrc_progress;
    transport->host_ops.put_signal = nvshmemt_put_signal;

    transport->host_ops.enforce_cst = nvshmemt_ibrc_enforce_cst_at_target;
#if !defined(NVSHMEM_PPC64LE) && !defined(NVSHMEM_AARCH64)
    if (!use_gdrcopy)
#endif
        transport->host_ops.enforce_cst_at_target = nvshmemt_ibrc_enforce_cst_at_target;

    transport->attr = ibrc_get_transport_attr(ibrc_state);
    transport->is_successfully_initialized = true;
    transport->max_op_len = ibrc_ops->max_op_len;
    transport->max_reg_mr_length = ibrc_ops->max_reg_mr_length;
    transport->provider_type = static_cast<int>(selected_provider);
    transport->api_version = api_version < NVSHMEM_TRANSPORT_INTERFACE_VERSION
                                 ? api_version
                                 : NVSHMEM_TRANSPORT_INTERFACE_VERSION;

    *t = transport;

    status = nvshmemt_ib_common_check_dmabuf_support(ibrc_state->dmabuf_support, table,
                                                     ibrc_state->options->IB_DISABLE_DMABUF);
    NVSHMEMI_NZ_ERROR_JMP(status, NVSHMEMX_ERROR_INTERNAL, out, "DMA-BUF support check failed.\n");

out:

    if (status) {
        if (ibrc_ops && ibrc_ops->ftable_fini) ibrc_ops->ftable_fini();
        ibrc_ops = nullptr;
        if (ibrc_state) {
            if (ibrc_state->devices) {
                free(ibrc_state->devices);
            }
            if (ibrc_state->dev_ids) {
                free(ibrc_state->dev_ids);
            }
            if (ibrc_state->port_ids) {
                free(ibrc_state->port_ids);
            }
            if (ibrc_state->options) {
                free(ibrc_state->options);
            }
            free(ibrc_state);
        }
        if (transport) {
            free(transport);
        }
    }
    return status;
}
