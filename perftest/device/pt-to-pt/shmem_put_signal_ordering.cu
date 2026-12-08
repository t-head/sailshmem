/*
 * Copyright (c) 2026, NVIDIA CORPORATION.  All rights reserved.
 *
 * See License.txt for license information.
 */

#include <stdint.h>
#include <stdio.h>

#include <hggc.h>
#include <hggc_runtime.h>

#include "utils.h"

#define DEFAULT_MESSAGE_SIZE (1UL << 20)
#define DEFAULT_ITERATIONS 16
#define ORDERING_WARP_SIZE 32
#define CONCURRENT_THREAD_WORDS 32
// Each ACK slot has one writer. SIGNAL_SET preserves the handshake without
// requiring general atomic SET support from the transport under test.
#define ACK_FAILURE_BIT (1ULL << 63)
#define SIGNAL_FAILURE_INDEX (~0ULL)

enum ordering_scope_t {
    ORDERING_SCOPE_THREAD = 0,
    ORDERING_SCOPE_WARP,
    ORDERING_SCOPE_BLOCK
};

struct ordering_failure_t {
    uint64_t error_count;
    uint64_t first_epoch;
    uint64_t first_index;
    uint64_t expected;
    uint64_t actual;
    uint64_t observed_signal;
    uint64_t remote_failed;
};

__device__ __forceinline__ uint64_t ordering_pattern(uint64_t epoch, uint64_t index) {
    uint64_t value = (epoch * 0x9e3779b97f4a7c15ULL) ^
                     ((index + 1) * 0xd1b54a32d192ed03ULL) ^ 0xa5a5a5a5a5a5a5a5ULL;
    return value ? value : 0xffffffffffffffffULL;
}

__device__ __forceinline__ uint64_t concurrent_ordering_pattern(uint64_t epoch, uint64_t lane,
                                                                 uint64_t index) {
    return ordering_pattern(epoch, index) ^ ((lane + 1) * 0x94d049bb133111ebULL);
}

__device__ __forceinline__ void record_ordering_failure(ordering_failure_t *failure,
                                                         uint64_t epoch, uint64_t index,
                                                         uint64_t expected, uint64_t actual,
                                                         uint64_t observed_signal) {
    if (failure->error_count == 0) {
        failure->first_epoch = epoch;
        failure->first_index = index;
        failure->expected = expected;
        failure->actual = actual;
        failure->observed_signal = observed_signal;
    }
    failure->error_count++;
}

template <int SCOPE>
__device__ __forceinline__ void issue_put_signal_nbi(void *dest, const void *source, size_t bytes,
                                                      uint64_t *signal_addr,
                                                      uint64_t signal_value, int signal_op) {
    if (SCOPE == ORDERING_SCOPE_THREAD) {
        nvshmem_putmem_signal_nbi(dest, source, bytes, signal_addr, signal_value, signal_op, 1);
    } else if (SCOPE == ORDERING_SCOPE_WARP) {
        nvshmemx_putmem_signal_nbi_warp(dest, source, bytes, signal_addr, signal_value, signal_op,
                                        1);
    } else {
        nvshmemx_putmem_signal_nbi_block(dest, source, bytes, signal_addr, signal_value, signal_op,
                                         1);
    }
}

