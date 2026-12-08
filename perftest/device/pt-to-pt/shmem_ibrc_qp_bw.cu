/*
 * Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

// Two-PE IBRC PUT bandwidth with controlled group-to-EP mapping.
// Usage: shmem_ibrc_qp_bw default|fixed|host QPS MIN_GROUP_BYTES MAX_GROUP_BYTES
// UID bootstrap: NVSHMEMTEST_UID_RANK/NRANKS/FILE. Configure the transport and
// QP pools before launch. QPS describes requested mapping, not a measured count.
// Optional SAIL_BW_EP_STRIDE selects every Nth EP in fixed mode; configure
// the proxy pool to cover (QPS - 1) * stride + 1 endpoints.
// The A/B runner separately verifies actual verbs QPNs outside timed runs.
#include <hggc_runtime.h>
#include <nvshmem.h>
#include <nvshmemx.h>
#include "utils.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits.h>
#include <vector>
#include <algorithm>
#include <unistd.h>

#define CHECK_HG(expr) do { \
    hggcError_t err = (expr); \
    if (err != hggcSuccess) { \
        std::fprintf(stderr, "%s:%d: %s: %s\n", __FILE__, __LINE__, #expr, hggcGetErrorString(err)); \
        std::exit(2); \
    } \
} while (0)

static void init_uid() {
    const char *rank_s = std::getenv("NVSHMEMTEST_UID_RANK");
    const char *size_s = std::getenv("NVSHMEMTEST_UID_NRANKS");
    const char *path = std::getenv("NVSHMEMTEST_UID_FILE");
    if (!rank_s || !size_s || !path || std::atoi(size_s) != 2) std::exit(2);
    int rank = std::atoi(rank_s);
    if (rank < 0 || rank > 1) std::exit(2);
    nvshmemx_uniqueid_t id = NVSHMEMX_UNIQUEID_INITIALIZER;
    if (rank == 0) {
        char temp[PATH_MAX];
        if (std::snprintf(temp, sizeof(temp), "%s.rank0.tmp", path) >= (int)sizeof(temp)) std::exit(2);
        if (nvshmemx_get_uniqueid(&id)) std::exit(2);
        FILE *fp = std::fopen(temp, "wb");
        if (!fp || std::fwrite(&id, sizeof(id), 1, fp) != 1 || std::fflush(fp) ||
            fsync(fileno(fp)) || std::fclose(fp) || std::rename(temp, path)) std::exit(2);
    } else {
        bool found = false;
        for (int i = 0; i < 3000; ++i) {
            FILE *fp = std::fopen(path, "rb");
            if (fp) {
                found = std::fread(&id, sizeof(id), 1, fp) == 1;
                std::fclose(fp);
                if (found) break;
            }
            usleep(100000);
        }
        if (!found) std::exit(2);
    }
    nvshmemx_init_attr_t attr = NVSHMEMX_INIT_ATTR_INITIALIZER;
    if (nvshmemx_set_attr_uniqueid_args(rank, 2, &id, &attr)) std::exit(2);
    nvshmemx_init_attr(NVSHMEMX_INIT_WITH_UNIQUEID, &attr);
    CHECK_HG(hggcSetDevice(0));
}


__global__ static void qp_put_kernel(int *dst, const int *src, size_t count,
                                     int iterations, int qps, bool fixed, int ep_stride) {
    const int group = threadIdx.x / 32;
    for (int i = 0; i < iterations; ++i) {
        if (fixed)
            sailshmemx_int_put_nbi_warp_with_ep(dst + group * count, src + group * count,
                                              count, 1, (group % qps) * ep_stride);
        else
            nvshmemx_int_put_nbi_warp(dst + group * count, src + group * count, count, 1);
    }
    __syncthreads();
    if (threadIdx.x == 0) nvshmem_quiet();
}

int main(int argc, char **argv) {
    if (argc != 5) {
        fprintf(stderr, "usage: %s default|fixed|host QPS MIN_GROUP_BYTES MAX_GROUP_BYTES\n", argv[0]);
        return 2;
    }
    const bool fixed = !strcmp(argv[1], "fixed"), host = !strcmp(argv[1], "host");
    if (!fixed && !host && strcmp(argv[1], "default")) return 2;
    const int qps = atoi(argv[2]);
    const char *stride_s = std::getenv("SAIL_BW_EP_STRIDE");
    const int ep_stride = stride_s ? std::atoi(stride_s) : 1;
    if (ep_stride < 1 || ep_stride > 64 || (!fixed && ep_stride != 1)) return 2;
    const size_t lo = strtoull(argv[3], nullptr, 0), hi = strtoull(argv[4], nullptr, 0);
    constexpr int groups = 4;
    if ((qps != 1 && qps != 2 && qps != 4) || (host && qps != 1) ||
        lo < sizeof(int) || lo % sizeof(int) || hi < lo || hi > (16ULL << 20)) return 2;
    CHECK_HG(hggcSetDevice(0));
    init_uid();
    const int rank = nvshmem_my_pe();
    auto *src = static_cast<int *>(nvshmem_malloc(hi * groups));
    auto *dst = static_cast<int *>(nvshmem_malloc(hi * groups));
    if (!src || !dst) return 2;
    hggcEvent_t start, stop;
    CHECK_HG(hggcEventCreate(&start)); CHECK_HG(hggcEventCreate(&stop));
    int result = 0;
    for (size_t bytes = lo; bytes <= hi; bytes *= 4) {
        const size_t total = groups * bytes, count = bytes / sizeof(int);
        std::vector<int> pattern(total / sizeof(int));
        for (size_t i = 0; i < pattern.size(); ++i) pattern[i] = int(0x13570000U ^ unsigned(i));
        CHECK_HG(hggcMemcpy(src, pattern.data(), total, hggcMemcpyHostToDevice));
        CHECK_HG(hggcMemset(dst, 0, total));
        int iterations = std::max(16, std::min(256, int((64ULL << 20) / total)));
        if (const char *value = getenv("SAIL_BW_TEST_ITERS")) iterations = atoi(value);
        if (iterations < 1) return 2;
        nvshmem_barrier_all();
        double seconds = 0;
        if (rank == 0) {
            if (host) {
                for (int i = 0; i < 4; ++i) {
                    for (int g = 0; g < groups; ++g)
                        nvshmem_putmem_nbi(dst + g * count, src + g * count, bytes, 1);
                }
                nvshmem_quiet();
                auto begin = std::chrono::steady_clock::now();
                for (int i = 0; i < iterations; ++i)
                    for (int g = 0; g < groups; ++g)
                        nvshmem_putmem_nbi(dst + g * count, src + g * count, bytes, 1);
                nvshmem_quiet();
                seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
            } else {
                perftest_launch(qp_put_kernel, 1, groups * 32, 0, 0, dst, src, count, 4, qps, fixed,
                    ep_stride);
                CHECK_HG(hggcGetLastError()); CHECK_HG(hggcDeviceSynchronize());
                CHECK_HG(hggcEventRecord(start));
                perftest_launch(qp_put_kernel, 1, groups * 32, 0, 0, dst, src, count, iterations,
                    qps, fixed, ep_stride);
                CHECK_HG(hggcGetLastError());
                CHECK_HG(hggcEventRecord(stop)); CHECK_HG(hggcEventSynchronize(stop));
                float ms = 0; CHECK_HG(hggcEventElapsedTime(&ms, start, stop));
                seconds = ms / 1000.0;
            }
            printf("BW mode=%s requested_qps=%d group_bytes=%zu groups=%d total_bytes=%zu iterations=%d seconds=%.9f GBps=%.9f ep_stride=%d\n",
                   argv[1], qps, bytes, groups, total, iterations, seconds, total * double(iterations) / seconds / 1e9, ep_stride);
            fflush(stdout);
        }
        nvshmem_barrier_all();
        if (rank == 1) {
            std::vector<int> actual(pattern.size());
            CHECK_HG(hggcMemcpy(actual.data(), dst, total, hggcMemcpyDeviceToHost));
            size_t wrong = 0;
            for (size_t i = 0; i < pattern.size(); ++i) wrong += actual[i] != pattern[i];
            printf("CHECK group_bytes=%zu total_bytes=%zu wrong=%zu\n", bytes, total, wrong);
            fflush(stdout);
            if (wrong) result = 1;
        }
        nvshmem_barrier_all();
        if (bytes > hi / 4) break;
    }
    CHECK_HG(hggcEventDestroy(start)); CHECK_HG(hggcEventDestroy(stop));
    nvshmem_free(dst); nvshmem_free(src); nvshmem_finalize();
    return result;
}
