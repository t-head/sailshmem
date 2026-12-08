/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 * See LICENSE.txt for more license information
 */

#include "nvshmem.h"
#include "nvshmemx.h"
#include "utils.h"

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

__device__ int with_ep_error_d;

static void init_with_ep_test(int *argc, char ***argv) {
    const char *rank_env = getenv("NVSHMEMTEST_UID_RANK");
    const char *nranks_env = getenv("NVSHMEMTEST_UID_NRANKS");
    const char *uid_file = getenv("NVSHMEMTEST_UID_FILE");

    if (!rank_env && !nranks_env && !uid_file) {
        init_wrapper(argc, argv);
        return;
    }
    if (!rank_env || !nranks_env || !uid_file) {
        fprintf(stderr,
                "NVSHMEMTEST_UID_RANK, NVSHMEMTEST_UID_NRANKS, and NVSHMEMTEST_UID_FILE must "
                "be set together\n");
        exit(1);
    }

    const int rank = atoi(rank_env);
    const int nranks = atoi(nranks_env);
    nvshmemx_uniqueid_t id = NVSHMEMX_UNIQUEID_INITIALIZER;

    if (rank < 0 || rank >= nranks || nranks <= 0) {
        fprintf(stderr, "Invalid UID rank configuration: rank=%d nranks=%d\n", rank, nranks);
        exit(1);
    }

    if (rank == 0) {
        char tmp_file[PATH_MAX];
        if (snprintf(tmp_file, sizeof(tmp_file), "%s.rank0.tmp", uid_file) >=
            static_cast<int>(sizeof(tmp_file))) {
            fprintf(stderr, "UID file path is too long\n");
            exit(1);
        }
        nvshmemx_get_uniqueid(&id);
        FILE *file = fopen(tmp_file, "wb");
        if (!file || fwrite(&id, sizeof(id), 1, file) != 1 || fflush(file) != 0 ||
            fsync(fileno(file)) != 0 || fclose(file) != 0 || rename(tmp_file, uid_file) != 0) {
            fprintf(stderr, "Failed to publish UID file %s\n", uid_file);
            exit(1);
        }
    } else {
        bool loaded = false;
        for (int retry = 0; retry < 3000; ++retry) {
            FILE *file = fopen(uid_file, "rb");
            if (file) {
                loaded = fread(&id, sizeof(id), 1, file) == 1;
                fclose(file);
                if (loaded) break;
            }
            usleep(100000);
        }
        if (!loaded) {
            fprintf(stderr, "Timed out waiting for UID file %s\n", uid_file);
            exit(1);
        }
    }

    nvshmemx_init_attr_t attr = NVSHMEMX_INIT_ATTR_INITIALIZER;
    nvshmemx_set_attr_uniqueid_args(rank, nranks, &id, &attr);
    nvshmemx_init_attr(NVSHMEMX_INIT_WITH_UNIQUEID, &attr);
    select_device();
}

/* Exercise both singleton pools and multiple proxy QPs. QP counts are selected
 * through SAILSHMEM_IBRC_PROXY_EP_NUM and NVSHMEM_IB_NUM_RC_PER_DEVICE.
 * Use at least two PEs on different nodes (or disable P2P) to exercise the proxy.
 */
static const int WITH_EP_PAYLOAD_INTS = 4096;
static const int WITH_EP_ITERATIONS = 32;

