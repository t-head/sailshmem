/*
 * Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */
// Run two UID ranks with distinct HCA_LIST and PPU indices, DISABLE_P2P=1,
// one default IBGDA RC per peer and one HCA per rank. Arguments: direct masked.
#include <sys/socket.h>
#include <unistd.h>
#include <hggc_runtime.h>
#include <nvshmem.h>
#include <nvshmemx.h>
#include "device_host_transport/nvshmem_common_ibgda.h"
#include "device_host_transport/nvshmem_common_transport.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define REQUIRE(x) do { if (!(x)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); _exit(2); } } while (0)
#define GPU(x) REQUIRE((x) == hggcSuccess)

struct Payload {
    uint64_t left;
    uint32_t u32, guard;
    uint64_t u64;
    int32_t s32;
    float f32;
    int64_t s64;
    double f64;
    uint64_t ticket, right, scratch;
    uint32_t guard32, ticket32;
};

struct Trace {
    int provider, transport, connectivity, p2p, gate, quiet, endian;
    unsigned qpn, nwqes, ops[4][2], invalid;
    uint64_t head, done, proxy;
};

__global__ void observe(Trace *t, int peer, uint64_t begin, bool decode) {
    const auto &s = nvshmemi_device_state_d;
    t->provider = s.provider_type;
    t->transport = s.selected_device_transport;
    t->connectivity = s.job_connectivity;
    t->p2p = s.peer_heap_base_p2p[peer] != nullptr;
    t->quiet = s.atomics_complete_on_quiet;
    t->endian = s.atomics_le_min_size;
    if (s.selected_device_transport != NVSHMEMI_DEVICE_TRANSPORT_TYPE_IBGDA) {
        t->gate = t->quiet;
        if (!s.proxy_channels_issue) { t->invalid++; return; }
        t->proxy = *s.proxy_channels_issue;
        return;
    }
    const auto &state = nvshmemi_ibgda_device_state_d;
    t->gate = state.troce_masked_atomics;
    if (state.num_devices_initialized != 1 || state.num_default_rc_per_pe != 1 ||
        !state.globalmem.rcs) { t->invalid++; return; }
    const auto &qp = state.globalmem.rcs[peer];
    t->qpn = qp.qpn;
    t->nwqes = qp.tx_wq.nwqes;
    t->head = qp.mvars.tx_wq.resv_head;
    t->done = qp.mvars.tx_wq.cons_idx;
    if (!decode) return;
    if (t->head - begin > t->nwqes) { t->invalid++; return; }
    for (uint64_t i = begin; i < t->head;) {
        auto *w = (volatile uint32_t *)qp.tx_wq.wqe + 16 * (i % t->nwqes);
        unsigned h = __builtin_bswap32(w[0]), d = __builtin_bswap32(w[1]);
        unsigned len = __builtin_bswap32(w[4]), opcode = (d >> 18) & 255;
        unsigned blocks = 1 + ((h >> 27) & 15);
        if ((d & 65535) != (i & 65535) || i + blocks > t->head) t->invalid++;
        if (opcode >= 6 && opcode <= 9) {
            if (len != 4 && len != 8) t->invalid++;
            if (blocks != (opcode == 9 && len == 4 ? 1U : 2U)) t->invalid++;
            t->ops[opcode - 6][len == 8]++;
        }
        i += blocks;
    }
}

