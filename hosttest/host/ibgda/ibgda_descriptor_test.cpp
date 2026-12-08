/* Real descriptor headers and EIC RTR setup; no GPU or live verbs calls. */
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
#define NVSHMEMX_SUCCESS 0
enum { NVSHMEMX_ERROR_NOT_SUPPORTED = 2, NVSHMEMX_ERROR_INTERNAL = 3 };
struct test_options { int IB_TRAFFIC_CLASS; };
struct nvshmemt_ibgda_state_t { struct { test_options *options; } common; };
// Intentionally provide no context/port attributes/query callback: RTR must
// consume the GID selection made during device initialization without refreshing it.
struct ibgda_device { struct { struct { int local_gid_index; } gid_info[2]; ibv_port_attr port_attr[2]; } common_device; };
struct ibgda_ep { ibv_qp *ib_qp; };
struct ibgda_rc_handle { uint32_t qpn; uint64_t spn, iid; uint32_t mtu; };
static ibv_qp_attr captured;
static ibv_qp *expected_qp;
static int calls, modify_result;
static int modify_qp(ibv_qp *qp, ibv_qp_attr *attr, int mask) {
    assert(qp == expected_qp);
    assert(mask == (IBV_QP_STATE | IBV_QP_AV | IBV_QP_PATH_MTU |
                    IBV_QP_DEST_QPN | IBV_QP_RQ_PSN |
                    IBV_QP_MAX_DEST_RD_ATOMIC | IBV_QP_MIN_RNR_TIMER));
    ++calls;
    captured = *attr;
    return modify_result;
}
static struct { int (*modify_qp)(ibv_qp *, ibv_qp_attr *, int); } ftable = {modify_qp};
static int ibgda_eic_rc_init2rtr(nvshmemt_ibgda_state_t *, ibgda_ep *, const ibgda_device *,
                         int, const ibgda_rc_handle *);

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

    ibgda_device device = {};
    device.common_device.gid_info[0].local_gid_index = 7;
    device.common_device.gid_info[1].local_gid_index = 37;
    device.common_device.port_attr[0].active_mtu = static_cast<ibv_mtu>(6);
    device.common_device.port_attr[1].active_mtu = static_cast<ibv_mtu>(6);
    const ibgda_device before = device;
    test_options options = {106};
    nvshmemt_ibgda_state_t state = {{&options}};
    ibv_qp verbs_qp = {};
    expected_qp = &verbs_qp;
    ibgda_ep ep = {&verbs_qp};
    ibgda_rc_handle peer = {0xabc, 0x12345678abcdef01ULL, 0x876543210fedcba9ULL, 8192};
    for (int port : {1, 2}) {
        for (uint32_t mtu : {1024u, 2048u, 4096u, 4480u, 8192u, 8576u}) {
            calls = 0;
            peer.mtu = ibgda_mtu_from_bytes(mtu);
            assert(ibgda_eic_rc_init2rtr(&state, &ep, &device, port, &peer) == 0);
            assert(calls == 1 && captured.qp_state == IBV_QPS_RTR);
            assert(captured.port_num == port && captured.ah_attr.port_num == port);
            assert(captured.ah_attr.grh.sgid_index == device.common_device.gid_info[port - 1].local_gid_index);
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
    assert(calls == 1 && memcmp(&before, &device, sizeof(device)) == 0);
    puts("PASS: descriptor depth/ABI, EIC opcodes, cached per-port GID, MTU and RTR errors");
}