__global__ void test_with_ep_kernel(int *buffer, uint64_t *signals, int second_ep) {
    const int lane = threadIdx.x & 31;
    const int mype = nvshmem_my_pe();
    const int npes = nvshmem_n_pes();
    const int next_pe = (mype + 1) % npes;
    const int prev_pe = (mype + npes - 1) % npes;
    int *source = buffer + WITH_EP_PAYLOAD_INTS;

    /* Cases: proxy->default, default->proxy, fixed proxy->another proxy,
     * round-robin proxy->round-robin proxy, and each fixed endpoint to itself.
     * second_ep is zero when only one proxy QP is configured.
     */
    for (int test_case = 0; test_case < 6; ++test_case) {
        for (int iter = 0; iter < WITH_EP_ITERATIONS; ++iter) {
            const int sequence = test_case * WITH_EP_ITERATIONS + iter + 1;
            for (int i = lane; i < WITH_EP_PAYLOAD_INTS; i += 32) {
                buffer[i] = 0;
                source[i] = sequence * WITH_EP_PAYLOAD_INTS + i + mype;
            }
            if (lane == 0) signals[0] = 0;
            __syncwarp();
            /* Finish resetting the target before any peer starts its put. */
            if (lane == 0) nvshmem_barrier_all();
            __syncwarp();

            if (test_case == 1) {
                nvshmemx_int_put_nbi_warp(buffer, source, WITH_EP_PAYLOAD_INTS, next_pe);
            } else {
                const int put_ep = test_case == 3 ? -1 : (test_case == 5 ? second_ep : 0);
                sailshmemx_int_put_nbi_warp_with_ep(buffer, source, WITH_EP_PAYLOAD_INTS,
                                                 next_pe, put_ep);
            }

            if (lane == 0) {
                nvshmem_fence();
                const int sig_op = iter & 1 ? NVSHMEM_SIGNAL_ADD : NVSHMEM_SIGNAL_SET;
                if (test_case == 0) {
                    nvshmemx_signal_op(signals, 1, sig_op, next_pe);
                } else {
                    const int signal_ep = test_case == 3 ? -1
                                                        : ((test_case == 2 || test_case == 5)
                                                               ? second_ep
                                                               : 0);
                    sailshmemx_signal_op_with_ep(signals, 1, sig_op, next_pe, signal_ep);
                }

                nvshmem_uint64_wait_until(signals, NVSHMEM_CMP_EQ, 1);
                /* Check publication before quiet/barrier can hide an ordering failure. */
                for (int i = 0; i < WITH_EP_PAYLOAD_INTS; ++i) {
                    const int expected = sequence * WITH_EP_PAYLOAD_INTS + i + prev_pe;
                    const int actual = buffer[i];
                    if (actual != expected) {
                        printf("PE %d: with_ep case=%d iter=%d offset=%d "
                               "signal arrived before payload: data=%d expected=%d\n",
                               mype, test_case, iter, i, actual, expected);
                        with_ep_error_d = 1;
                        break;
                    }
                }
                /* Protect source reuse and the next iteration's target reset. */
                nvshmem_quiet();
                nvshmem_barrier_all();
            }
            __syncwarp();
        }
    }
}

/* Each PE submits more than 16 MiB of mixed-size requests, wrapping the
 * 4 MiB proxy channel at least four times. One issuing lane per CTA avoids
 * depending on independent thread scheduling inside the flow-control loop.
 */
static const int WITH_EP_PRODUCERS = 32;
static const int WITH_EP_STRESS_ITERATIONS = 8192;

__global__ void prepare_with_ep_stress(int *buffer, uint64_t *signals) {
    const int producer = threadIdx.x;
    buffer[producer] = 0;
    buffer[WITH_EP_PRODUCERS + producer] = 0;
    buffer[2 * WITH_EP_PRODUCERS + producer] = 0x246000 + producer + nvshmem_my_pe();
    signals[producer] = 0;
}

__global__ void test_with_ep_stress(int *buffer, uint64_t *signals, int second_ep, int test_fetch) {
    const int producer = blockIdx.x;
    const int next_pe = (nvshmem_my_pe() + 1) % nvshmem_n_pes();
    for (int iter = 0; iter < WITH_EP_STRESS_ITERATIONS; ++iter) {
        if (threadIdx.x == 0) {
            /* Constant payloads make this check independent of ordering
             * between default QPs. The atomic total detects lost requests. */
            nvshmem_int_p(buffer + producer, 0x135000 + producer + nvshmem_my_pe(), next_pe);
            if (test_fetch && (iter & 63) == 0) {
                (void)nvshmem_uint64_atomic_fetch_add(signals + producer, 1, next_pe);
            } else if (((iter + producer) & 3) == 0) {
                nvshmemx_signal_op(signals + producer, 1, NVSHMEM_SIGNAL_ADD, next_pe);
            } else {
                const int mode = (iter + producer) & 3;
                const int ep = mode == 1 ? 0 : (mode == 2 ? second_ep : -1);
                sailshmemx_signal_op_with_ep(signals + producer, 1, NVSHMEM_SIGNAL_ADD, next_pe,
                                           ep);
            }
        }
        __syncwarp();
        if ((iter & 15) == 0) {
            sailshmemx_int_put_nbi_warp_with_ep(buffer + WITH_EP_PRODUCERS + producer,
                                             buffer + 2 * WITH_EP_PRODUCERS + producer, 1,
                                             next_pe, (producer & 1) ? second_ep : 0);
        }
        __syncwarp();
    }
}

