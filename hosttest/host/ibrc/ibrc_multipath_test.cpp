/* Host-only tests of extracted production IBRC functions. No NIC ordering claims. */
#include <cassert>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <pthread.h>
#include <infiniband/verbs.h>
#define SAILSHMEM_ERR_LOG_GATE 0
#include "bootstrap_host_transport/env_defs_internal.h"
#include "non_abi/nvshmemx_error.h"
#include "ibrc_nic_ops.h"

#define INFO(level, ...) do { (void)(level); } while (0)
#define NVSHMEMT_ERRNO_NULL_ERROR_JMP NVSHMEMI_NULL_ERROR_JMP
#define NVSHMEMT_ERRNO_NZ_ERROR_JMP NVSHMEMI_NZ_ERROR_JMP
#define IBRC_CACHELINE 64
int sailshmem_log_enabled = 0;

// Model vendor extensions so this suite only needs standard verbs headers.
#ifdef HAVE_MLX5DV_OOO_DP
enum { MLX5DV_CONTEXT_MASK_OOO_RECV_WRS = 1 << 16,
       MLX5DV_QP_INIT_ATTR_MASK_QP_CREATE_FLAGS = 1,
       MLX5DV_QP_CREATE_OOO_DP = 1 << 7,
       MLX5DV_QP_CREATE_DISABLE_SCATTER_TO_CQE = 1 << 2 };
struct mlx5dv_context {
    uint64_t comp_mask;
    struct { uint32_t max_rc; } ooo_recv_wrs_caps;
};
struct mlx5dv_qp_init_attr { uint64_t comp_mask, create_flags; };
#else
struct mlx5dv_context;
struct mlx5dv_qp_init_attr;
#endif

struct nvshmemt_mlx5dv_function_table {
    bool (*mlx5dv_internal_is_supported)(ibv_device *);
    int (*mlx5dv_internal_get_data_direct_sysfs_path)(ibv_context *, char *, size_t);
    ibv_mr *(*mlx5dv_internal_reg_dmabuf_mr)(ibv_pd *, uint64_t, size_t, uint64_t, int, int, int);
    ibv_qp *(*mlx5dv_internal_create_qp)(ibv_context *, ibv_qp_init_attr_ex *, mlx5dv_qp_init_attr *);
    int (*mlx5dv_internal_query_device)(ibv_context *, mlx5dv_context *);
};
[[maybe_unused]] static nvshmemt_mlx5dv_function_table mlx5dv_ftable;
static void *mlx5dv_handle;
static int loader_calls, loader_fail, close_calls;
static bool direct_supported(ibv_device *) { return true; }
static int direct_path(ibv_context *, char *, size_t) { return 0; }
static ibv_mr *direct_reg(ibv_pd *, uint64_t, size_t, uint64_t, int, int, int) { return nullptr; }

static ibv_device dev = {};
static ibv_context ctx = {};
static ibv_pd pd = {};
static ibv_cq cq = {};
static ibv_srq srq = {};
static ibv_qp qp = {};
[[maybe_unused]] static int query_mode;
static int dv_calls, plain_calls, modify_calls;
static bool fail_dv, fail_plain, fail_modify;
static ibv_qp_init_attr_ex seen_ex;
static ibv_qp_init_attr seen_plain;

#ifdef HAVE_MLX5DV_OOO_DP
static int query(ibv_context *context, mlx5dv_context *out) {
    assert(context == &ctx && out->comp_mask == MLX5DV_CONTEXT_MASK_OOO_RECV_WRS);
    out->ooo_recv_wrs_caps.max_rc = query_mode == 2 ? 0 : 128;
    if (query_mode == 1) out->comp_mask = 0;
    return query_mode == 3 ? EOPNOTSUPP : 0;
}
static ibv_qp *create_dv(ibv_context *context, ibv_qp_init_attr_ex *attr,
                         mlx5dv_qp_init_attr *vendor) {
    ++dv_calls;
    assert(context == &ctx && attr->pd == &pd && attr->comp_mask == IBV_QP_INIT_ATTR_PD);
    assert(vendor->comp_mask == MLX5DV_QP_INIT_ATTR_MASK_QP_CREATE_FLAGS);
    assert(vendor->create_flags == (MLX5DV_QP_CREATE_OOO_DP |
                                    MLX5DV_QP_CREATE_DISABLE_SCATTER_TO_CQE));
    seen_ex = *attr;
    if (fail_dv) { errno = EOPNOTSUPP; return nullptr; }
    return &qp;
}
#endif

