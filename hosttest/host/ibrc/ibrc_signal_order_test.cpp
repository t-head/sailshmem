// Run the production AMO and wait routines with controlled CQ progress.
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <infiniband/verbs.h>
#include "device_host_transport/nvshmem_common_transport.h"
#include "device_host_transport/nvshmem_constants.h"
#include "ibrc_nic_ops.h"

enum nvshmemt_ib_wait_predicate_t { NVSHMEMT_IB_COMMON_WAIT_ANY, NVSHMEMT_IB_COMMON_WAIT_TWO,
    NVSHMEMT_IB_COMMON_WAIT_ALL, NVSHMEMT_IB_COMMON_WAIT_NONE };
enum { NVSHMEMX_ERROR_INTERNAL = 3, NVSHMEMX_ERROR_INVALID_VALUE = 2 };
using nvshmemt_ib_common_ep_ptr_t = void *;
struct nvshmemt_ib_common_ep { uint64_t head_op_id, tail_op_id; void *transport; };
static constexpr int IBRC_BUF_SIZE = 128;
static int ibrc_qp_depth = 4, ibrc_rq_depth = 16, ibrc_srq_depth = 32;
#define IBRC_REQUEST_QUEUE_MASK(...) (ibrc_qp_depth - 1)
#define NVSHMEMI_NZ_ERROR_JMP(status, code, label, ...) \
    do { if (status) { status = code; goto label; } } while (0)
#define NVSHMEMT_ERRNO_NZ_ERROR_JMP NVSHMEMI_NZ_ERROR_JMP
#define NVSHMEMI_ERROR_PRINT(...) ((void)0)
#define unlikely(x) (x)
#define NVSHMEMI_ERROR_EXIT(...) std::abort()
#define INFO(...) ((void)0)
#define TRACE(...) ((void)0)

struct ibrc_request { ibv_send_wr sr; ibv_send_wr *bad_sr; ibv_sge sge; };
struct ibrc_atomic_op {
    nvshmemi_amo_t op;
    void *addr, *retaddr;
    uint32_t retrkey;
    uint64_t retflag;
    uint32_t elembytes;
    uint64_t compare, swap_add;
};
struct ibrc_ep {
    nvshmemt_ib_common_ep common_ep;
    ibv_qp *qp;
    ibrc_request *req;
    bool sync_signal_requires_quiet;
    uint64_t ep_atomics_issued, ep_atomics_acked;
};
struct options_t { bool IBRC_USE_FIRST_PROXY_EP; int IB_NUM_RC_PER_DEVICE; };
struct nvshmem_transport;
struct progress_table { int (*progress)(nvshmem_transport *); int (*progress_recv)(nvshmem_transport *, nvshmemt_ib_wait_predicate_t); };
struct transport_ibrc_state_t {
    ibrc_ep **ep;
    options_t *options;
    int ep_count, proxy_ep_base, proxy_ep_num, log_level;
    int qp_depth; progress_table *ib_transport_ftable;
    int proxy_qp_num, cur_proxy_qp_index, host_ep_index, cur_default_qp_index,
        cur_any_qp_index, next_qp_index;
};
using nvshmemt_ib_common_state_t = transport_ibrc_state_t *;
struct nvshmem_transport { void *state, *egm_map; int n_pes; };
using nvshmem_transport_t = nvshmem_transport *;
struct amo_verb_t { nvshmemi_amo_t desc; bool is_float = false; };
struct amo_memdesc_t {
    struct { void *ptr, *handle; } remote_memdesc;
    void *retptr;
    uint64_t retflag, val, cmp;
};
struct amo_bytesdesc_t { size_t elembytes; };
struct nvshmemt_ib_common_mem_handle { uint32_t rkey; };
struct ibrc_mem_handle_info_t { void *ptr; ibv_mr *mr; };
static ibrc_request requests[2][4];
static ibrc_ep endpoints[2];
static ibrc_ep *ep_ptrs[] = {&endpoints[0], &endpoints[1]};
static options_t options;
static transport_ibrc_state_t state = {ep_ptrs, &options, 2, 0, 2, 0, 4, nullptr, 2, 0, 0, 2, 0, 2};
static nvshmem_transport transport = {&state, nullptr, 1};
static ibrc_nic_ops ops;
const ibrc_nic_ops *ibrc_ops = &ops;
static ibv_qp qps[2];
static ibv_mr dummy_mr;
static uint64_t dummy_value, target;
static ibrc_mem_handle_info_t dummy = {&dummy_value, &dummy_mr};
static ibrc_mem_handle_info_t *dummy_local_mem = &dummy;
static int use_ib_native_atomics = 1;
static bool use_cpu_atomics = false;
static bool use_gdrcopy, is_egm, mock_egm, ibrc_use_rq = true;
static uint64_t atomics_issued, atomics_acked, connected_qp_count;
static int post_calls, poll_calls;
static nvshmemi_amo_t submitted_op;
static bool fail_poll, fail_post;
static std::deque<int> completions;
static bool check_egm(void *, void *) { return mock_egm; }
static ibrc_mem_handle_info_t *get_mem_handle_info(nvshmem_transport *, void *) { return &dummy; }

