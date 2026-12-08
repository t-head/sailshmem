#include <cassert>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

struct transport { int n_pes; void *state = nullptr; };
using nvshmem_transport_t = transport *;
struct test_options { bool RQ_TOTAL_BUFF_DEPTH_provided; int IBRC_PROXY_EP_NUM = 1; int IB_NUM_RC_PER_DEVICE = 1; };
struct transport_ibrc_state_t {
    test_options *options;
    int log_level;
    void **ep;
    void *cst_ep = nullptr;
    int selected_dev_id = -1;
};
using nvshmemt_ib_common_state_t = transport_ibrc_state_t *;
struct ibrc_buf_t { char data[64]; };
static bool ibrc_use_rq = true;
static int ibrc_rq_depth = 16;
static ibrc_buf_t *bpool = nullptr;
static size_t bpool_size = 0;
static std::vector<void *> bpool_free;
static bool fail_alloc = false;
enum { NVSHMEMX_ERROR_INVALID_VALUE = 2, NVSHMEMX_ERROR_OUT_OF_MEMORY = 3 };
#define NVSHMEMI_ERROR_JMP(status, code, label, ...) do { status = code; goto label; } while (0)
#define NVSHMEMI_NZ_ERROR_JMP(status, code, label, ...) do { if (status) { status = code; goto label; } } while (0)
#define INFO(...) ((void)0)
static int nvshmemi_ib_malloc(void **ptr, size_t bytes, int) {
    if (fail_alloc) return 1;
    *ptr = malloc(bytes);
    return *ptr ? 0 : 1;
}
static int ensure_rq_buffer_pool_capacity(nvshmem_transport_t, transport_ibrc_state_t *, int);
enum { NIC_PROVIDER_EIC = 3, NIC_PROVIDER_MLX5 = 1, NIC_PROVIDER_TROCE = 4 };
static struct { bool preallocate_initial_rq; } provider_ops;
static auto *ibrc_ops = &provider_ops;
static int connect_calls, forwarded_qps;
static int *forwarded_handles;
static int connect_status = 19;
static int cst_calls, cst_device = -1;
static void *data_ep;
static int cst_ep_token;
static int nvshmemt_ib_common_connect_endpoints(nvshmem_transport_t t, int *dev_ids, int num_devs,
                                               int *handles, int num_qps) {
    ++connect_calls;
    forwarded_handles = handles;
    forwarded_qps = num_qps;
    if (connect_status) return connect_status;
    auto *state = static_cast<transport_ibrc_state_t *>(t->state);
    if (!state->ep) {
        assert(dev_ids && num_devs > 0);
        state->selected_dev_id = dev_ids[0];
        state->ep = &data_ep;
    }
    return 0;
}
static int nvshmemt_ib_common_setup_cst_loopback(int dev_id, nvshmem_transport_t t) {
    auto *state = static_cast<transport_ibrc_state_t *>(t->state);
    assert(state->ep && !state->cst_ep);
    ++cst_calls;
    cst_device = dev_id;
    state->cst_ep = &cst_ep_token;
    return 0;
}
static int ibrc_connect_endpoints(nvshmem_transport_t, int *, int, int *, int);
static void reset_pool() {
    free(bpool);
    bpool = nullptr;
    bpool_size = 0;
    bpool_free.clear();
}
int main() {
    test_options config = {false};
    transport_ibrc_state_t state = {&config, 0, nullptr};
    for (int npes : {1, 2, 16, 32}) {
        for (int eps : {1, 2, 4}) {
            for (int depth : {1, 16, 1024}) {
                reset_pool();
                transport t = {npes};
                ibrc_rq_depth = depth;
                assert(ensure_rq_buffer_pool_capacity(&t, &state, eps) == 0);
                size_t required = (size_t(npes) * eps + 1) * depth;
                assert(bpool_size == required + 1); // includes self, CST, one spare
                assert(bpool_free.size() == bpool_size);
                assert(bpool_free.front() == bpool);
                assert(bpool_free.back() == bpool + bpool_size - 1);
                auto *old = bpool;
                assert(ensure_rq_buffer_pool_capacity(&t, &state, eps) == 0);
                assert(bpool == old);
            }
        }
    }
    // A registered pool must not be moved while existing QPs refer to it.
    reset_pool();
    transport dynamic = {2};
    void *existing = nullptr;
    state.ep = &existing;
    assert(ensure_rq_buffer_pool_capacity(&dynamic, &state, 2) == NVSHMEMX_ERROR_INVALID_VALUE);
    state.ep = nullptr;
    transport t = {32};
    ibrc_rq_depth = 1024;
    config.RQ_TOTAL_BUFF_DEPTH_provided = true;
    assert(ensure_rq_buffer_pool_capacity(&t, &state, 2) == NVSHMEMX_ERROR_INVALID_VALUE);
    assert(!bpool && bpool_free.empty());
    config.RQ_TOTAL_BUFF_DEPTH_provided = false;
    fail_alloc = true;
    assert(ensure_rq_buffer_pool_capacity(&t, &state, 2) == NVSHMEMX_ERROR_OUT_OF_MEMORY);
    assert(!bpool && bpool_free.empty());
    fail_alloc = false;
    assert(ensure_rq_buffer_pool_capacity(nullptr, &state, 2) == NVSHMEMX_ERROR_INVALID_VALUE);
    t.n_pes = 0;
    assert(ensure_rq_buffer_pool_capacity(&t, &state, 2) == NVSHMEMX_ERROR_INVALID_VALUE);
    t.n_pes = 32;
    assert(ensure_rq_buffer_pool_capacity(&t, &state, 0) == NVSHMEMX_ERROR_INVALID_VALUE);
    t.n_pes = INT_MAX;
    ibrc_rq_depth = INT_MAX;
    assert(ensure_rq_buffer_pool_capacity(&t, &state, INT_MAX) == NVSHMEMX_ERROR_INVALID_VALUE);
    ibrc_use_rq = false;
    assert(ensure_rq_buffer_pool_capacity(nullptr, &state, 0) == 0);
    // Non-EIC and existing dynamic QPs must retain rebase's connect contract,
    // including user-selected small pools and unchanged explicit handle outputs.
    ibrc_use_rq = true;
    ibrc_rq_depth = 16;
    reset_pool();
    t = {2, &state};
    int handles[3] = {};
    config.RQ_TOTAL_BUFF_DEPTH_provided = true;
    for (int provider : {NIC_PROVIDER_MLX5, NIC_PROVIDER_TROCE, NIC_PROVIDER_EIC}) {
        provider_ops.preallocate_initial_rq = provider == NIC_PROVIDER_EIC;
        state.ep = provider == NIC_PROVIDER_EIC ? &existing : nullptr;
        connect_calls = 0;
        assert(ibrc_connect_endpoints(&t, nullptr, 0, handles, 3) == 19);
        assert(connect_calls == 1 && forwarded_handles == handles && forwarded_qps == 3);
        assert(!bpool && bpool_size == 0);
    }
    state.ep = nullptr;
    connect_calls = 0;
    assert(ibrc_connect_endpoints(&t, nullptr, 0, handles, 3) == NVSHMEMX_ERROR_INVALID_VALUE);
    assert(connect_calls == 0);
    config.RQ_TOTAL_BUFF_DEPTH_provided = false;
    assert(ibrc_connect_endpoints(&t, nullptr, 0, handles, 3) == 19);
    assert(connect_calls == 1 && bpool_size == (2 * 4 + 1) * 16 + 1);
    reset_pool();
    puts("PASS: IBRC RQ self/CST capacity, reuse, explicit limits, allocation failure and overflow");

    // A failed data connection must propagate its error without attempting CST setup.
    provider_ops.preallocate_initial_rq = false;
    int device = 3;
    connect_calls = 0;
    assert(ibrc_connect_endpoints(&t, &device, 1, nullptr, 0) == connect_status);
    assert(connect_calls == 1 && cst_calls == 0 && !state.cst_ep);

    // The initial connection selects the device before creating the single CST endpoint.
    connect_status = 0;
    assert(ibrc_connect_endpoints(&t, &device, 1, nullptr, 0) == 0);
    assert(connect_calls == 2 && cst_calls == 1 && cst_device == device);
    assert(state.cst_ep == &cst_ep_token);

    // Appending QPs on the same transport forwards the request and reuses that endpoint.
    assert(ibrc_connect_endpoints(&t, nullptr, 0, handles, 3) == 0);
    assert(connect_calls == 3 && forwarded_handles == handles && forwarded_qps == 3);
    assert(cst_calls == 1 && state.cst_ep == &cst_ep_token);
    puts("PASS: IBRC connect failure, initial CST setup and reuse when appending QPs");
}