static int nvshmemt_mlx5dv_ftable_init(void **handle, nvshmemt_mlx5dv_function_table *table, int) {
    ++loader_calls;
    if (loader_fail) { *handle = nullptr; return -1; }
    *handle = &ctx;
    table->mlx5dv_internal_is_supported = direct_supported;
    table->mlx5dv_internal_get_data_direct_sysfs_path = direct_path;
    table->mlx5dv_internal_reg_dmabuf_mr = direct_reg;
#ifdef HAVE_MLX5DV_OOO_DP
    table->mlx5dv_internal_query_device = query;
    table->mlx5dv_internal_create_qp = create_dv;
#endif
    return 0;
}
static void nvshmemt_mlx5dv_ftable_fini(void **handle) { ++close_calls; *handle = nullptr; }

// Unrelated endpoint resource objects are mocked; ep_create itself is production code.
struct transport { void *state; int my_pe; };
using nvshmem_transport_t = transport *;
struct ibrc_send_cq {
    ibv_cq *cq;
    size_t reserved_send_wr;
    ibrc_send_cq *next;
};
struct ibrc_device {
    struct { ibv_context *context; ibv_pd *pd; ibv_device_attr device_attr;
        ibv_device *dev; ibv_port_attr port_attr[1]; } common_device;
    ibv_cq *recv_cq;
    ibrc_send_cq *send_cqs, *send_cq_tail;
    ibv_srq *srq;
    bool multi_path_supported;
};
struct ibrc_request { uint64_t unused; };
struct ibrc_ep {
    ibv_qp *qp;
    ibv_cq *send_cq, *recv_cq;
    ibrc_request *req;
    bool sync_signal_requires_quiet;
    struct { uint64_t head_op_id, tail_op_id; nvshmem_transport_t transport; } common_ep;
    int devid, portid;
};
struct transport_ibrc_state_t {
    void *devices;
    int *dev_ids, *port_ids;
    nvshmemi_options_s *options;
    int log_level;
    int qp_depth = 16;
    int srq_depth = 23;
};
static struct {
    ibv_qp *(*create_qp)(ibv_pd *, ibv_qp_init_attr *);
    int (*modify_qp)(ibv_qp *, ibv_qp_attr *, int);
    ibv_cq *(*create_cq)(ibv_context *, int, void *, ibv_comp_channel *, int);
    ibv_srq *(*create_srq)(ibv_pd *, ibv_srq_init_attr *);
    int (*destroy_qp)(ibv_qp *);
    int (*destroy_cq)(ibv_cq *);
} ftable;
const ibrc_nic_ops *ibrc_ops;
using nvshmemt_ib_common_state_t = transport_ibrc_state_t *;
static int get_ibrc_qp_depth(nvshmemt_ib_common_state_t);
static int get_ibrc_srq_depth(nvshmemt_ib_common_state_t);
static const char *nvshmemt_ib_common_link_layer_name(int) { return "mock"; }
static bool ibrc_use_rq;
static int ibrc_rq_depth = 19;
static std::map<unsigned int, long unsigned int> qp_map;