static int progress_send(transport_ibrc_state_t *) {
    ++poll_calls;
    if (fail_poll) return 1;
    // One controlled CQE at a time, preserving outstanding work on other QPs.
    int index = 0;
    if (!completions.empty()) {
        index = completions.front();
        completions.pop_front();
    }
    assert(endpoints[index].common_ep.tail_op_id < endpoints[index].common_ep.head_op_id);
    ++endpoints[index].common_ep.tail_op_id;
    return 0;
}
static int progress_recv(nvshmem_transport_t, transport_ibrc_state_t *) { return 0; }
static int post(ibv_qp *qp, ibv_send_wr *wr, ibv_send_wr **bad) {
    const int i = qp == &qps[0] ? 0 : 1;
    ++post_calls;
    // This detects missing/pre-to-post moved waits, including when another QP's
    // completion is observed first on a shared CQ.
    if ((wr->opcode == IBV_WR_RDMA_WRITE || wr->opcode == IBV_WR_SEND_WITH_INV) &&
        submitted_op == NVSHMEMI_AMO_SIGNAL &&
        endpoints[i].sync_signal_requires_quiet)
        assert(endpoints[i].common_ep.tail_op_id == endpoints[i].common_ep.head_op_id);
    if (fail_post) { *bad = wr; return 1; }
    if (wr->opcode == IBV_WR_RDMA_WRITE)
        assert(wr->send_flags == (IBV_SEND_INLINE | IBV_SEND_SIGNALED));
    return 0;
}
#define ibv_post_send post
static int progress(nvshmem_transport *) { return progress_send(&state); }
static progress_table progress_ops = {progress, nullptr};
void *nvshmemt_ib_common_get_ep_from_qp_index(nvshmem_transport *, int, int);
int nvshmemt_ib_common_check_poll_avail(nvshmem_transport_t, void *, nvshmemt_ib_wait_predicate_t);
int nvshmemt_ibrc_amo(nvshmem_transport *, int, void *, amo_verb_t, amo_memdesc_t *,
                      amo_bytesdesc_t, int);
static void troce_prepare_signal_set_wr(ibv_send_wr *, ibv_sge *, uint64_t, uint32_t,
                                        const uint64_t *, size_t);
static void reset() {
    state.ib_transport_ftable = &progress_ops;
    state.cur_proxy_qp_index = 0;
    memset(endpoints, 0, sizeof(endpoints));
    memset(requests, 0, sizeof(requests));
    for (int i = 0; i < 2; ++i) {
        endpoints[i].qp = &qps[i]; endpoints[i].req = requests[i];
        endpoints[i].common_ep.transport = &transport;
    }
    ops = {}; options = {}; use_ib_native_atomics = 1;
    use_gdrcopy = is_egm = mock_egm = false;
    fail_poll = fail_post = false;
    post_calls = poll_calls = 0;
    atomics_issued = atomics_acked = connected_qp_count = 0;
    completions.clear();
}
static int submit(nvshmemi_amo_t op = NVSHMEMI_AMO_SIGNAL, int ep = -1,
                  size_t bytes = sizeof(target)) {
    nvshmemt_ib_common_mem_handle handle = {123};
    amo_memdesc_t remote = {{&target, &handle}, nullptr, 0, 7, 0};
    submitted_op = op;
    return nvshmemt_ibrc_amo(&transport, 0, nullptr, {op}, &remote, {bytes}, ep == -2 ? NVSHMEMX_QP_HOST : NVSHMEMI_QP_PROXY_EP_ENCODE(ep < 0 ? 0 : ep));
}