template <int SCOPE, int SIGNAL_OP>
__global__ void put_signal_ordering_kernel(uint64_t *payload, uint64_t *signal_addr,
                                           uint64_t *ack_addr, ordering_failure_t *failure,
                                           size_t words, uint64_t rounds, int mype) {
    const int tid = threadIdx.x;

    if (mype == 0) {
        for (uint64_t epoch = 1; epoch <= rounds; epoch++) {
            for (size_t i = tid; i < words; i += blockDim.x) {
                payload[i] = ordering_pattern(epoch, i);
            }

            /* All source writes must be complete before the threadgroup issues the PUT. */
            __syncthreads();

            const uint64_t signal_value = (SIGNAL_OP == NVSHMEM_SIGNAL_ADD) ? 1 : epoch;
            issue_put_signal_nbi<SCOPE>(payload, payload, words * sizeof(uint64_t), signal_addr,
                                        signal_value, SIGNAL_OP);

            /* The source cannot be reused until PE 1 has observed and checked this epoch. */
            if (tid == 0) {
                uint64_t ack = nvshmem_signal_wait_until(ack_addr, NVSHMEM_CMP_GE, epoch);
                if (epoch == rounds && (ack & ACK_FAILURE_BIT)) failure->remote_failed = 1;
                /* The receiver has already sampled this epoch. A quiet here cannot mask the
                 * ordering observation, but makes source reuse safe on a failing provider. */
                nvshmem_quiet();
            }
            __syncthreads();
        }
    } else if (tid == 0) {
        volatile uint64_t *received = payload;

        for (uint64_t epoch = 1; epoch <= rounds; epoch++) {
            /*
             * This wait must be followed immediately by payload loads. In particular, do not
             * add quiet, a host/stream synchronization, or an NVSHMEM barrier before validation:
             * those would mask PUT -> SIGNAL ordering failures.
             */
            uint64_t observed =
                nvshmem_signal_wait_until(signal_addr, NVSHMEM_CMP_GE, epoch);

            if (observed != epoch) {
                record_ordering_failure(failure, epoch, SIGNAL_FAILURE_INDEX, epoch, observed,
                                        observed);
            }

            /* Inspect the tail first, then walk backwards. A forward scan of a large transfer
             * can let a late payload catch up after an incorrectly early signal. */
            for (size_t remaining = words; remaining > 0; remaining--) {
                size_t i = remaining - 1;
                uint64_t expected = ordering_pattern(epoch, i);
                uint64_t actual = received[i];
                if (actual != expected) {
                    record_ordering_failure(failure, epoch, i, expected, actual, observed);
                }
            }

            uint64_t ack = epoch;
            if (epoch == rounds && failure->error_count) ack |= ACK_FAILURE_BIT;
            nvshmemx_signal_op(ack_addr, ack, NVSHMEM_SIGNAL_SET, 0);
        }
    }
}

template <int SIGNAL_OP>
__global__ void put_signal_concurrent_thread_kernel(
    uint64_t *payload, uint64_t *signal_addr, uint64_t *ack_addr,
    ordering_failure_t *failures, size_t words_per_lane, uint64_t rounds, int mype) {
    const int lane = threadIdx.x;
    uint64_t *lane_payload = payload + (size_t)lane * words_per_lane;
    uint64_t *lane_signal = signal_addr + lane;
    uint64_t *lane_ack = ack_addr + lane;
    ordering_failure_t *failure = failures + lane;

    if (mype == 0) {
        for (uint64_t epoch = 1; epoch <= rounds; epoch++) {
            for (size_t i = 0; i < words_per_lane; i++) {
                lane_payload[i] = concurrent_ordering_pattern(epoch, lane, i);
            }
            __syncwarp();

            const uint64_t signal_value =
                (SIGNAL_OP == NVSHMEM_SIGNAL_ADD)
                    ? 1
                    : epoch * (uint64_t)(2 * ORDERING_WARP_SIZE) + (uint64_t)lane + 1;
            nvshmem_putmem_signal_nbi(lane_payload, lane_payload,
                                      words_per_lane * sizeof(uint64_t), lane_signal,
                                      signal_value, SIGNAL_OP, 1);

            uint64_t ack = nvshmem_signal_wait_until(lane_ack, NVSHMEM_CMP_GE, epoch);
            if (epoch == rounds && (ack & ACK_FAILURE_BIT)) failure->remote_failed = 1;
            __syncwarp();

            /* One thread drains all QPs only after PE 1 has sampled every lane. */
            if (lane == 0) nvshmem_quiet();
            __syncwarp();
        }
    } else {
        volatile uint64_t *received = lane_payload;

        for (uint64_t epoch = 1; epoch <= rounds; epoch++) {
            uint64_t expected_signal;
            uint64_t observed;
            if (SIGNAL_OP == NVSHMEM_SIGNAL_ADD) {
                expected_signal = epoch;
                observed = nvshmem_signal_wait_until(lane_signal, NVSHMEM_CMP_GE,
                                                     expected_signal);
            } else {
                expected_signal =
                    epoch * (uint64_t)(2 * ORDERING_WARP_SIZE) + (uint64_t)lane + 1;
                uint64_t previous_signal =
                    epoch == 1
                        ? 0
                        : (epoch - 1) * (uint64_t)(2 * ORDERING_WARP_SIZE) +
                              (uint64_t)lane + 1;
                observed = nvshmem_signal_wait_until(lane_signal, NVSHMEM_CMP_NE,
                                                     previous_signal);
            }

            if (observed != expected_signal) {
                record_ordering_failure(failure, epoch, SIGNAL_FAILURE_INDEX, expected_signal,
                                        observed, observed);
            }

            for (size_t remaining = words_per_lane; remaining > 0; remaining--) {
                size_t i = remaining - 1;
                uint64_t expected = concurrent_ordering_pattern(epoch, lane, i);
                uint64_t actual = received[i];
                if (actual != expected) {
                    record_ordering_failure(failure, epoch, i, expected, actual, observed);
                }
            }

            uint64_t ack = epoch;
            if (epoch == rounds && failure->error_count) ack |= ACK_FAILURE_BIT;
            nvshmemx_signal_op(lane_ack, ack, NVSHMEM_SIGNAL_SET, 0);
            __syncwarp();
        }
    }
}