#define EXPECT(x) do { if (!(x)) { printf("mismatch line %d\n", __LINE__); ++*errors; } } while (0)
#define CHECK_UINT(name, T, field) do { \
    T *p = &data->field; \
    const T full = (T)-1, high = T(1) << (sizeof(T)*8-1); \
    const T masks[] = {0, full, 1, high, T(0x5555aaaa55aa55aaULL)}; \
    T v = seed.field; \
    for (int k = 0; k < 5; ++k) { \
        T m = masks[k]; \
        EXPECT(nvshmem_##name##_atomic_fetch_and(p, m, peer) == v); v &= m; \
        EXPECT(nvshmem_##name##_atomic_fetch_or(p, m, peer) == v); v |= m; \
        EXPECT(nvshmem_##name##_atomic_fetch_xor(p, m, peer) == v); v ^= m; \
        nvshmem_##name##_atomic_or(p, full, peer); nvshmem_quiet(); \
        nvshmem_##name##_atomic_and(p, m, peer); nvshmem_quiet(); \
        EXPECT(nvshmem_##name##_atomic_fetch(p, peer) == m); \
        nvshmem_##name##_atomic_xor(p, high, peer); nvshmem_quiet(); v = m ^ high; \
        EXPECT(nvshmem_##name##_atomic_compare_swap(p, T(v ^ 1), T(1), peer) == v); \
        EXPECT(nvshmem_##name##_atomic_compare_swap(p, v, m, peer) == v); \
        EXPECT(nvshmem_##name##_atomic_swap(p, full, peer) == m); \
        EXPECT(nvshmem_##name##_atomic_fetch_add(p, T(2), peer) == full); \
        EXPECT(nvshmem_##name##_atomic_fetch_inc(p, peer) == 1); \
        nvshmem_##name##_atomic_inc(p, peer); nvshmem_quiet(); \
        nvshmem_##name##_atomic_add(p, m, peer); nvshmem_quiet(); v = T(3 + m); \
        EXPECT(nvshmem_##name##_atomic_fetch(p, peer) == v); \
    } \
    nvshmem_##name##_atomic_set(p, T(37), peer); nvshmem_quiet(); \
    EXPECT(nvshmem_##name##_atomic_fetch(p, peer) == 37); \
} while (0)

// First submit four aligned fetches to protected words on the other PE.
// Host readback below checks returned data separately from committed data.
__global__ void probe_ops(Payload *data, int peer, Payload seed, uint64_t *out) {
    out[0] = nvshmem_uint32_atomic_fetch_add(&data->u32, 7, peer);
    out[1] = nvshmem_uint32_atomic_compare_swap(&data->u32, seed.u32 + 7, 37, peer);
    out[2] = nvshmem_uint64_atomic_fetch_add(&data->u64, 7, peer);
    out[3] = nvshmem_uint64_atomic_compare_swap(&data->u64, seed.u64 + 7, 37, peer);
    nvshmem_quiet();
}

__global__ void operations(Payload *data, int peer, Payload seed, int *errors, bool direct, bool masked,
                           bool mixed) {
    if (!masked) {
        // Disabling native atomics at one endpoint also suppresses old IBRC FA.
        if (mixed && !direct)
            nvshmemx_signal_op(&data->u64, seed.u64 + 7, NVSHMEM_SIGNAL_SET, peer);
        else
            nvshmem_uint64_atomic_add(&data->u64, 7, peer);
        nvshmem_quiet();
        if (direct) {
            uint64_t old_add = nvshmem_uint64_atomic_fetch_add(&data->u64, 2, peer);
            uint64_t old_cas = nvshmem_uint64_atomic_compare_swap(&data->u64, seed.u64 + 9, 37, peer);
            uint64_t readback = nvshmem_uint64_atomic_fetch(&data->u64, peer);
            EXPECT(old_add == seed.u64 + 7);
            EXPECT(old_cas == seed.u64 + 9);
            EXPECT(readback == 37);
            printf("REMOTE peer=%d initial=%llu old_add=%llu old_cas=%llu readback=%llu\n",
                   peer, (unsigned long long)seed.u64, (unsigned long long)old_add,
                   (unsigned long long)old_cas, (unsigned long long)readback);
            uint64_t failed = nvshmem_uint64_atomic_compare_swap(&data->u64, 36, 77, peer);
            EXPECT(failed == 37);
            nvshmem_uint32_atomic_set(&data->u32, 37, peer);
            nvshmem_uint64_atomic_set(&data->scratch, UINT64_MAX, peer);
            nvshmem_quiet();
            uint64_t before_wrap = nvshmem_uint64_atomic_fetch_inc(&data->scratch, peer);
            EXPECT(before_wrap == UINT64_MAX);
            EXPECT(nvshmem_uint64_atomic_fetch(&data->scratch, peer) == 0);
            printf("BOUNDARY peer=%d failed_cas=%llu before_wrap=%llu\n", peer,
                   (unsigned long long)failed, (unsigned long long)before_wrap);
        } else if (!mixed) {
            nvshmem_uint64_atomic_add(&data->scratch, UINT64_MAX, peer);
            nvshmem_quiet();
            nvshmem_uint64_atomic_inc(&data->scratch, peer);
            nvshmem_quiet();
        }
        return;
    }
    CHECK_UINT(uint32, uint32_t, u32);
    CHECK_UINT(uint64, uint64_t, u64);
    EXPECT(nvshmem_int32_atomic_fetch_xor(&data->s32, -1, peer) == -7);
    EXPECT(nvshmem_int64_atomic_fetch_and(&data->s64, 7, peer) == -7);
    nvshmem_float_atomic_set(&data->f32, -2.5f, peer);
    nvshmem_double_atomic_set(&data->f64, 2.25, peer);
    nvshmem_quiet();
    EXPECT(nvshmem_float_atomic_swap(&data->f32, 4.5f, peer) == -2.5f);
    EXPECT(nvshmem_double_atomic_swap(&data->f64, -4.5, peer) == 2.25);
    EXPECT(nvshmem_float_atomic_fetch(&data->f32, peer) == 4.5f);
    EXPECT(nvshmem_double_atomic_fetch(&data->f64, peer) == -4.5);
    nvshmem_quiet();
}

// One small sequence per spelling in device/nvshmem_defines.h. Each
// sequence owns scratch until quiet; no local stores race the remote AMOs.
__global__ void aliases(Payload *data, int peer, int *errors) {
#define SLOT(name, type) \
    using T = type; \
    auto *p = reinterpret_cast<T *>(&data->scratch); \
    nvshmem_##name##_atomic_set(p, T(2), peer); nvshmem_quiet()
#define BASIC(name, type) do { \
    SLOT(name, type); \
    EXPECT(nvshmem_##name##_atomic_swap(p, T(7), peer) == T(2)); \
    EXPECT(nvshmem_##name##_atomic_fetch(p, peer) == T(7)); \
} while (0)
#define INTEGER(name, type) BASIC(name, type); do { \
    SLOT(name, type); \
    EXPECT(nvshmem_##name##_atomic_compare_swap(p, T(2), T(6), peer) == T(2)); \
    EXPECT(nvshmem_##name##_atomic_fetch(p, peer) == T(6)); \
} while (0)
#define ARITH(name, type) INTEGER(name, type); do { \
    SLOT(name, type); \
    nvshmem_##name##_atomic_add(p, T(3), peer); nvshmem_quiet(); \
    EXPECT(nvshmem_##name##_atomic_fetch_add(p, T(2), peer) == T(5)); \
    nvshmem_##name##_atomic_inc(p, peer); nvshmem_quiet(); \
    EXPECT(nvshmem_##name##_atomic_fetch_inc(p, peer) == T(8)); \
    EXPECT(nvshmem_##name##_atomic_fetch(p, peer) == T(9)); \
} while (0)
#define BITS(name, type) do { \
    SLOT(name, type); \
    nvshmem_##name##_atomic_or(p, T(4), peer); nvshmem_quiet(); \
    EXPECT(nvshmem_##name##_atomic_fetch_and(p, T(2), peer) == T(6)); \
    nvshmem_##name##_atomic_and(p, T(1), peer); nvshmem_quiet(); \
    EXPECT(nvshmem_##name##_atomic_fetch_or(p, T(9), peer) == T(0)); \
    nvshmem_##name##_atomic_xor(p, T(1), peer); nvshmem_quiet(); \
    EXPECT(nvshmem_##name##_atomic_fetch_xor(p, T(3), peer) == T(8)); \
    EXPECT(nvshmem_##name##_atomic_fetch(p, peer) == T(11)); \
} while (0)
    BASIC(float, float);
    BASIC(double, double);
    INTEGER(ptrdiff, ptrdiff_t);
    INTEGER(longlong, long long);
    INTEGER(int64, int64_t);
    ARITH(int, int);
    ARITH(long, long);
    ARITH(uint, unsigned int);
    ARITH(ulong, unsigned long);
    ARITH(ulonglong, unsigned long long);
    ARITH(int32, int32_t);
    ARITH(uint32, uint32_t);
    ARITH(uint64, uint64_t);
    ARITH(size, size_t);
    BITS(uint, unsigned int);
    BITS(ulong, unsigned long);
    BITS(ulonglong, unsigned long long);
    BITS(int32, int32_t);
    BITS(int64, int64_t);
    BITS(uint32, uint32_t);
    BITS(uint64, uint64_t);
#undef BITS
#undef ARITH
#undef INTEGER
#undef BASIC
#undef SLOT
}

__global__ void contend(Payload *data, int peer, uint64_t *out) {
    unsigned i = blockIdx.x * blockDim.x + threadIdx.x;
    out[i] = nvshmem_uint64_atomic_fetch_inc(&data->ticket, peer);
}

__global__ void contend32(Payload *data, int peer, uint64_t *out) {
    unsigned i = blockIdx.x * blockDim.x + threadIdx.x;
    out[i] = nvshmem_uint32_atomic_fetch_inc(&data->ticket32, peer);
}

__global__ void contend_nonfetch(Payload *data, int peer) {
    nvshmem_uint64_atomic_inc(&data->ticket, peer);
}

__global__ void drain() { nvshmem_quiet(); }

static Trace snapshot(Trace *dev, int rank, int peer, uint64_t start, bool decode) {
    Trace t;
    GPU(hggcMemset(dev, 0, sizeof(t)));
    observe<<<1, 1>>>(dev, peer, start, decode);
    GPU(hggcDeviceSynchronize());
    GPU(hggcMemcpy(&t, dev, sizeof(t), hggcMemcpyDeviceToHost));
    printf("PATH rank=%d peer=%d provider=%d transport=%d connectivity=%d p2p=%d gate=%d quiet=%d "
           "endian=%d qpn=%u depth=%u reserved=%llu completed=%llu proxy_bytes=%llu invalid=%u\n",
           rank, peer, t.provider, t.transport, t.connectivity, t.p2p, t.gate, t.quiet, t.endian,
           t.qpn, t.nwqes, (unsigned long long)t.head, (unsigned long long)t.done,
           (unsigned long long)t.proxy, t.invalid);
    if (decode) for (unsigned i = 0; i < 4; ++i)
        printf("SQ rank=%d opcode=%u count4=%u count8=%u\n", rank, i+6, t.ops[i][0], t.ops[i][1]);
    REQUIRE(!t.invalid && t.provider == NIC_PROVIDER_TROCE && !t.p2p &&
            t.connectivity > NVSHMEMI_JOB_GPU_LDST_ATOMICS);
    return t;
}

// Out-of-band barriers keep bootstrap traffic out of the AMO counter interval.
static int channel;
static void rendezvous(char step) {
    char response = 0;
    REQUIRE(send(channel, &step, 1, MSG_NOSIGNAL) == 1);
    REQUIRE(recv(channel, &response, 1, MSG_WAITALL) == 1 && response == step);
}

int main(int argc, char **argv) {
    setbuf(stdout, nullptr);
    REQUIRE(argc == 5 && getenv("PPU_INDEX") && getenv("SAILSHMEM_HCA_LIST"));
    int rank = atoi(argv[3]), index = atoi(getenv("PPU_INDEX"));
    REQUIRE(rank == 0 || rank == 1);
    int peer = 1 - rank;
    channel = atoi(argv[4]);
    bool probe = atoi(argv[2]) == 3;
    bool direct = atoi(argv[1]), masked = probe || atoi(argv[2]) == 1, mixed = atoi(argv[2]) == 2;
    GPU(hggcSetDevice(index));
    nvshmemx_init_attr_t attr = NVSHMEMX_INIT_ATTR_INITIALIZER;
    nvshmemx_uniqueid_t id = NVSHMEMX_UNIQUEID_INITIALIZER;
    if (!rank) {
        REQUIRE(nvshmemx_get_uniqueid(&id) == 0);
        uint32_t n = sizeof(id);
        REQUIRE(send(channel, &n, sizeof(n), MSG_NOSIGNAL) == sizeof(n));
        REQUIRE(send(channel, &id, n, MSG_NOSIGNAL) == n);
    } else {
        REQUIRE(recv(channel, &id, sizeof(id), MSG_WAITALL) == sizeof(id));
    }
    REQUIRE(nvshmemx_set_attr_uniqueid_args(rank, 2, &id, &attr) == 0);
    REQUIRE(nvshmemx_init_attr(NVSHMEMX_INIT_WITH_UNIQUEID, &attr) == 0);
    REQUIRE(nvshmem_my_pe() == rank && nvshmem_n_pes() == 2);
    printf("RANK %d PPU=%d HCA=%s\n", rank, index, getenv("SAILSHMEM_HCA_LIST"));
    auto *data = (Payload *)nvshmem_malloc(sizeof(Payload));
    REQUIRE(data && !nvshmem_ptr(data, peer));
    Trace *trace;
    int *errors;
    GPU(hggcMalloc((void **)&trace, sizeof(Trace)));
    GPU(hggcMalloc((void **)&errors, sizeof(int)));
    GPU(hggcMemset(errors, 0, sizeof(int)));
    Payload seed = {0x0123456789abcdefULL, 0x8000ff42U, 0x12345678U,
                    0x8000000212345678ULL, -7, 0, -7, 0, 0, 0xfedcba9876543210ULL, 0, 0xa55a55aaU, 0}, actual;
    GPU(hggcMemcpy(data, &seed, sizeof(seed), hggcMemcpyHostToDevice));
    printf("SEED rank=%d u32=%u u64=%llu\n", rank, seed.u32, (unsigned long long)seed.u64);
    rendezvous('A');
    Trace pre = snapshot(trace, rank, peer, 0, false);
    REQUIRE(pre.transport == (direct ? NVSHMEMI_DEVICE_TRANSPORT_TYPE_IBGDA :
                                      NVSHMEMI_DEVICE_TRANSPORT_TYPE_PROXY));
    REQUIRE(pre.gate == masked);
    uint64_t *returns = nullptr, old[4] = {};
    if (probe) {
        GPU(hggcMalloc((void **)&returns, sizeof(old)));
        probe_ops<<<1, 1>>>(data, peer, seed, returns);
    } else {
        operations<<<1, 1>>>(data, peer, seed, errors, direct, masked, mixed);
    }
    GPU(hggcDeviceSynchronize());
    Trace post = snapshot(trace, rank, peer, pre.head, direct);
    if (direct) {
        REQUIRE(post.head > pre.head && post.done >= post.head);
        if (masked) REQUIRE(post.ops[2][0] && post.ops[2][1] && post.ops[3][0] && post.ops[3][1]);
        else REQUIRE(post.ops[0][1] && post.ops[1][1] && !post.ops[2][0] && !post.ops[2][1] &&
                     !post.ops[3][0] && !post.ops[3][1]);
    } else REQUIRE(post.proxy > pre.proxy);
    int err;
    GPU(hggcMemcpy(&err, errors, sizeof(int), hggcMemcpyDeviceToHost));
    if (probe) {
        GPU(hggcMemcpy(old, returns, sizeof(old), hggcMemcpyDeviceToHost));
        GPU(hggcFree(returns));
        printf("RETURNS rank=%d add32=%llu cas32=%llu add64=%llu cas64=%llu\n", rank,
               (unsigned long long)old[0], (unsigned long long)old[1],
               (unsigned long long)old[2], (unsigned long long)old[3]);
    }
    printf("CHECK rank=%d errors=%d\n", rank, err);
    rendezvous('B');
    GPU(hggcMemcpy(&actual, data, sizeof(actual), hggcMemcpyDeviceToHost));
    printf("READBACK rank=%d u32=%u u64=%llu guard=%u\n", rank, actual.u32,
           (unsigned long long)actual.u64, actual.guard);
    REQUIRE(err == 0);
    if (probe) REQUIRE(old[0] == seed.u32 && old[1] == seed.u32 + 7 &&
                       old[2] == seed.u64 && old[3] == seed.u64 + 7);
    REQUIRE(actual.left == seed.left && actual.guard == seed.guard && actual.right == seed.right);
    REQUIRE(actual.u32 == (direct || masked ? 37 : seed.u32));
    REQUIRE(actual.u64 == (direct || masked ? 37 : seed.u64 + 7));
    if (!masked) REQUIRE(actual.scratch == 0);
    if (masked && !probe) REQUIRE(actual.s32 == 6 && actual.s64 == 1 && actual.f32 == 4.5f && actual.f64 == -4.5);
    printf("VALUES rank=%d u32=%u u64=%llu guards=ok old_mismatches=%d\n", rank, actual.u32,
           (unsigned long long)actual.u64, err);
    if (!probe && (masked || direct)) {
        constexpr unsigned N = 128;
        uint64_t *tickets, host[N];
        bool seen[N] = {};
        GPU(hggcMalloc((void **)&tickets, sizeof(host)));
        if (masked) {
            aliases<<<1, 1>>>(data, peer, errors);
            GPU(hggcDeviceSynchronize());
            GPU(hggcMemcpy(&err, errors, sizeof(int), hggcMemcpyDeviceToHost));
            REQUIRE(err == 0);
            snapshot(trace, rank, peer, post.head, direct);
            printf("ALIASES rank=%d named_apis=132 errors=%d\n", rank, err);
        }
        rendezvous('C');
        if (masked) {
            GPU(hggcMemcpy(&actual, data, sizeof(actual), hggcMemcpyDeviceToHost));
            REQUIRE(actual.scratch == 11 && actual.right == seed.right);
        }
        contend<<<4, 32>>>(data, peer, tickets);
        GPU(hggcDeviceSynchronize());
        GPU(hggcMemcpy(host, tickets, sizeof(host), hggcMemcpyDeviceToHost));
        for (auto ticket : host) { REQUIRE(ticket < N && !seen[ticket]); seen[ticket] = true; }
        if (masked) {
            bool seen32[N] = {};
            REQUIRE((uintptr_t)&data->ticket32 % 8 == 4);
            contend32<<<4, 32>>>(data, peer, tickets);
            GPU(hggcDeviceSynchronize());
            GPU(hggcMemcpy(host, tickets, sizeof(host), hggcMemcpyDeviceToHost));
            for (auto t : host) { REQUIRE(t < N && !seen32[t]); seen32[t] = true; }
        }
        rendezvous('D');
        GPU(hggcMemcpy(&actual, data, sizeof(actual), hggcMemcpyDeviceToHost));
        if (masked) {
            REQUIRE(actual.ticket32 == N && actual.guard32 == seed.guard32);
            printf("TICKETS32 rank=%d unique=%u final=%u offset_mod8=4 guard=ok\n",
                   rank, N, actual.ticket32);
        }
        REQUIRE(actual.ticket == N && actual.right == seed.right);
        printf("TICKETS rank=%d unique=%u final=%llu\n", rank, N, (unsigned long long)actual.ticket);
        GPU(hggcFree(tickets));
    } else if (!mixed && !probe) {
        rendezvous('C');
        contend_nonfetch<<<4, 32>>>(data, peer);
        GPU(hggcDeviceSynchronize());
        drain<<<1, 1>>>();
        GPU(hggcDeviceSynchronize());
        Trace after = snapshot(trace, rank, peer, 0, false);
        REQUIRE(after.proxy >= post.proxy + 128 * 40);
        rendezvous('D');
        GPU(hggcMemcpy(&actual, data, sizeof(actual), hggcMemcpyDeviceToHost));
        REQUIRE(actual.ticket == 128 && actual.right == seed.right && actual.scratch == 0);
        printf("NONFETCH rank=%d final=%llu wrap=%llu\n", rank,
               (unsigned long long)actual.ticket, (unsigned long long)actual.scratch);
    }
    rendezvous('E');
    GPU(hggcFree(errors));
    GPU(hggcFree(trace));
    nvshmem_free(data);
    nvshmem_finalize();
    close(channel);
    printf("PASS rank=%d direct=%d masked=%d\n", rank, int(direct), int(masked));
}
