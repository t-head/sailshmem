#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <climits>
#include <initializer_list>
#include "device_host_transport/nvshmem_constants.h"
#include "non_abi/nvshmemx_error.h"
struct options_t {
    bool IBRC_USE_FIRST_PROXY_EP;
    bool IBRC_PROXY_DISABLE_FENCE;
    int IB_NUM_RC_PER_DEVICE;
};
struct state_t { options_t *options; int proxy_qp_num; int next_qp_index; };
using nvshmemt_ib_common_state_t = state_t *;
struct nvshmem_transport;
using nvshmem_transport_t = nvshmem_transport *;
struct nvshmem_transport {
    void *state;
    int attr;
    struct { int (*fence)(nvshmem_transport_t, int, int, int); } host_ops;
    int n_pes;
};
using transport_t = nvshmem_transport;
struct nvshmemi_state_t { int npes; int mype; };
struct proxy_state_t { nvshmemi_state_t *nvshmemi_state; nvshmem_transport_t *transport; };
struct proxy_channel_t { int processed; };
static void proxy_update_processed(proxy_channel_t *ch, int bytes) { ch->processed += bytes; }
#define unlikely(x) (x)
static int generic_calls, generic_qp[2], generic_multi[2];
static int record_fence(nvshmem_transport_t, int pe, int qp, int multi) {
    assert(pe == 1 && generic_calls < 2);
    generic_qp[generic_calls] = qp; generic_multi[generic_calls++] = multi;
    return 0;
}
inline int process_channel_fence(proxy_state_t *, proxy_channel_t *);
static int ibrc_get_transport_attr(nvshmemt_ib_common_state_t);
struct ops_t { bool force_first_proxy_ep; bool proxy_fence_requires_quiet; };
static ops_t ops;
static ops_t *ibrc_ops = &ops;
static int quiet_qp, fence_qp, quiet_calls, fence_calls, forwarded_multi;
static int quiet_result = 19;
static int nvshmemt_ib_common_quiet(nvshmem_transport_t, int, int qp) {
    quiet_qp = qp; ++quiet_calls; return quiet_result;
}
static int nvshmemt_ib_common_fence(nvshmem_transport_t, int, int qp, int multi) {
    fence_qp = qp; ++fence_calls; forwarded_multi = multi; return 23;
}
static int ibrc_resolve_qp_index(nvshmemt_ib_common_state_t, int);
static int nvshmemt_ibrc_quiet(nvshmem_transport_t, int, int);
static int nvshmemt_ibrc_fence(nvshmem_transport_t, int, int, int);
int nvshmemt_ib_common_fence_actual(nvshmem_transport_t, int, int, int);
int main() {
    options_t options{}; state_t state{&options, 12, 24};
    transport_t t{&state, 0, {record_fence}, 2};
    const int legacy[] = {NVSHMEMX_QP_DEFAULT, NVSHMEMX_QP_HOST,
                          NVSHMEMI_QP_PROXY_EP_ENCODE(0), NVSHMEMI_QP_PROXY_EP_ENCODE(3)};
    for (bool eic : {false, true}) for (bool enabled : {false, true})
    for (bool disable_fence : {false, true}) {
        ops = {eic, eic}; options.IBRC_USE_FIRST_PROXY_EP = enabled;
        options.IBRC_PROXY_DISABLE_FENCE = disable_fence;
        t.attr = ibrc_get_transport_attr(&state);
        assert(t.attr & NVSHMEM_TRANSPORT_ATTR_CONNECTED);
        assert(bool(t.attr & NVSHMEM_TRANSPORT_ATTR_SKIP_PROXY_POOL_FENCE) ==
               (disable_fence && !eic));
        // Generic fence must order both pools by default, even one QP per pool.
        // Only IBRC's explicit opt-out uses DEFAULT's transport QP-count policy.
        nvshmemi_state_t host_state{2, 0};
        nvshmem_transport_t transports[] = {nullptr, &t};
        proxy_state_t proxy{&host_state, transports}; proxy_channel_t ch{};
        generic_calls = 0;
        assert(process_channel_fence(&proxy, &ch) == 0);
        assert(ch.processed == CHANNEL_ENTRY_BYTES && generic_calls == 2);
        assert(generic_qp[0] == NVSHMEMX_QP_DEFAULT &&
               generic_multi[0] == (disable_fence && !eic ? 0 : 1));
        assert(generic_qp[1] == NVSHMEMX_QP_HOST &&
               generic_multi[1] == (disable_fence && !eic ? 0 : 1));
        // Exercise the production common-fence decision, including the measured
        // DeepEP RC=12 configuration. Only a single DEFAULT QP can skip quiet.
        quiet_result = 0;
        for (int default_qps : {1, 12}) {
            options.IB_NUM_RC_PER_DEVICE = default_qps;
            for (int pool = 0; pool < 2; ++pool) {
                quiet_calls = 0;
                assert(nvshmemt_ib_common_fence_actual(&t, 1, generic_qp[pool],
                                                      generic_multi[pool]) == 0);
                const bool expected_quiet = generic_multi[pool] ||
                    (pool == 0 ? default_qps > 1 : !disable_fence);
                assert(quiet_calls == int(expected_quiet));
                if (expected_quiet) assert(quiet_qp == generic_qp[pool]);
            }
        }
        quiet_result = 19;
        // A transport without IBRC's capability retains both is_multi=1 calls,
        // even when the test options contain DISABLE_FENCE=1.
        const int ibrc_attr = t.attr;
        t.attr = NVSHMEM_TRANSPORT_ATTR_CONNECTED;
        generic_calls = 0;
        assert(process_channel_fence(&proxy, &ch) == 0);
        assert(generic_calls == 2 && generic_multi[0] == 1 && generic_multi[1] == 1);
        t.attr = ibrc_attr;
        for (int qp : legacy) {
            const int expected = eic && enabled ? NVSHMEMI_QP_PROXY_EP_ENCODE(0) : qp;
            assert(ibrc_resolve_qp_index(&state, qp) == expected);
            assert(nvshmemt_ibrc_quiet(&t, 1, qp) == 19 && quiet_qp == expected);
            for (int multi : {0, 1}) {
                quiet_calls = fence_calls = 0;
                const int rc = nvshmemt_ibrc_fence(&t, 1, qp, multi);
                if (eic) assert(rc == 19 && quiet_calls == 1 && fence_calls == 0 && quiet_qp == expected);
                else assert(rc == 23 && quiet_calls == 0 && fence_calls == 1 &&
                            fence_qp == qp && forwarded_multi == multi);
            }
        }
        // Real dynamic handles and ALL/ANY must keep the rebase contract.
        for (int qp : {8, 16, 32, int(NVSHMEMX_QP_ALL)}) {
            assert(ibrc_resolve_qp_index(&state, qp) == qp);
            assert(nvshmemt_ibrc_quiet(&t, 1, qp) == 19 && quiet_qp == qp);
            for (int multi : {0, 1}) {
                quiet_calls = fence_calls = 0;
                assert(nvshmemt_ibrc_fence(&t, 1, qp, multi) == 23);
                assert(quiet_calls == 0 && fence_calls == 1 && fence_qp == qp && forwarded_multi == multi);
            }
        }
    }
    puts("PASS: IBRC opt-out DEFAULT QP counts 1/12, HOST policy, non-opt-out transport isolation, EIC override, first-proxy routing, explicit multi-QP fence and quiet");
}