/*
 * Start the host-on-stream case collectively so that PE 1 is already polling the
 * signal while PE 0 queues the host relay behind its first source fill. The two
 * branches intentionally have different lifetimes: PE 0 exits after filling the
 * first epoch, while PE 1 validates every epoch before sending its ACK.
 */
__global__ void put_signal_host_stream_start_kernel(
    uint64_t *payload, uint64_t *signal_addr, uint64_t *ack_addr,
    ordering_failure_t *failure, size_t words, uint64_t rounds, int mype) {
    const int tid = threadIdx.x;

    if (mype == 0) {
        /* Do not let the fill (and therefore the following stream-ordered
         * relay) start until PE 1 has entered this kernel. Reuse ACK value 1
         * in a separate symmetric slot as a one-time ready handshake. */
        if (tid == 0) {
            nvshmem_signal_wait_until(ack_addr + 1, NVSHMEM_CMP_GE, 1);
        }
        __syncthreads();

        for (size_t i = tid; i < words; i += blockDim.x) {
            payload[i] = ordering_pattern(1, i);
        }
    } else if (tid == 0) {
        volatile uint64_t *received = payload;

        /* Tell PE 0 that the receiver kernel is resident before it fills and
         * queues the host relay. Slot 0 remains reserved for real ACKs. */
        nvshmemx_signal_op(ack_addr + 1, 1, NVSHMEM_SIGNAL_SET, 0);

        for (uint64_t epoch = 1; epoch <= rounds; epoch++) {
            /* Do not insert a quiet, barrier, or host synchronization between
             * this observation and the payload loads below. */
            uint64_t observed =
                nvshmem_signal_wait_until(signal_addr, NVSHMEM_CMP_GE, epoch);

            if (observed != epoch) {
                record_ordering_failure(failure, epoch, SIGNAL_FAILURE_INDEX, epoch,
                                        observed, observed);
            }

            for (size_t remaining = words; remaining > 0; remaining--) {
                size_t i = remaining - 1;
                uint64_t expected = ordering_pattern(epoch, i);
                uint64_t actual = received[i];
                if (actual != expected) {
                    record_ordering_failure(failure, epoch, i, expected, actual,
                                            observed);
                }
            }

            uint64_t ack = epoch;
            if (epoch == rounds && failure->error_count) ack |= ACK_FAILURE_BIT;
            nvshmemx_signal_op(ack_addr, ack, NVSHMEM_SIGNAL_SET, 0);
        }
    }
}