static int mlx5_ftable_init(int, bool);
static void mlx5_ftable_fini();
static bool mlx5_query_multi_path_support(ibv_context *, int);
static ibv_qp *mlx5_create_multi_path_qp(ibv_pd *, const ibv_qp_init_attr *, int);
static int ep_create(void **, int, nvshmem_transport_t);
static bool send_cq_has_room(const ibrc_send_cq *, size_t);
static int get_send_cq(ibrc_device *, int, ibrc_send_cq **);
static void release_send_cq(ibrc_send_cq *, int);
static pthread_mutex_t ibrc_mutex_send_progress = PTHREAD_MUTEX_INITIALIZER;
static bool fail_request;
static size_t request_size;
static void *request_malloc(size_t size) {
    request_size = size;
    return fail_request ? nullptr : malloc(size);
}
static transport_ibrc_state_t *change_depth_during_create;

static ibv_qp *create_plain(ibv_pd *input_pd, ibv_qp_init_attr *attr) {
    assert(input_pd == &pd); ++plain_calls; seen_plain = *attr;
    if (change_depth_during_create) change_depth_during_create->qp_depth = 2048;
    return fail_plain ? nullptr : &qp;
}
static int modify(ibv_qp *input_qp, ibv_qp_attr *attr, int flags) {
    ++modify_calls;
    assert(input_qp == &qp && attr->qp_state == IBV_QPS_INIT && attr->port_num == 1);
    assert(flags & IBV_QP_STATE);
    return fail_modify ? EINVAL : 0;
}
static int destroyed_qps;
static bool fail_destroy;
static int destroy_qp(ibv_qp *input) {
    assert(input == &qp); ++destroyed_qps;
    return fail_destroy ? EBUSY : 0;
}
static void endpoint(bool enabled, bool supported, bool callback, bool rq,
                       bool dv_failure = false, bool modify_failure = false,
                       bool plain_failure = false, bool provider_requires_quiet = false) {
    dv_calls = plain_calls = modify_calls = destroyed_qps = 0;
    fail_dv = dv_failure; fail_modify = modify_failure; fail_plain = plain_failure;
    ibrc_use_rq = rq;
    ibrc_device device = {};
    device.common_device.context = &ctx; device.common_device.pd = &pd;
    device.common_device.dev = &dev;
    device.common_device.port_attr[0].pkey_tbl_len = 1;
    cq.cqe = 4096;
    ibrc_send_cq send_cq = {&cq, 0, nullptr};
    device.send_cqs = device.send_cq_tail = &send_cq;
    device.recv_cq = &cq; device.srq = &srq;
    device.multi_path_supported = supported;
    nvshmemi_options_s options = {};
    options.IBRC_ENABLE_MULTI_PATH = enabled;
    int id = 0, port = 1;
    transport_ibrc_state_t state = {&device, &id, &port, &options, 0};
    ibrc_nic_ops ops = {};
    ops.create_multi_path_qp = callback ? mlx5_create_multi_path_qp : nullptr;
    ops.has_srq = !rq; ops.max_inline_size = 73;
    ops.sync_signal_requires_quiet = provider_requires_quiet;
    ibrc_ops = &ops;
    ftable.create_qp = create_plain; ftable.modify_qp = modify;
    ftable.destroy_qp = destroy_qp;
    ibrc_ep *ep = nullptr;
    transport t = {&state, 0};
    const int rc = ep_create(reinterpret_cast<void **>(&ep), 0, &t);
    bool attempted = enabled && supported && callback;
#if !defined(NVSHMEM_USE_MLX5DV) || !defined(HAVE_MLX5DV_OOO_DP)
    attempted = false;
#endif
    const bool ordinary = !attempted || dv_failure;
    assert(dv_calls == int(attempted) && plain_calls == int(ordinary));
    const bool created = !ordinary || !plain_failure;
    assert(modify_calls == int(created));
    assert((rc != 0) == (!created || modify_failure));
    assert(destroyed_qps == int(created && modify_failure));
    assert(send_cq.reserved_send_wr == (rc == 0 ? 16u : 0u));
    if (attempted) {
        assert(seen_ex.srq == (rq ? nullptr : &srq));
        assert(seen_ex.send_cq == &cq && seen_ex.recv_cq == &cq);
        assert(seen_ex.cap.max_send_wr == 16);
        assert(seen_ex.cap.max_recv_wr == (rq ? 19u : 0u));
        assert(seen_ex.cap.max_recv_sge == (rq ? 1u : 0u));
        assert(seen_ex.cap.max_inline_data == 73);
    }
    if (ordinary) {
        assert(seen_plain.srq == (rq ? nullptr : &srq));
        assert(seen_plain.cap.max_recv_wr == (rq ? 19u : 0u));
        assert(seen_plain.cap.max_recv_sge == (rq ? 1u : 0u));
        assert(seen_plain.cap.max_inline_data == 73);
    }
    if (rc == 0) {
        assert(ep && ep->common_ep.head_op_id == 0 && ep->common_ep.tail_op_id == 0);
        assert(ep->sync_signal_requires_quiet == (provider_requires_quiet || !ordinary));
        free(ep->req); free(ep);
    } else {
        assert(ep == nullptr);
    }
    qp_map.clear();
}