__global__ void check_with_ep_stress(int *buffer, uint64_t *signals) {
    const int mype = nvshmem_my_pe();
    const int prev_pe = (mype + nvshmem_n_pes() - 1) % nvshmem_n_pes();
    nvshmem_quiet();
    nvshmem_barrier_all();
    for (int producer = 0; producer < WITH_EP_PRODUCERS; ++producer) {
        if (signals[producer] != WITH_EP_STRESS_ITERATIONS ||
            buffer[producer] != 0x135000 + producer + prev_pe ||
            buffer[WITH_EP_PRODUCERS + producer] != 0x246000 + producer + prev_pe) {
            printf("PE %d: with_ep stress failed producer=%d signal=%llu inline=%d dma=%d\n",
                   mype, producer, (unsigned long long)signals[producer], buffer[producer],
                   buffer[WITH_EP_PRODUCERS + producer]);
            with_ep_error_d = 1;
        }
    }
}

/* DeepEP internode uses num_sms / 2 fixed endpoints. Exercise its
 * put -> all-lane fence -> tail ADD and reverse head-credit handshake.
 * Validate payload before acknowledging reuse, without quiet/barrier hiding
 * publication errors. Odd rounds model dispatch's nonzero signal lane;
 * even rounds model combine's lane-zero signal.
 */
static const int WITH_EP_CHANNEL_INTS = 256;
static const int WITH_EP_CHANNEL_ITERATIONS = 256;

__global__ void test_deepep_channels(int *buffer, uint64_t *signals, int channels) {
    const int channel = blockIdx.x, lane = threadIdx.x;
    const int pe = nvshmem_my_pe(), npes = nvshmem_n_pes();
    const int next = (pe + 1) % npes, prev = (pe + npes - 1) % npes;
    int *target = buffer + channel * WITH_EP_CHANNEL_INTS;
    int *source = target + WITH_EP_PAYLOAD_INTS;
    for (int sequence = 1; sequence <= WITH_EP_CHANNEL_ITERATIONS; ++sequence) {
        for (int i = lane; i < WITH_EP_CHANNEL_INTS; i += 32)
            source[i] = sequence * 65536 + pe * 4096 + channel * 256 + i;
        if (sequence & 1) {
            sailshmemx_int_put_nbi_warp_with_ep(target, source, WITH_EP_CHANNEL_INTS,
                                             next, channel);
        } else {
            sailshmemx_int8_put_nbi_warp_with_ep(
                reinterpret_cast<int8_t *>(target), reinterpret_cast<int8_t *>(source),
                WITH_EP_CHANNEL_INTS * sizeof(int), next, channel);
        }
        nvshmem_fence();
        __syncwarp();
        if (lane == ((sequence & 1) ? 1 + channel % 31 : 0))
            sailshmemx_signal_op_with_ep(signals + channel, 1, NVSHMEM_SIGNAL_ADD,
                                       next, channel);
        if (lane == 0)
            nvshmem_uint64_wait_until(signals + channel, NVSHMEM_CMP_EQ, sequence);
        __syncwarp();
        for (int i = lane; i < WITH_EP_CHANNEL_INTS; i += 32) {
            const int expected = sequence * 65536 + prev * 4096 + channel * 256 + i;
            if (target[i] != expected) {
                printf("PE %d: DeepEP channel=%d sequence=%d offset=%d data=%d expected=%d\n",
                       pe, channel, sequence, i, target[i], expected);
                atomicExch(&with_ep_error_d, 1);
            }
        }
        __syncwarp();
        if (lane == 1)
            sailshmemx_signal_op_with_ep(signals + channels + channel, 1,
                                       NVSHMEM_SIGNAL_ADD, prev, channel);
        if (lane == 0)
            nvshmem_uint64_wait_until(signals + channels + channel, NVSHMEM_CMP_EQ, sequence);
        __syncwarp();
    }
}