__global__ void put_signal_host_stream_fill_kernel(uint64_t *payload, size_t words,
                                                    uint64_t epoch) {
    const int tid = threadIdx.x;
    for (size_t i = tid; i < words; i += blockDim.x) {
        payload[i] = ordering_pattern(epoch, i);
    }
}

__global__ void put_signal_host_stream_ack_kernel(uint64_t *ack_addr,
                                                   ordering_failure_t *failure,
                                                   uint64_t epoch, uint64_t rounds) {
    if (threadIdx.x == 0) {
        uint64_t ack = nvshmem_signal_wait_until(ack_addr, NVSHMEM_CMP_GE, epoch);
        if (epoch == rounds && (ack & ACK_FAILURE_BIT)) failure->remote_failed = 1;

        /* PE 1 has already sampled the payload before sending the ACK, so this
         * quiet cannot mask this epoch's ordering result. It only makes source
         * reuse by the next queued fill safe on a failing provider. */
        nvshmem_quiet();
    }
}

static const char *scope_name(int scope) {
    if (scope == ORDERING_SCOPE_THREAD) return "thread";
    if (scope == ORDERING_SCOPE_WARP) return "warp";
    return "block";
}

static const char *signal_op_name(int signal_op) {
    return signal_op == NVSHMEM_SIGNAL_SET ? "set" : "add";
}

static bool should_run_scope(int scope) {
    return threadgroup_scope.type == NVSHMEM_ALL_SCOPES ||
           (scope == ORDERING_SCOPE_THREAD && threadgroup_scope.type == NVSHMEM_THREAD) ||
           (scope == ORDERING_SCOPE_WARP && threadgroup_scope.type == NVSHMEM_WARP) ||
           (scope == ORDERING_SCOPE_BLOCK && threadgroup_scope.type == NVSHMEM_BLOCK);
}

static int launch_ordering_case(int scope, int signal_op, uint64_t *payload,
                                uint64_t *signal_addr, uint64_t *ack_addr,
                                ordering_failure_t *failure, size_t words, uint64_t rounds,
                                int mype, hggcStream_t stream) {
    const void *kernel = NULL;
    int launch_threads = 1;

    if (scope == ORDERING_SCOPE_THREAD) {
        kernel = signal_op == NVSHMEM_SIGNAL_SET
                     ? (const void *)put_signal_ordering_kernel<ORDERING_SCOPE_THREAD,
                                                                 NVSHMEM_SIGNAL_SET>
                     : (const void *)put_signal_ordering_kernel<ORDERING_SCOPE_THREAD,
                                                                 NVSHMEM_SIGNAL_ADD>;
    } else if (scope == ORDERING_SCOPE_WARP) {
        launch_threads = ORDERING_WARP_SIZE;
        kernel = signal_op == NVSHMEM_SIGNAL_SET
                     ? (const void *)put_signal_ordering_kernel<ORDERING_SCOPE_WARP,
                                                                 NVSHMEM_SIGNAL_SET>
                     : (const void *)put_signal_ordering_kernel<ORDERING_SCOPE_WARP,
                                                                 NVSHMEM_SIGNAL_ADD>;
    } else {
        launch_threads = (int)threads_per_block;
        kernel = signal_op == NVSHMEM_SIGNAL_SET
                     ? (const void *)put_signal_ordering_kernel<ORDERING_SCOPE_BLOCK,
                                                                 NVSHMEM_SIGNAL_SET>
                     : (const void *)put_signal_ordering_kernel<ORDERING_SCOPE_BLOCK,
                                                                 NVSHMEM_SIGNAL_ADD>;
    }

    void *args[] = {&payload, &signal_addr, &ack_addr, &failure, &words, &rounds, &mype};
    return SAILSHMEMX_COLL_LAUNCH_WRAPPER(kernel, 1, launch_threads, args, 0, stream);
}