// Compile the production helpers to verify which opcode enters the transport.
#define __device__
#define NVSHMEMI_DEVICE_ALWAYS_INLINE
static constexpr int NVSHMEMI_JOB_GPU_LDST = 0;
static uintptr_t peer_bases[1];
static struct {
    uintptr_t *peer_heap_base_p2p;
    void *heap_base;
    int job_connectivity;
} nvshmemi_device_state_d = {peer_bases, nullptr, 1};
static bool nvshmemi_peer_reachable(const void *ptr) { return ptr != nullptr; }
static bool nvshmemi_use_ldst_path() { return nvshmemi_device_state_d.job_connectivity == NVSHMEMI_JOB_GPU_LDST; }
static void *sailshmemi_peer_heap_base_p2p(int pe) {
    return reinterpret_cast<void *>(nvshmemi_device_state_d.peer_heap_base_p2p[pe]);
}
template <typename T> void nvshmemi_transfer_amo_nonfetch(void *, T, int pe, nvshmemi_amo_t op) {
    assert(pe == 0);
    assert(submit(op, -1, sizeof(T)) == 0);
    assert(requests[0][(endpoints[0].common_ep.head_op_id - 1) & IBRC_REQUEST_QUEUE_MASK(&state)].sge.length == sizeof(T));
}
template <typename T> void nvshmemi_signal(T *, T, int);
template <typename T> void nvshmemi_signal_for_barrier(T *, T, int);
template <typename T> static void test_signal_helpers() {
    T local = 0, remote = 0;
    peer_bases[0] = 0;
    nvshmemi_device_state_d.heap_base = &local;
    nvshmemi_device_state_d.job_connectivity = 1;
    reset(); endpoints[0].sync_signal_requires_quiet = true;
    nvshmemi_signal_for_barrier(&local, T(1), 0);
    nvshmemi_signal_for_barrier(&local, T(2), 0);
    assert(submitted_op == NVSHMEMI_AMO_SIGNAL && post_calls == 2 && poll_calls == 1);
    reset(); endpoints[0].sync_signal_requires_quiet = true;
    nvshmemi_signal(&local, T(1), 0);
    nvshmemi_signal(&local, T(2), 0);
    assert(submitted_op == NVSHMEMI_AMO_SIGNAL && post_calls == 2 && poll_calls == 1);
    peer_bases[0] = reinterpret_cast<uintptr_t>(&remote);
    // Internal collectives still use IB when the job has non-P2P peers.
    nvshmemi_signal_for_barrier(&local, T(3), 0);
    assert(post_calls == 3 && poll_calls == 2 && remote == 0);
    nvshmemi_signal(&local, T(4), 0);
    assert(remote == 4 && post_calls == 3);
    nvshmemi_device_state_d.job_connectivity = NVSHMEMI_JOB_GPU_LDST;
    nvshmemi_signal_for_barrier(&local, T(5), 0);
    assert(remote == 5 && post_calls == 3);
}
int main() {
    // Use the production selector: HOST rotates, encoded EP 0 never rotates.
    reset();
    assert(submit(NVSHMEMI_AMO_SIGNAL_SET, -2) == 0);
    assert(submit(NVSHMEMI_AMO_SIGNAL_SET, -2) == 0);
    assert(endpoints[0].common_ep.head_op_id == 1 && endpoints[1].common_ep.head_op_id == 1);
    reset(); ops.force_first_proxy_ep = true; options.IBRC_USE_FIRST_PROXY_EP = true;
    state.cur_proxy_qp_index = 1;
    assert(submit(NVSHMEMI_AMO_SIGNAL_SET, -2) == 0);
    assert(submit(NVSHMEMI_AMO_SIGNAL_SET, 1) == 0);
    assert(endpoints[0].common_ep.head_op_id == 2 && endpoints[1].common_ep.head_op_id == 0);
    assert(state.cur_proxy_qp_index == 1);
    options.IBRC_USE_FIRST_PROXY_EP = false;
    assert(submit(NVSHMEMI_AMO_SIGNAL_SET, 1) == 0);
    assert(endpoints[1].common_ep.head_op_id == 1);

    test_signal_helpers<int>();
    test_signal_helpers<long>();
    test_signal_helpers<uint64_t>();
    reset(); endpoints[0].sync_signal_requires_quiet = true;
    assert(submit() == 0 && post_calls == 1 && poll_calls == 0);
    assert(endpoints[0].common_ep.head_op_id == 1 && endpoints[0].common_ep.tail_op_id == 0); // async return
    endpoints[1].common_ep.head_op_id = 1; completions = {1, 0};
    assert(submit() == 0 && poll_calls == 2);
    assert(endpoints[0].common_ep.head_op_id == 2 && endpoints[0].common_ep.tail_op_id == 1);
    // Waiting on EP 0 must not require EP 1 to drain.
    endpoints[1].common_ep.head_op_id = 2; completions = {0};
    assert(submit() == 0 && poll_calls == 3);
    assert(endpoints[1].common_ep.tail_op_id == 1 && endpoints[0].common_ep.tail_op_id == 2);
    // EP 1 can submit after waiting for its own completion.
    endpoints[1].sync_signal_requires_quiet = true; completions = {1};
    assert(submit(NVSHMEMI_AMO_SIGNAL, 1) == 0 && poll_calls == 4);
    assert(endpoints[1].common_ep.head_op_id == 3 && endpoints[0].common_ep.tail_op_id == 2);
    fail_poll = true;
    assert(submit() != 0 && post_calls == 4 && endpoints[0].common_ep.head_op_id == 3);

    // The wait covers all preceding work, even when there is still SQ capacity.
    reset(); endpoints[0].sync_signal_requires_quiet = true;
    endpoints[0].common_ep.head_op_id = 2;
    assert(submit() == 0 && poll_calls == 2);
    assert(endpoints[0].common_ep.tail_op_id == 2 && endpoints[0].common_ep.head_op_id == 3);
    fail_post = true;
    assert(submit() != 0 && post_calls == 2 && endpoints[0].common_ep.head_op_id == 3);
    assert(endpoints[0].common_ep.tail_op_id == 3);

    // Public signal SET does not wait, including after an internal notification.
    reset(); endpoints[0].sync_signal_requires_quiet = true;
    assert(submit() == 0);
    assert(submit(NVSHMEMI_AMO_SIGNAL_SET) == 0 && poll_calls == 0);
    assert(submit(NVSHMEMI_AMO_SIGNAL_SET) == 0 && poll_calls == 0);
    assert(endpoints[0].common_ep.head_op_id == 3 && endpoints[0].common_ep.tail_op_id == 0);

    reset(); endpoints[0].sync_signal_requires_quiet = true;
    assert(submit() == 0);
    assert(submit(NVSHMEMI_AMO_SIGNAL_ADD) == 0 && poll_calls == 0); // ADD unchanged
    assert(requests[0][1].sr.opcode == IBV_WR_ATOMIC_FETCH_AND_ADD);
    reset();
    assert(submit() == 0 && submit() == 0 && poll_calls == 0); // ordinary RC
    reset(); endpoints[0].sync_signal_requires_quiet = true;
    for (int i = 0; i < 12; ++i) assert(submit() == 0); // request-ring wrap
    assert(poll_calls == 11 && endpoints[0].common_ep.head_op_id == 12 && endpoints[0].common_ep.tail_op_id == 11);

    // Preserve the provider's flush-write encoding for both signal opcodes and widths.
    for (auto op : {NVSHMEMI_AMO_SIGNAL, NVSHMEMI_AMO_SIGNAL_SET}) {
        for (size_t bytes : {size_t(4), size_t(8)}) {
            reset(); ops.prepare_signal_set_wr = troce_prepare_signal_set_wr;
            assert(submit(op, -1, bytes) == 0 && submit(op, -1, bytes) == 0);
            assert(post_calls == 2 && poll_calls == 0);
            const auto &req = requests[0][1];
            assert(req.sr.opcode == IBV_WR_SEND_WITH_INV);
            assert(req.sr.send_flags == (IBV_SEND_INLINE | IBV_SEND_SIGNALED));
            assert(req.sr.invalidate_rkey == 0);
            assert(req.sr.wr.rdma.remote_addr == reinterpret_cast<uint64_t>(&target));
            assert(req.sr.wr.rdma.rkey == 123 && req.sge.length == bytes && req.sge.lkey == 0);
        }
    }
    // A provider override must not bypass the selected endpoint's ordering policy.
    reset(); ops.prepare_signal_set_wr = troce_prepare_signal_set_wr;
    endpoints[0].sync_signal_requires_quiet = true;
    endpoints[0].common_ep.head_op_id = 1;
    assert(submit() == 0 && poll_calls == 1 && post_calls == 1);
    assert(endpoints[0].common_ep.head_op_id == 2 && endpoints[0].common_ep.tail_op_id == 1);
    assert(requests[0][1].sr.opcode == IBV_WR_SEND_WITH_INV);
    assert(submit(NVSHMEMI_AMO_SIGNAL_SET) == 0 && poll_calls == 1);
    fail_poll = true;
    assert(submit() != 0 && post_calls == 2 && endpoints[0].common_ep.head_op_id == 3);
#ifdef NVSHMEM_USE_GDRCOPY
    for (int native : {0, 1}) {
        reset(); use_gdrcopy = true; use_ib_native_atomics = native;
        endpoints[0].sync_signal_requires_quiet = true;
        assert(submit() == 0 && submit() == 0 && post_calls == 2 && poll_calls == 0);
        assert(requests[0][0].sr.opcode == IBV_WR_SEND && atomics_issued == 2);
    }
    reset(); use_gdrcopy = true; mock_egm = true; endpoints[0].sync_signal_requires_quiet = true;
    assert(submit() == 0 && submit() == 0 && poll_calls == 1 && atomics_issued == 0);
    assert(requests[0][0].sr.opcode == IBV_WR_RDMA_WRITE);
#endif
    puts("PASS: collective-only ordering, helper routing, async return, per-QP progress and CQ/post errors");
}