int main(int argc, char **argv) {
    int status = 0;
    int zero = 0;
    const char *ep_num_env = getenv("SAILSHMEM_IBRC_PROXY_EP_NUM");
    const int proxy_eps = ep_num_env ? atoi(ep_num_env) : 1;
    const int second_ep = proxy_eps > 1 ? 1 : 0;
    const int channels = proxy_eps > 12 ? 12 : (proxy_eps > 0 ? proxy_eps : 1);
    /* Fetch AMOs require GDRCopy or a CPU-accessible heap in IBRC. */
    const char *fetch_env = getenv("NVSHMEMTEST_WITH_EP_FETCH");
    const int test_fetch = fetch_env && atoi(fetch_env) != 0;
    int *buffer = nullptr;
    uint64_t *signals = nullptr;

    init_with_ep_test(&argc, &argv);

    if (nvshmem_n_pes() < 2) {
        fprintf(stderr, "with_ep requires at least two PEs\n");
        status = 1;
        goto out;
    }
    HGGC_CHECK(hggcMemcpyToSymbol(with_ep_error_d, &zero, sizeof(zero), 0));
    buffer = static_cast<int *>(nvshmem_calloc(2 * WITH_EP_PAYLOAD_INTS, sizeof(int)));
    signals = static_cast<uint64_t *>(nvshmem_calloc(WITH_EP_PRODUCERS, sizeof(uint64_t)));
    if (!buffer || !signals) {
        fprintf(stderr, "Failed to allocate symmetric buffers\n");
        status = 1;
        goto out;
    }

    nvshmem_barrier_all();
    test_deepep_channels<<<channels, 32>>>(buffer, signals, channels);
    HGGC_CHECK(hggcGetLastError());
    HGGC_CHECK(hggcDeviceSynchronize());
    nvshmem_barrier_all();
    printf("PE %d: DeepEP channel handshake completed (%d channels, %d iterations)\n",
           nvshmem_my_pe(), channels, WITH_EP_CHANNEL_ITERATIONS);
    test_with_ep_kernel<<<1, 32>>>(buffer, signals, second_ep);
    HGGC_CHECK(hggcGetLastError());
    HGGC_CHECK(hggcDeviceSynchronize());
    prepare_with_ep_stress<<<1, WITH_EP_PRODUCERS>>>(buffer, signals);
    HGGC_CHECK(hggcGetLastError());
    HGGC_CHECK(hggcDeviceSynchronize());
    nvshmem_barrier_all();
    test_with_ep_stress<<<WITH_EP_PRODUCERS, 32>>>(buffer, signals, second_ep, test_fetch);
    HGGC_CHECK(hggcGetLastError());
    HGGC_CHECK(hggcDeviceSynchronize());
    check_with_ep_stress<<<1, 1>>>(buffer, signals);
    HGGC_CHECK(hggcGetLastError());
    HGGC_CHECK(hggcDeviceSynchronize());
    HGGC_CHECK(hggcMemcpyFromSymbol(&status, with_ep_error_d, sizeof(status), 0));
    printf("PE %d: with_ep publication and channel-wrap stress %s (%d producers, %d iterations)\n",
           nvshmem_my_pe(), status ? "FAIL" : "PASS", WITH_EP_PRODUCERS,
           WITH_EP_STRESS_ITERATIONS);

out:
    if (signals) nvshmem_free(signals);
    if (buffer) nvshmem_free(buffer);
    finalize_wrapper();
    return status;
}