static int launch_concurrent_thread_case(int signal_op, uint64_t *payload,
                                         uint64_t *signal_addr, uint64_t *ack_addr,
                                         ordering_failure_t *failure, uint64_t rounds,
                                         int mype, hggcStream_t stream) {
    const void *kernel =
        signal_op == NVSHMEM_SIGNAL_SET
            ? (const void *)put_signal_concurrent_thread_kernel<NVSHMEM_SIGNAL_SET>
            : (const void *)put_signal_concurrent_thread_kernel<NVSHMEM_SIGNAL_ADD>;
    size_t words_per_lane = CONCURRENT_THREAD_WORDS;
    void *args[] = {&payload, &signal_addr, &ack_addr, &failure, &words_per_lane, &rounds, &mype};
    return SAILSHMEMX_COLL_LAUNCH_WRAPPER(kernel, 1, ORDERING_WARP_SIZE, args, 0, stream);
}

static int launch_host_stream_start_case(uint64_t *payload, uint64_t *signal_addr,
                                         uint64_t *ack_addr,
                                         ordering_failure_t *failure, size_t words,
                                         uint64_t rounds, int mype,
                                         hggcStream_t stream) {
    void *args[] = {&payload, &signal_addr, &ack_addr, &failure, &words, &rounds, &mype};
    return SAILSHMEMX_COLL_LAUNCH_WRAPPER(
        (const void *)put_signal_host_stream_start_kernel, 1, ORDERING_WARP_SIZE,
        args, 0, stream);
}

static int launch_host_stream_fill(uint64_t *payload, size_t words, uint64_t epoch,
                                   hggcStream_t stream) {
    void *args[] = {&payload, &words, &epoch};
    return SAILSHMEMX_LAUNCH_WRAPPER(
        put_signal_host_stream_fill_kernel, 1, ORDERING_WARP_SIZE,
        args, 0, stream);
}

static int launch_host_stream_ack_wait(uint64_t *ack_addr,
                                       ordering_failure_t *failure,
                                       uint64_t epoch, uint64_t rounds,
                                       hggcStream_t stream) {
    void *args[] = {&ack_addr, &failure, &epoch, &rounds};
    return SAILSHMEMX_LAUNCH_WRAPPER(
        put_signal_host_stream_ack_kernel, 1, 1, args, 0, stream);
}

