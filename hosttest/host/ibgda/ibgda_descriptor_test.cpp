/* Real descriptor headers and EIC/tRoCE QP transition setup; no GPU or live verbs calls. */
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <infiniband/verbs.h>

#include "device_host_transport/nvshmem_common_ibgda.h"
#include "non_abi/device/pt-to-pt/eic_dev.h"
#include "ibgda_mtu.h"

static_assert(FIC2_SOE_WR_WRITE_BARRIER == 0x9, "Keep the EIC wire opcode unchanged");
static_assert(FIC2_SOE_WC_WRITE_BARRIER == 0x9, "Keep the EIC completion opcode unchanged");
// Use rebase descriptor definitions and their production sizeof/offsetof assertions.

#define NVSHMEMI_WARN_PRINT(...) ((void)0)
#define NVSHMEMI_NZ_ERROR_JMP(status, err, label, ...) \
    do {                                               \
        if ((status) != 0) {                           \
            if (false) fprintf(stderr, __VA_ARGS__);   \
            (status) = (err);                          \
            goto label;                                \
        }                                              \
    } while (0)
#define NVSHMEMT_ERRNO_NZ_ERROR_JMP(status, err, label, ...) \
    do {                                                     \
        if ((status) != 0) {                                 \
            if (false) fprintf(stderr, __VA_ARGS__);         \
            (status) = (err);                                \
            goto label;                                      \
        }                                                    \
    } while (0)
#define NVSHMEMX_SUCCESS 0
enum {
    NVSHMEMX_ERROR_INVALID_VALUE = 1,
    NVSHMEMX_ERROR_NOT_SUPPORTED = 2,
    NVSHMEMX_ERROR_INTERNAL = 3,
};
struct nvshmemi_options_s {
    int IB_TRAFFIC_CLASS;
    int IB_TIMEOUT;
    int IB_RETRY_CNT;
    int IB_PKEY_INDEX;
};
struct nvshmemt_ibgda_state_t {
    struct {
        nvshmemi_options_s *options;
    } common;
};
// Intentionally provide no context/query callback: RTR must consume the GID
// selection made during device initialization without refreshing it.
struct ibgda_device {
    struct {
        ibv_device *dev;
        struct {
            int local_gid_index;
        } gid_info[2];
        ibv_device_attr device_attr;
        ibv_port_attr port_attr[2];
    } common_device;
};
struct ibgda_ep {
    ibv_qp *ib_qp;
    ibv_qp *troce_qp;
    uint32_t qpn;
    int portid;
};
struct ibgda_rc_handle {
    uint32_t qpn;
    uint64_t spn, iid;
    uint32_t mtu;
};
static ibv_qp_attr captured;
static int captured_mask;
static ibv_qp *expected_qp;
static int calls, modify_result;
static int modify_qp(ibv_qp *qp, ibv_qp_attr *attr, int mask) {
    assert(qp == expected_qp);
    ++calls;
    captured = *attr;
    captured_mask = mask;
    return modify_result;
}
static struct {
    int (*modify_qp)(ibv_qp *, ibv_qp_attr *, int);
} ftable = {modify_qp};
static int ibgda_eic_qp_rst2init(nvshmemt_ibgda_state_t *, ibgda_ep *, const ibgda_device *, int);
static int ibgda_eic_rc_init2rtr(nvshmemt_ibgda_state_t *, ibgda_ep *, const ibgda_device *, int,
                                 const ibgda_rc_handle *);
static int ibgda_eic_qp_rtr2rts(nvshmemt_ibgda_state_t *, ibgda_ep *, const ibgda_device *);
static int ibgda_troce_qp_rst2init(nvshmemt_ibgda_state_t *, ibgda_ep *, const ibgda_device *, int);
static int ibgda_troce_qp_rtr2rts(nvshmemt_ibgda_state_t *, ibgda_ep *, const ibgda_device *);

