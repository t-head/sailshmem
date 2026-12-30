/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#include <cassert>
#include <cstdio>
#include "device_host_transport/nvshmem_constants.h"

#define NVSHMEM_IBGDA_SUPPORT
#define NVSHMEMI_TRANSFER_STATIC static
#define NVSHMEMI_TRANSFER_INLINE inline
#define __device__
#define unlikely(x) (x)
using nvshmemx_qp_handle_t = int;
using threadgroup_t = int;
using nvshmemi_op_t = int;
using nvshmemi_amo_t = int;
enum { NVSHMEMI_DEVICE_TRANSPORT_TYPE_IBGDA, NVSHMEMI_DEVICE_TRANSPORT_TYPE_PROXY };
static struct {
    int selected_device_transport, npes;
} nvshmemi_device_state_d{NVSHMEMI_DEVICE_TRANSPORT_TYPE_IBGDA, 4};
static struct {
    int num_default_rc_per_pe, num_rc_per_pe, num_devices_initialized;
} state{3, 4, 1};
inline auto *ibgda_get_state() { return &state; }
inline bool ibgda_is_rc_enabled() { return state.num_rc_per_pe > 0; }
struct InvalidEndpoint {};
inline void __trap() { throw InvalidEndpoint{}; }

static int put_qp, signal_qp;
template <threadgroup_t, nvshmemi_op_t>
static void nvshmemi_ibgda_rma_nbi(void *, void *, size_t, int pe, int qp) {
    assert(pe == 1);
    put_qp = qp;
}
template <typename T>
static void nvshmemi_ibgda_amo_nonfetch(void *, T, int pe, int, int qp) {
    assert(pe == 1);
    signal_qp = qp;
}
template <threadgroup_t>
static int nvshmemi_thread_id_in_threadgroup() { return 0; }
static void sailshmemi_proxy_rma_nbi_with_ep_hint(void *, void *, size_t, int, int, int, uint8_t) {
    assert(false);
}
template <typename T>
static void sailshmemi_proxy_amo_nonfetch_with_ep(void *, T, int, int, int) { assert(false); }

#include "with_ep.inc"

static void check(int ep, int expected) {
    put_qp = signal_qp = -1;
    sailshmemi_transfer_rma_nbi_with_ep_hint<0, 0>(nullptr, nullptr, 4, 1, ep, 0);
    sailshmemi_transfer_amo_nonfetch_with_ep(nullptr, uint64_t{1}, 1, 0, ep);
    if (put_qp != expected || signal_qp != expected) {
        fprintf(stderr, "ep=%d expected=%d put=%d signal=%d\n", ep, expected, put_qp, signal_qp);
        assert(false);
    }
}

int main() {
    check(0, 0);
    check(2, 8);
    check(1, 4);
    check(-1, NVSHMEMX_QP_DEFAULT);
    state.num_devices_initialized = 2;
    check(5, 20);
    // Additional queues created through the handle API are outside the default pool.
    const int invalid[] = {-2, 6};
    for (int ep : invalid) {
        try {
            sailshmemi_transfer_amo_nonfetch_with_ep(nullptr, uint64_t{1}, 1, 0, ep);
            assert(false);
        } catch (const InvalidEndpoint &) {
        }
    }
    state.num_default_rc_per_pe = state.num_rc_per_pe = 0;
    check(2, NVSHMEMX_QP_DEFAULT);
    puts("IBGDA with_ep queue selection passed");
}