int main(int argc, char **argv) {
    uint64_t *payload = NULL;
    uint64_t *signal_addr = NULL;
    uint64_t *ack_addr = NULL;
    ordering_failure_t *failure = NULL;
    hggcStream_t stream = NULL;
    bool stream_created = false;
    int failed_cases = 0;
    int mype = -1;

    /* Keep the permanent default quick; -b/-e select large cross-chunk messages. */
    min_size = DEFAULT_MESSAGE_SIZE;
    max_size = DEFAULT_MESSAGE_SIZE;
    iters = DEFAULT_ITERATIONS;
    warmup_iters = 0;
    step_factor = 2;
    read_args(argc, argv);

    if (min_size == 0 || min_size > max_size ||
        max_size > SIZE_MAX - (sizeof(uint64_t) - 1) || iters == 0 ||
        iters > (UINT64_MAX - ORDERING_WARP_SIZE) /
                    (2 * ORDERING_WARP_SIZE) ||
        (min_size != max_size && step_factor < 2) ||
        threads_per_block == 0) {
        fprintf(stderr, "Invalid size, iteration, step, or block-thread argument\n");
        return 2;
    }

    init_wrapper(&argc, &argv);
    mype = nvshmem_my_pe();

    if (nvshmem_n_pes() != 2) {
        if (mype == 0) fprintf(stderr, "This test requires exactly two PEs\n");
        failed_cases = 1;
        goto finalize;
    }

    {
        size_t allocation_words =
            (max_size + sizeof(uint64_t) - 1) / sizeof(uint64_t);
        const size_t concurrent_words = ORDERING_WARP_SIZE * CONCURRENT_THREAD_WORDS;
        if (allocation_words < concurrent_words) allocation_words = concurrent_words;
        payload = (uint64_t *)nvshmem_malloc(allocation_words * sizeof(uint64_t));
    }
    signal_addr = (uint64_t *)nvshmem_malloc(ORDERING_WARP_SIZE * sizeof(uint64_t));
    ack_addr = (uint64_t *)nvshmem_malloc(ORDERING_WARP_SIZE * sizeof(uint64_t));
    HGGC_CHECK(hggcMalloc((void **)&failure,
                          ORDERING_WARP_SIZE * sizeof(*failure)));
    HGGC_CHECK(hggcStreamCreateWithFlags(&stream, hggcStreamNonBlocking));
    stream_created = true;

    if (!payload || !signal_addr || !ack_addr || !failure) {
        fprintf(stderr, "PE %d: buffer allocation failed\n", mype);
        failed_cases = 1;
        goto finalize;
    }

    for (int scope = ORDERING_SCOPE_THREAD; scope <= ORDERING_SCOPE_BLOCK; scope++) {
        if (!should_run_scope(scope)) continue;

        for (int op_index = 0; op_index < 2; op_index++) {
            const int signal_op = op_index == 0 ? NVSHMEM_SIGNAL_SET : NVSHMEM_SIGNAL_ADD;
            size_t requested_size = min_size;

            while (true) {
                const size_t words =
                    (requested_size + sizeof(uint64_t) - 1) / sizeof(uint64_t);
                const size_t bytes = words * sizeof(uint64_t);
                ordering_failure_t host_failure = {};

                HGGC_CHECK(hggcMemset(payload, 0, bytes));
                HGGC_CHECK(hggcMemset(signal_addr, 0,
                                      ORDERING_WARP_SIZE * sizeof(*signal_addr)));
                HGGC_CHECK(hggcMemset(ack_addr, 0,
                                      ORDERING_WARP_SIZE * sizeof(*ack_addr)));
                HGGC_CHECK(hggcMemset(failure, 0,
                                      ORDERING_WARP_SIZE * sizeof(*failure)));
                HGGC_CHECK(hggcDeviceSynchronize());
                nvshmem_barrier_all();

                int status = launch_ordering_case(scope, signal_op, payload, signal_addr, ack_addr,
                                                  failure, words, (uint64_t)iters, mype, stream);
                if (status != NVSHMEMX_SUCCESS) {
                    fprintf(stderr, "PE %d: collective launch failed: %d\n", mype, status);
                    failed_cases++;
                    goto finalize;
                }

                HGGC_CHECK(hggcStreamSynchronize(stream));
                HGGC_CHECK(hggcGetLastError());
                HGGC_CHECK(hggcMemcpy(&host_failure, failure, sizeof(host_failure),
                                      hggcMemcpyDeviceToHost));
                nvshmem_barrier_all();

                if (host_failure.error_count || host_failure.remote_failed) {
                    failed_cases++;
                    if (host_failure.error_count) {
                        fprintf(stderr,
                                "FAIL pe=%d scope=%s op=%s bytes=%zu errors=%llu epoch=%llu "
                                "index=%llu expected=%#llx actual=%#llx signal=%llu\n",
                                mype, scope_name(scope), signal_op_name(signal_op), bytes,
                                (unsigned long long)host_failure.error_count,
                                (unsigned long long)host_failure.first_epoch,
                                (unsigned long long)host_failure.first_index,
                                (unsigned long long)host_failure.expected,
                                (unsigned long long)host_failure.actual,
                                (unsigned long long)host_failure.observed_signal);
                    } else if (mype == 0) {
                        fprintf(stderr,
                                "FAIL scope=%s op=%s bytes=%zu: receiver reported ordering "
                                "mismatch\n",
                                scope_name(scope), signal_op_name(signal_op), bytes);
                    }
                } else if (mype == 0) {
                    printf("PASS scope=%s op=%s bytes=%zu rounds=%zu\n", scope_name(scope),
                           signal_op_name(signal_op), bytes, iters);
                }

                if (requested_size == max_size) break;
                if (requested_size > max_size / step_factor) {
                    requested_size = max_size;
                } else {
                    requested_size *= step_factor;
                    if (requested_size > max_size) requested_size = max_size;
                }
            }

            if (scope == ORDERING_SCOPE_THREAD) {
                ordering_failure_t host_failures[ORDERING_WARP_SIZE] = {};
                const size_t concurrent_bytes =
                    ORDERING_WARP_SIZE * CONCURRENT_THREAD_WORDS * sizeof(uint64_t);

                HGGC_CHECK(hggcMemset(payload, 0, concurrent_bytes));
                HGGC_CHECK(hggcMemset(signal_addr, 0,
                                      ORDERING_WARP_SIZE * sizeof(*signal_addr)));
                HGGC_CHECK(hggcMemset(ack_addr, 0,
                                      ORDERING_WARP_SIZE * sizeof(*ack_addr)));
                HGGC_CHECK(hggcMemset(failure, 0,
                                      ORDERING_WARP_SIZE * sizeof(*failure)));
                HGGC_CHECK(hggcDeviceSynchronize());
                nvshmem_barrier_all();

                int status = launch_concurrent_thread_case(
                    signal_op, payload, signal_addr, ack_addr, failure, (uint64_t)iters,
                    mype, stream);
                if (status != NVSHMEMX_SUCCESS) {
                    fprintf(stderr, "PE %d: concurrent thread launch failed: %d\n", mype,
                            status);
                    failed_cases++;
                    goto finalize;
                }

                HGGC_CHECK(hggcStreamSynchronize(stream));
                HGGC_CHECK(hggcGetLastError());
                HGGC_CHECK(hggcMemcpy(host_failures, failure, sizeof(host_failures),
                                      hggcMemcpyDeviceToHost));
                nvshmem_barrier_all();

                bool case_failed = false;
                for (int lane = 0; lane < ORDERING_WARP_SIZE; lane++) {
                    const ordering_failure_t &lane_failure = host_failures[lane];
                    if (!lane_failure.error_count && !lane_failure.remote_failed) continue;
                    case_failed = true;
                    fprintf(stderr,
                            "FAIL pe=%d scope=thread-concurrent lane=%d op=%s bytes=%zu "
                            "errors=%llu epoch=%llu index=%llu expected=%#llx actual=%#llx "
                            "signal=%llu remote_failed=%llu\n",
                            mype, lane, signal_op_name(signal_op),
                            (size_t)CONCURRENT_THREAD_WORDS * sizeof(uint64_t),
                            (unsigned long long)lane_failure.error_count,
                            (unsigned long long)lane_failure.first_epoch,
                            (unsigned long long)lane_failure.first_index,
                            (unsigned long long)lane_failure.expected,
                            (unsigned long long)lane_failure.actual,
                            (unsigned long long)lane_failure.observed_signal,
                            (unsigned long long)lane_failure.remote_failed);
                }
                if (case_failed) {
                    failed_cases++;
                } else if (mype == 0) {
                    printf("PASS scope=thread-concurrent op=%s bytes-per-lane=%zu "
                           "lanes=%d rounds=%zu\n",
                           signal_op_name(signal_op),
                           (size_t)CONCURRENT_THREAD_WORDS * sizeof(uint64_t),
                           ORDERING_WARP_SIZE, iters);
                }
            }
        }
    }

    /* Host NBI-on-stream exercises the host-to-device relay path independently
     * of the device threadgroup scope selected with -s. */
    for (int op_index = 0; op_index < 2; op_index++) {
        const int signal_op =
            op_index == 0 ? NVSHMEM_SIGNAL_SET : NVSHMEM_SIGNAL_ADD;
        size_t requested_size = min_size;

        while (true) {
            const size_t words =
                (requested_size + sizeof(uint64_t) - 1) / sizeof(uint64_t);
            const size_t bytes = words * sizeof(uint64_t);
            ordering_failure_t host_failure = {};

            HGGC_CHECK(hggcMemset(payload, 0, bytes));
            HGGC_CHECK(hggcMemset(signal_addr, 0,
                                  ORDERING_WARP_SIZE * sizeof(*signal_addr)));
            HGGC_CHECK(hggcMemset(ack_addr, 0,
                                  ORDERING_WARP_SIZE * sizeof(*ack_addr)));
            HGGC_CHECK(hggcMemset(failure, 0,
                                  ORDERING_WARP_SIZE * sizeof(*failure)));
            HGGC_CHECK(hggcDeviceSynchronize());
            nvshmem_barrier_all();

            int status = launch_host_stream_start_case(
                payload, signal_addr, ack_addr, failure, words,
                (uint64_t)iters, mype, stream);
            if (status != NVSHMEMX_SUCCESS) {
                fprintf(stderr, "PE %d: host-on-stream start launch failed: %d\n",
                        mype, status);
                failed_cases++;
                goto finalize;
            }

            if (mype == 0) {
                for (uint64_t epoch = 1; epoch <= (uint64_t)iters; epoch++) {
                    if (epoch > 1) {
                        status = launch_host_stream_fill(payload, words, epoch, stream);
                        if (status != NVSHMEMX_SUCCESS) {
                            fprintf(stderr,
                                    "PE 0: host-on-stream fill launch failed: %d\n",
                                    status);
                            failed_cases++;
                            goto finalize;
                        }
                    }

                    const uint64_t signal_value =
                        signal_op == NVSHMEM_SIGNAL_ADD ? 1 : epoch;
                    nvshmemx_putmem_signal_nbi_on_stream(
                        payload, payload, bytes, signal_addr, signal_value,
                        signal_op, 1, stream);

                    status = launch_host_stream_ack_wait(
                        ack_addr, failure, epoch, (uint64_t)iters, stream);
                    if (status != NVSHMEMX_SUCCESS) {
                        fprintf(stderr,
                                "PE 0: host-on-stream ACK launch failed: %d\n",
                                status);
                        failed_cases++;
                        goto finalize;
                    }
                }
            }

            HGGC_CHECK(hggcStreamSynchronize(stream));
            HGGC_CHECK(hggcGetLastError());
            HGGC_CHECK(hggcMemcpy(&host_failure, failure, sizeof(host_failure),
                                  hggcMemcpyDeviceToHost));
            nvshmem_barrier_all();

            if (host_failure.error_count || host_failure.remote_failed) {
                failed_cases++;
                if (host_failure.error_count) {
                    fprintf(stderr,
                            "FAIL pe=%d scope=host-on-stream op=%s bytes=%zu "
                            "errors=%llu epoch=%llu index=%llu expected=%#llx "
                            "actual=%#llx signal=%llu\n",
                            mype, signal_op_name(signal_op), bytes,
                            (unsigned long long)host_failure.error_count,
                            (unsigned long long)host_failure.first_epoch,
                            (unsigned long long)host_failure.first_index,
                            (unsigned long long)host_failure.expected,
                            (unsigned long long)host_failure.actual,
                            (unsigned long long)host_failure.observed_signal);
                } else if (mype == 0) {
                    fprintf(stderr,
                            "FAIL scope=host-on-stream op=%s bytes=%zu: receiver "
                            "reported ordering mismatch\n",
                            signal_op_name(signal_op), bytes);
                }
            } else if (mype == 0) {
                printf("PASS scope=host-on-stream op=%s bytes=%zu rounds=%zu\n",
                       signal_op_name(signal_op), bytes, iters);
            }

            if (requested_size == max_size) break;
            if (requested_size > max_size / step_factor) {
                requested_size = max_size;
            } else {
                requested_size *= step_factor;
                if (requested_size > max_size) requested_size = max_size;
            }
        }
    }

finalize:
    if (stream_created) HGGC_CHECK(hggcStreamDestroy(stream));
    if (failure) HGGC_CHECK(hggcFree(failure));
    if (payload) nvshmem_free(payload);
    if (signal_addr) nvshmem_free(signal_addr);
    if (ack_addr) nvshmem_free(ack_addr);
    finalize_wrapper();

    return failed_cases ? 1 : 0;
}