static void check_qp_transitions(
    int (*rst2init_fn)(nvshmemt_ibgda_state_t *, ibgda_ep *, const ibgda_device *, int),
    int (*rtr2rts_fn)(nvshmemt_ibgda_state_t *, ibgda_ep *, const ibgda_device *),
    unsigned int expected_access_flags, ibv_qp *target_qp, ibgda_ep *ep, ibgda_device *device,
    nvshmemi_options_s *options, nvshmemt_ibgda_state_t *state) {
    constexpr int kInitMask =
        IBV_QP_STATE | IBV_QP_PKEY_INDEX | IBV_QP_PORT | IBV_QP_ACCESS_FLAGS;
    constexpr int kRtsMask = IBV_QP_STATE | IBV_QP_TIMEOUT | IBV_QP_RETRY_CNT | IBV_QP_RNR_RETRY |
                             IBV_QP_SQ_PSN | IBV_QP_MAX_QP_RD_ATOMIC;

    expected_qp = target_qp;
    modify_result = 0;

    // RESET -> INIT on Ethernet/RoCE keeps pkey_index=0 even if pkey_tbl_len==0.
    device->common_device.port_attr[0].link_layer = IBV_LINK_LAYER_ETHERNET;
    device->common_device.port_attr[0].pkey_tbl_len = 0;
    for (int configured_pkey : {0, 2, -1}) {
        options->IB_PKEY_INDEX = configured_pkey;
        ep->portid = 0;
        calls = 0;
        captured = {};
        captured_mask = 0;
        assert(rst2init_fn(state, ep, device, 1) == NVSHMEMX_SUCCESS);
        assert(calls == 1 && captured_mask == kInitMask);
        assert(captured.qp_state == IBV_QPS_INIT && captured.port_num == 1);
        assert(captured.pkey_index == 0);
        assert(captured.qp_access_flags == expected_access_flags);
        assert(ep->portid == 1);
    }

    // RESET -> INIT on InfiniBand validates and forwards IB_PKEY_INDEX.
    device->common_device.port_attr[1].link_layer = IBV_LINK_LAYER_INFINIBAND;
    device->common_device.port_attr[1].pkey_tbl_len = 4;
    options->IB_PKEY_INDEX = 2;
    ep->portid = 0;
    calls = 0;
    captured = {};
    captured_mask = 0;
    assert(rst2init_fn(state, ep, device, 2) == NVSHMEMX_SUCCESS);
    assert(calls == 1 && captured_mask == kInitMask);
    assert(captured.qp_state == IBV_QPS_INIT && captured.port_num == 2);
    assert(captured.pkey_index == 2);
    assert(captured.qp_access_flags == expected_access_flags);
    assert(ep->portid == 2);

    // Out-of-range InfiniBand P_Key indices must fail before modify_qp.
    for (int bad_pkey : {-1, 4}) {
        options->IB_PKEY_INDEX = bad_pkey;
        ep->portid = 1;
        calls = 0;
        assert(rst2init_fn(state, ep, device, 2) == NVSHMEMX_ERROR_INVALID_VALUE);
        assert(calls == 0 && ep->portid == 1);
    }

    // RESET -> INIT modify_qp failure returns INTERNAL without updating ep->portid.
    options->IB_PKEY_INDEX = 1;
    modify_result = 1;
    ep->portid = 1;
    calls = 0;
    assert(rst2init_fn(state, ep, device, 2) == NVSHMEMX_ERROR_INTERNAL);
    assert(calls == 1 && ep->portid == 1);
    modify_result = 0;

    // RTR -> RTS must forward default, non-default, and boundary timeout/retry values
    // (per IB verbs, timeout=0 requests an infinite ACK timeout).
    struct rts_case {
        int timeout;
        int retry_cnt;
    };
    for (const auto &tc :
         std::initializer_list<rts_case>{{20, 7}, {14, 3}, {0, 0}, {31, 7}}) {
        options->IB_TIMEOUT = tc.timeout;
        options->IB_RETRY_CNT = tc.retry_cnt;
        calls = 0;
        captured = {};
        captured_mask = 0;
        assert(rtr2rts_fn(state, ep, device) == NVSHMEMX_SUCCESS);
        assert(calls == 1 && captured_mask == kRtsMask);
        assert(captured.qp_state == IBV_QPS_RTS);
        assert(captured.timeout == static_cast<uint8_t>(tc.timeout));
        assert(captured.retry_cnt == static_cast<uint8_t>(tc.retry_cnt));
        assert(captured.rnr_retry == 7 && captured.sq_psn == 0);
        assert(captured.max_rd_atomic == device->common_device.device_attr.max_qp_rd_atom);
    }

    // RTR -> RTS modify_qp failure maps to INTERNAL.
    options->IB_TIMEOUT = 14;
    options->IB_RETRY_CNT = 3;
    modify_result = 22;
    calls = 0;
    assert(rtr2rts_fn(state, ep, device) == NVSHMEMX_ERROR_INTERNAL);
    assert(calls == 1);
    modify_result = 0;
}