static ibv_cq capacity_queues[4];
static int capacity_create_calls, capacity_destroy_calls, capacity_fail_at;
static int returned_capacity;
static int cq_size(int maximum) { return maximum; }
static ibv_cq *create_capacity_cq(ibv_context *context, int, void *, ibv_comp_channel *, int) {
    assert(context == &ctx);
    ++capacity_create_calls;
    if (capacity_create_calls == capacity_fail_at) return nullptr;
    assert(capacity_create_calls <= 4);
    ibv_cq *result = &capacity_queues[capacity_create_calls - 1];
    *result = {};
    result->cqe = returned_capacity;
    return result;
}
static int destroy_capacity_cq(ibv_cq *) { ++capacity_destroy_calls; return 0; }
static void release_capacity_cqs(ibrc_device *device) {
    while (device->send_cqs) {
        ibrc_send_cq *entry = device->send_cqs;
        device->send_cqs = entry->next;
        assert(ftable.destroy_cq(entry->cq) == 0);
        free(entry);
    }
    device->send_cq_tail = nullptr;
}
static void cq_capacity() {
    ibrc_device device = {};
    device.common_device.context = &ctx; device.common_device.pd = &pd;
    device.recv_cq = &cq; device.srq = &srq;
    device.common_device.dev = &dev;
    device.common_device.port_attr[0].pkey_tbl_len = 1;
    device.common_device.device_attr.max_cqe = 32768;
    nvshmemi_options_s options = {};
    int id = 0, port = 1;
    transport_ibrc_state_t state = {&device, &id, &port, &options, 0};
    transport t = {&state, 0};
    ibrc_nic_ops ops = {};
    ops.has_srq = true; ops.cq_size = cq_size;
    ibrc_ops = &ops;
    ftable.create_cq = create_capacity_cq; ftable.destroy_cq = destroy_capacity_cq;
    ftable.create_qp = create_plain; ftable.modify_qp = modify; ftable.destroy_qp = destroy_qp;
    fail_plain = fail_modify = false; ibrc_use_rq = false;
    state.qp_depth = 1024; returned_capacity = 32767;
    capacity_create_calls = capacity_destroy_calls = 0; capacity_fail_at = -1;
    for (int i = 0; i < 53; ++i) {
        ibrc_ep *ep = nullptr;
        assert(ep_create(reinterpret_cast<void **>(&ep), 0, &t) == 0);
        assert(seen_plain.cap.max_send_wr == 1024);
        free(ep->req); free(ep); qp_map.clear();
    }
    assert(capacity_create_calls == 2);
    assert(device.send_cqs->reserved_send_wr == 31 * 1024);
    assert(device.send_cq_tail->reserved_send_wr == 22 * 1024);
    assert(device.send_cqs->next == device.send_cq_tail && !device.send_cq_tail->next);
    release_capacity_cqs(&device);

    // Creation failure must preserve the old list and its reservations.
    capacity_create_calls = capacity_destroy_calls = 0;
    ibrc_send_cq *entry = nullptr;
    assert(get_send_cq(&device, state.qp_depth, &entry) == 0);
    assert(entry->reserved_send_wr == 1024);
    entry->reserved_send_wr = 31 * 1024;
    ibrc_send_cq *old = entry;
    capacity_fail_at = capacity_create_calls + 1;
    assert(get_send_cq(&device, state.qp_depth, &entry) != 0);
    assert(device.send_cqs == old && device.send_cq_tail == old && !old->next);
    capacity_fail_at = -1;
    fail_plain = true;
    ibrc_ep *ep = nullptr;
    assert(ep_create(reinterpret_cast<void **>(&ep), 0, &t) != 0 && !ep);
    ibrc_send_cq *empty = device.send_cq_tail;
    assert(empty != old && empty->reserved_send_wr == 0);
    fail_plain = false;
    assert(ep_create(reinterpret_cast<void **>(&ep), 0, &t) == 0);
    assert(device.send_cq_tail == empty && empty->reserved_send_wr == 1024);
    free(ep->req); free(ep); qp_map.clear();
    release_capacity_cqs(&device);

    // Failure after QP creation returns its reservation before the next attempt.
    capacity_create_calls = capacity_destroy_calls = 0; returned_capacity = 1025;
    for (int failure = 0; failure < 3; ++failure) {
        fail_plain = failure == 0;
        fail_modify = failure == 1;
        fail_request = failure == 2;
        ep = nullptr;
        assert(ep_create(reinterpret_cast<void **>(&ep), 0, &t) != 0 && !ep);
        assert(device.send_cqs->reserved_send_wr == 0);
        assert(device.send_cq_tail == device.send_cqs);
    }
    fail_plain = fail_modify = fail_request = false;
    // A QP that cannot be destroyed must retain its reservation.
    fail_request = fail_destroy = true;
    ep = nullptr;
    assert(ep_create(reinterpret_cast<void **>(&ep), 0, &t) != 0 && !ep);
    assert(device.send_cqs->reserved_send_wr == 1024);
    fail_request = fail_destroy = false;
    release_send_cq(device.send_cqs, 1024);
    // Even if state changes during a callback, QP/requests use the reserved depth.
    change_depth_during_create = &state;
    ep = nullptr;
    assert(ep_create(reinterpret_cast<void **>(&ep), 0, &t) == 0);
    assert(capacity_create_calls == 1 && device.send_cqs->reserved_send_wr == 1024);
    assert(request_size == sizeof(ibrc_request) * 1024);
    assert(seen_plain.cap.max_send_wr == 1024 && state.qp_depth == 2048);
    change_depth_during_create = nullptr;
    state.qp_depth = 1024;
    free(ep->req); free(ep); qp_map.clear();
    release_capacity_cqs(&device);

    // The returned capacity, not the requested capacity, decides whether a QP fits.
    capacity_create_calls = capacity_destroy_calls = 0; returned_capacity = 1024;
    assert(get_send_cq(&device, state.qp_depth, &entry) != 0);
    assert(!device.send_cqs && !device.send_cq_tail && capacity_destroy_calls == 1);

    // Unknown capacity is still rejected when capacity-based partitioning is enabled.
    capacity_create_calls = capacity_destroy_calls = 0; returned_capacity = 0;
    assert(get_send_cq(&device, state.qp_depth, &entry) != 0);
    assert(!device.send_cqs && !device.send_cq_tail && capacity_destroy_calls == 1);

    // A single-CQ provider must not depend on the public cqe field or split by budget.
    ops.use_single_send_cq = true;
    for (int capacity : {0, 8192}) {
        capacity_create_calls = capacity_destroy_calls = 0; returned_capacity = capacity;
        for (int i = 0; i < 53; ++i) {
            ibrc_ep *single_ep = nullptr;
            assert(ep_create(reinterpret_cast<void **>(&single_ep), 0, &t) == 0);
            assert(single_ep->send_cq == device.send_cqs->cq);
            assert(seen_plain.cap.max_send_wr == 1024);
            free(single_ep->req); free(single_ep); qp_map.clear();
        }
        assert(capacity_create_calls == 1);
        assert(device.send_cqs == device.send_cq_tail && !device.send_cqs->next);
        release_capacity_cqs(&device);
        assert(capacity_destroy_calls == 1);
    }
    capacity_create_calls = capacity_destroy_calls = 0; capacity_fail_at = 1;
    assert(get_send_cq(&device, state.qp_depth, &entry) != 0);
    assert(!device.send_cqs && !device.send_cq_tail && capacity_destroy_calls == 0);
    capacity_fail_at = -1;
    ops.use_single_send_cq = false;

    // Invalid depths must not allocate, even under the single-CQ policy.
    for (bool single : {false, true}) {
        ops.use_single_send_cq = single;
        for (int depth : {0, -1}) {
            capacity_create_calls = capacity_destroy_calls = 0;
            assert(get_send_cq(&device, depth, &entry) == NVSHMEMX_ERROR_INVALID_VALUE);
            assert(!device.send_cqs && !device.send_cq_tail && capacity_create_calls == 0);
        }
    }
    ops.use_single_send_cq = false;

    // Exactly one CQE must remain spare. A full or corrupt reservation cannot wrap.
    ibv_cq boundary_cq = {};
    boundary_cq.cqe = 1025;
    ibrc_send_cq boundary = {&boundary_cq, 0, nullptr};
    assert(!send_cq_has_room(nullptr, 1));
    assert(send_cq_has_room(&boundary, 1024));
    assert(!send_cq_has_room(&boundary, 1025));
    boundary.reserved_send_wr = 1024;
    assert(!send_cq_has_room(&boundary, 1));
    boundary.reserved_send_wr = static_cast<size_t>(-1);
    assert(!send_cq_has_room(&boundary, 1));
    for (int capacity : {-1, 0, 1}) {
        boundary_cq.cqe = capacity;
        assert(!send_cq_has_room(&boundary, 1));
    }
    boundary.cq = nullptr;
    assert(!send_cq_has_room(&boundary, 1));

    // Endpoint creation reads this transport's software depth on every call.
    capacity_create_calls = capacity_destroy_calls = 0; returned_capacity = 1025;
    state.qp_depth = 512;
    for (int i = 0; i < 2; ++i) {
        ep = nullptr;
        assert(ep_create(reinterpret_cast<void **>(&ep), 0, &t) == 0);
        assert(seen_plain.cap.max_send_wr == 512);
        free(ep->req); free(ep); qp_map.clear();
    }
    assert(capacity_create_calls == 1 && device.send_cqs->reserved_send_wr == 1024);
    state.qp_depth = 1024;
    ep = nullptr;
    assert(ep_create(reinterpret_cast<void **>(&ep), 0, &t) == 0);
    assert(seen_plain.cap.max_send_wr == 1024);
    assert(capacity_create_calls == 2 && device.send_cq_tail->reserved_send_wr == 1024);
    free(ep->req); free(ep); qp_map.clear();
    release_capacity_cqs(&device);

    // A larger synthetic provider limit retains the original single-CQ topology.
    capacity_create_calls = capacity_destroy_calls = 0; returned_capacity = 65535;
    device.common_device.device_attr.max_cqe = 65536;
    for (int i = 0; i < 53; ++i) {
        assert(get_send_cq(&device, state.qp_depth, &entry) == 0);
    }
    assert(entry->reserved_send_wr == 53 * 1024);
    assert(capacity_create_calls == 1);
    release_capacity_cqs(&device);
}