int main() {
    nvshmemi_ibgda_device_cq_t cq;
    nvshmemi_ibgda_device_qp_t qp;
    memset(&cq, 0xa5, sizeof(cq));
    memset(&qp, 0xa5, sizeof(qp));
    nvshmemi_init_ibgda_device_cq(cq);
    nvshmemi_init_ibgda_device_qp(qp);
    assert(cq.depth == 0 && qp.depth == 0);
    assert(cq.version == (1 << 16) + sizeof(cq));
    assert(qp.version == (1 << 16) + sizeof(qp));
    assert(qp.data_path_type == QP_DATA_PATH_INVALID);
    assert(cq.qpn == NVSHMEMI_IBGDA_USCALAR_INVALID);
    assert(qp.qpn == NVSHMEMI_IBGDA_USCALAR_INVALID);
    assert(qp.mvars.post_send_lock == NVSHMEMI_IBGDA_SCALAR_INVALID);
    assert(qp.mvars.atomic_add.posted == 0 && qp.mvars.atomic_add.completed == 0);

    ibv_device mock_dev = {};
    snprintf(mock_dev.name, sizeof(mock_dev.name), "mock_hca0");
    ibgda_device device = {};
    device.common_device.dev = &mock_dev;
    device.common_device.device_attr.max_qp_rd_atom = 16;
    device.common_device.gid_info[0].local_gid_index = 7;
    device.common_device.gid_info[1].local_gid_index = 37;
    device.common_device.port_attr[0].active_mtu = static_cast<ibv_mtu>(6);
    device.common_device.port_attr[1].active_mtu = static_cast<ibv_mtu>(6);
    const ibgda_device before = device;
    nvshmemi_options_s options = {106, 20, 7, 0};
    nvshmemt_ibgda_state_t state = {{&options}};
    ibv_qp eic_verbs_qp = {};
    ibv_qp troce_verbs_qp = {};
    expected_qp = &eic_verbs_qp;
    ibgda_ep ep = {&eic_verbs_qp, &troce_verbs_qp, 0x1234, 1};
    ibgda_rc_handle peer = {0xabc, 0x12345678abcdef01ULL, 0x876543210fedcba9ULL, 8192};
    constexpr int kRtrMask = IBV_QP_STATE | IBV_QP_AV | IBV_QP_PATH_MTU | IBV_QP_DEST_QPN |
                             IBV_QP_RQ_PSN | IBV_QP_MAX_DEST_RD_ATOMIC | IBV_QP_MIN_RNR_TIMER;
    for (int port : {1, 2}) {
        for (uint32_t mtu : {1024u, 2048u, 4096u, 4480u, 8192u, 8576u}) {
            calls = 0;
            captured_mask = 0;
            peer.mtu = ibgda_mtu_from_bytes(mtu);
            assert(ibgda_eic_rc_init2rtr(&state, &ep, &device, port, &peer) == 0);
            assert(calls == 1 && captured_mask == kRtrMask && captured.qp_state == IBV_QPS_RTR);
            assert(captured.port_num == port && captured.ah_attr.port_num == port);
            assert(captured.ah_attr.grh.sgid_index ==
                   device.common_device.gid_info[port - 1].local_gid_index);
            assert(captured.ah_attr.is_global == 1 && captured.ah_attr.grh.traffic_class == 106);
            assert(captured.ah_attr.grh.dgid.global.subnet_prefix == peer.spn);
            assert(captured.ah_attr.grh.dgid.global.interface_id == peer.iid);
            assert(captured.dest_qp_num == peer.qpn && captured.rq_psn == 0);
            assert(captured.max_dest_rd_atomic == 1 && captured.min_rnr_timer == 12);
            assert(ibgda_mtu_to_bytes(captured.path_mtu) ==
                   (mtu >= 8192 ? 8192u : mtu >= 4096 ? 4096u : mtu));
            assert(memcmp(&before, &device, sizeof(device)) == 0);
        }
    }
    calls = 0;
    peer.mtu = ibgda_mtu_from_bytes(512);
    assert(ibgda_eic_rc_init2rtr(&state, &ep, &device, 1, &peer) == NVSHMEMX_ERROR_NOT_SUPPORTED);
    assert(calls == 0);
    modify_result = 11;
    peer.mtu = ibgda_mtu_from_bytes(8192);
    assert(ibgda_eic_rc_init2rtr(&state, &ep, &device, 2, &peer) == NVSHMEMX_ERROR_INTERNAL);
    assert(calls == 1 && captured_mask == kRtrMask && memcmp(&before, &device, sizeof(device)) == 0);
    modify_result = 0;

    check_qp_transitions(ibgda_eic_qp_rst2init, ibgda_eic_qp_rtr2rts,
                         IBV_ACCESS_REMOTE_WRITE | IBV_ACCESS_REMOTE_READ | IBV_ACCESS_LOCAL_WRITE,
                         &eic_verbs_qp, &ep, &device, &options, &state);
    check_qp_transitions(
        ibgda_troce_qp_rst2init, ibgda_troce_qp_rtr2rts,
        IBV_ACCESS_REMOTE_WRITE | IBV_ACCESS_REMOTE_READ | IBV_ACCESS_REMOTE_ATOMIC,
        &troce_verbs_qp, &ep, &device, &options, &state);

    puts(
        "PASS: descriptor depth/ABI, EIC opcodes, cached per-port GID, MTU, RTR errors, and "
        "EIC/tRoCE RESET->INIT & RTR->RTS options");
}