int main() {
    strcpy(dev.name, "mlx5_mock"); ctx.device = &dev; pd.context = &ctx;
    // Preserve rebase: this switch uses the SAILSHMEM prefix only.
    unsetenv("SAILSHMEM_IBRC_ENABLE_MULTI_PATH"); unsetenv("NVSHMEM_IBRC_ENABLE_MULTI_PATH");
    nvshmemi_options_s options = {};
    assert(nvshmemi_env_options_init(&options) == 0 && !options.IBRC_ENABLE_MULTI_PATH);
    setenv("NVSHMEM_IBRC_ENABLE_MULTI_PATH", "1", 1);
    assert(nvshmemi_env_options_init(&options) == 0 && !options.IBRC_ENABLE_MULTI_PATH);
    setenv("SAILSHMEM_IBRC_ENABLE_MULTI_PATH", "0", 1);
    assert(nvshmemi_env_options_init(&options) == 0 && !options.IBRC_ENABLE_MULTI_PATH);
    setenv("SAILSHMEM_IBRC_ENABLE_MULTI_PATH", "1", 1);
    assert(nvshmemi_env_options_init(&options) == 0 && options.IBRC_ENABLE_MULTI_PATH);

    assert(!mlx5_query_multi_path_support(&ctx, 0));
    assert(mlx5_ftable_init(0, true) == 0);
#ifdef NVSHMEM_USE_MLX5DV
    assert(loader_calls == 1 && mlx5dv_handle);
    assert(!mlx5dv_ftable.mlx5dv_internal_is_supported);
    assert(!mlx5dv_ftable.mlx5dv_internal_get_data_direct_sysfs_path);
    assert(!mlx5dv_ftable.mlx5dv_internal_reg_dmabuf_mr);
#endif
#if defined(NVSHMEM_USE_MLX5DV) && defined(HAVE_MLX5DV_OOO_DP)
    assert(mlx5_query_multi_path_support(&ctx, 0));
    for (query_mode = 1; query_mode <= 3; ++query_mode)
        assert(!mlx5_query_multi_path_support(&ctx, 0));
    query_mode = 0;
    mlx5dv_ftable.mlx5dv_internal_create_qp = nullptr;
    assert(!mlx5_query_multi_path_support(&ctx, 0));
    mlx5dv_ftable.mlx5dv_internal_create_qp = create_dv;

    ibv_qp_init_attr attr = {};
    attr.qp_context = &dev; attr.send_cq = attr.recv_cq = &cq; attr.srq = &srq;
    attr.qp_type = IBV_QPT_RC; attr.sq_sig_all = 1;
    attr.cap = {32, 19, 2, 1, 64};
    assert(mlx5_create_multi_path_qp(&pd, &attr, 0) == &qp);
    assert(seen_ex.qp_context == &dev && seen_ex.sq_sig_all == 1);
    assert(seen_ex.qp_type == IBV_QPT_RC && memcmp(&seen_ex.cap, &attr.cap, sizeof(attr.cap)) == 0);
#else
    assert(!mlx5_query_multi_path_support(&ctx, 0));
    ibv_qp_init_attr attr = {};
    assert(mlx5_create_multi_path_qp(&pd, &attr, 0) == nullptr);
#endif
    for (bool rq : {false, true}) {
        endpoint(false, true, true, rq);
        endpoint(true, false, true, rq);
        endpoint(true, true, false, rq);
        endpoint(true, true, true, rq);
        endpoint(true, true, true, rq, true);
        endpoint(true, true, true, rq, false, true);
        endpoint(true, true, true, rq, true, false, true);
        // EIC always waits, without requiring an MP option or creation hook.
        endpoint(false, false, false, rq, false, false, false, true);
        endpoint(true, false, false, rq, false, false, false, true);
    }
    cq_capacity();
    fail_dv = false;
    assert(mlx5_ftable_init(0, false) == 0);
#ifdef NVSHMEM_USE_MLX5DV
    assert(close_calls == 1 && mlx5dv_ftable.mlx5dv_internal_is_supported);
    loader_fail = 1;
    assert(mlx5_ftable_init(0, false) == 0);
    assert(!mlx5dv_handle && !mlx5dv_ftable.mlx5dv_internal_create_qp);
    assert(!mlx5_query_multi_path_support(&ctx, 0));
#endif
    mlx5_ftable_fini();
    assert(!mlx5dv_handle);
    puts("PASS: IBRC multipath gates, RQ/SRQ, fallback, fatal transitions and Data Direct independence");
}
