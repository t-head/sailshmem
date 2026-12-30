/*
 * Copyright (c) 2016-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef _NVSHMEMI_IBGDA_DEVICE_H_
#define _NVSHMEMI_IBGDA_DEVICE_H_

#include <hggc_runtime.h>
#if !defined __HGGCCC_RTC__
#include <limits.h>
#else
#include <hggc/std/climits>
#endif

#include "non_abi/device/threadgroup/nvshmemi_common_device_defines.cuh"
#include "device_host_transport/nvshmem_common_ibgda.h"
#include "device_host_transport/nvshmem_common_transport.h"
#include "device_host_transport/nvshmem_constants.h"
#include "non_abi/nvshmem_build_options.h"
#include "utils_device.h"

#include <algorithm>

// #define NVSHMEM_IBGDA_DEBUG
// #define NVSHMEM_TIMEOUT_DEVICE_POLLING

#define NVSHMEMI_MIN(x, y) ((x) < (y) ? (x) : (y))
#define NVSHMEMI_MAX(x, y) ((x) > (y) ? (x) : (y))

#define NVSHMEMI_IBGDA_PTX_OPTIMIZATION_MFENCE

#ifdef NVSHMEM_IBGDA_SUPPORT_GPUMEM_ONLY
// These PTX optimizations are for GPU memory access only.
// Both data and NIC control objects must be in GPU memory.
#define NVSHMEMI_IBGDA_PTX_OPTIMIZATION_ATOMIC_READ_SET
#define NVSHMEMI_IBGDA_PTX_OPTIMIZATION_STORE_RELEASE
#endif

#define IBGDA_FULL_WARP 0xffffffffU
#define IBGDA_POLL_TIMEOUT 4000000000LLU

/* When we exceed a specific number of threads doing quiet
 * we end up with cache thrashing which causes a significant
 * perf hit. TODO: Tune this number for each supported arch.
 */
#define IBGDA_MAX_THREADS_PER_QUIET 32

// MLX5 accepts up to 1 GiB per command
#define IBGDA_MAX_TRANSFER_SIZE 1073741824LLU

#ifndef likely
#define likely(x) (__builtin_expect(!!(x), 1))
#endif

#ifndef unlikely
#define unlikely(x) (__builtin_expect(!!(x), 0))
#endif

#ifndef ACCESS_ONCE
#ifdef __clang_llvm_bitcode_lib__
#define ACCESS_ONCE(x) (*(volatile __typeof__(x) *)&(x))
#else
#define ACCESS_ONCE(x) (*(volatile typeof(x) *)&(x))
#endif
#endif

#if defined(__clang_llvm_bitcode_lib__) && !defined(__HGGCCC__)
// Plain Clang-to-HGTIX bitcode: use address_space(4) for pointer types
#define CONSTANT_ADDRESS_SPACE __attribute__((address_space(4)))
#else
// HGGC mode or hgcc: __constant__ handles memory space, no explicit AS needed
#define CONSTANT_ADDRESS_SPACE
#endif

/**
 * DO NOT use BSWAP(READ_ONCE(x)) as it could create a bug.
 * BSWAP is a pre-processor function. It will be unrolled to many READ_ONCE.
 */
#ifndef READ_ONCE
#define READ_ONCE(x) ACCESS_ONCE(x)
#endif

#ifndef WRITE_ONCE
#define WRITE_ONCE(x, v) (ACCESS_ONCE(x) = (v))
#endif

// Keep 64-bit accesses in a single instruction on ppu_15.
#ifndef WRITE_ONCE_U64
#define WRITE_ONCE_U64(x, v)                                                         \
    do {                                                                             \
        asm volatile("ppu.st.volatile.global.s64 [%0], %1;"                              \
                     : : "l"(&(x)), "l"(static_cast<uint64_t>(v)) : "memory");       \
    } while (0)
#endif

#ifndef READ_ONCE_U64
#define READ_ONCE_U64(x)                                                             \
    ({                                                                               \
        uint64_t _read_once_u64_value;                                               \
        asm volatile("ppu.ld.volatile.global.s64 %0, [%1];"                              \
                     : "=l"(_read_once_u64_value) : "l"(&(x)) : "memory");           \
        _read_once_u64_value;                                                        \
    })
#endif

/*
 * Provider implementations retain the names used by the original multi-NIC
 * device layer.  Keep the compatibility aliases local to this header so the
 * public PTG device API remains unchanged.
 */
#ifdef __HGGC_ARCH__

#ifdef NVSHMEM_TIMEOUT_DEVICE_POLLING
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE uint64_t ibgda_query_globaltimer() {
    uint64_t ret;
    asm volatile("ppu.mov.u64 %0, %globaltimer;" : "=l"(ret)::"memory");
    return ret;
}
#endif /* NVSHMEM_TIMEOUT_DEVICE_POLLING */

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE
    CONSTANT_ADDRESS_SPACE nvshmemi_ibgda_device_state_t *ibgda_get_state() {
    return &nvshmemi_ibgda_device_state_d;
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE bool ibgda_is_rc_enabled() {
    return ibgda_get_state()->num_rc_per_pe > 0;
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE bool ibgda_is_eic() {
    return nvshmemi_device_state_d.provider_type == NIC_PROVIDER_EIC;
}

/* EIC helpers are defined after the common queue-management functions. */
__device__ NVSHMEMI_STATIC int eic_ibgda_poll_cq(nvshmemi_ibgda_device_cq_t *cq,
                                                   uint64_t idx, int *error);
__device__ NVSHMEMI_STATIC uint64_t eic_ibgda_quiet(nvshmemi_ibgda_device_qp_t *qp);

// Prevent code reordering from both compiler and GPU
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void IBGDA_MFENCE() {
#ifdef NVSHMEMI_IBGDA_PTX_OPTIMIZATION_MFENCE
    asm volatile("ppu.fence.acq_rel.blk;" ::: "memory");
#else
    __threadfence_block();
#endif /* NVSHMEMI_IBGDA_PTX_OPTIMIZATION_MFENCE */
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void IBGDA_MEMBAR_NO_OPTIMIZATION() {
#ifdef NVSHMEM_IBGDA_SUPPORT_GPUMEM_ONLY
    __threadfence();
#else
    if (likely(ibgda_get_state()->nic_buf_on_gpumem))
        __threadfence();
    else
        __threadfence_system();
#endif /* NVSHMEM_IBGDA_SUPPORT_GPUMEM_ONLY */
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void IBGDA_MEMBAR() {
// st.release automatically adds membar in SASS.
#ifndef NVSHMEMI_IBGDA_PTX_OPTIMIZATION_STORE_RELEASE

#ifdef NVSHMEM_IBGDA_SUPPORT_GPUMEM_ONLY
    __threadfence();
#else
    if (likely(ibgda_get_state()->nic_buf_on_gpumem))
        __threadfence();
    else
        __threadfence_system();
#endif /* NVSHMEM_IBGDA_SUPPORT_GPUMEM_ONLY */

#endif /* NVSHMEMI_IBGDA_PTX_OPTIMIZATION_STORE_RELEASE */
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE uint32_t ibgda_get_smid() {
    uint32_t smid;
    asm("ppu.mov.u32  %0, %cuid;" : "=r"(smid));
    return smid;
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE uint32_t ibgda_get_ctaid() {
    return (blockIdx.x + blockIdx.y * gridDim.x + blockIdx.z * gridDim.x * gridDim.y);
}

template <typename T>
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void ibgda_store_relaxed(T *ptr, T val) {
    WRITE_ONCE(*ptr, val);
}

template <>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void ibgda_store_relaxed(uint8_t *ptr, uint8_t val) {
#ifdef NVSHMEMI_IBGDA_PTX_OPTIMIZATION_STORE_RELEASE
    uint16_t _val = val;
    asm volatile("ppu.st.relaxed.gpu.global.L1::no_allocate.b8 [%0], %1;" : : "l"(ptr), "h"(_val));
#elif defined(__clang_llvm_bitcode_lib__)
    // Use asm volatile to prevent LLVM DSE from eliminating WQE stores.
    // WRITE_ONCE loses volatile after inlining in the bitcode path.
    uint16_t _val = val;
    asm volatile("ppu.st.b8 [%0], %1;" : : "l"(ptr), "h"(_val));
#else
    WRITE_ONCE(*ptr, val);
#endif
}

template <>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void ibgda_store_relaxed(uint16_t *ptr, uint16_t val) {
#ifdef NVSHMEMI_IBGDA_PTX_OPTIMIZATION_STORE_RELEASE
    asm volatile("ppu.st.relaxed.gpu.global.L1::no_allocate.b16 [%0], %1;" : : "l"(ptr), "h"(val));
#elif defined(__clang_llvm_bitcode_lib__)
    asm volatile("ppu.st.b16 [%0], %1;" : : "l"(ptr), "h"(val));
#else
    WRITE_ONCE(*ptr, val);
#endif
}

template <>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void ibgda_store_relaxed(uint32_t *ptr, uint32_t val) {
#ifdef NVSHMEMI_IBGDA_PTX_OPTIMIZATION_STORE_RELEASE
    asm volatile("ppu.st.relaxed.gpu.global.L1::no_allocate.b32 [%0], %1;" : : "l"(ptr), "r"(val));
#elif defined(__clang_llvm_bitcode_lib__)
    asm volatile("ppu.st.b32 [%0], %1;" : : "l"(ptr), "r"(val));
#else
    WRITE_ONCE(*ptr, val);
#endif
}

template <>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void ibgda_store_relaxed(uint64_t *ptr, uint64_t val) {
#ifdef NVSHMEMI_IBGDA_PTX_OPTIMIZATION_STORE_RELEASE
    asm volatile("ppu.st.relaxed.gpu.global.L1::no_allocate.b64 [%0], %1;" : : "l"(ptr), "l"(val));
#elif defined(__clang_llvm_bitcode_lib__)
    asm volatile("ppu.st.b64 [%0], %1;" : : "l"(ptr), "l"(val));
#else
    WRITE_ONCE_U64(*ptr, val);
#endif
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void ibgda_store_release(uint32_t *ptr,
                                                                                  uint32_t val) {
#ifdef NVSHMEMI_IBGDA_PTX_OPTIMIZATION_STORE_RELEASE
    asm volatile("ppu.st.release.gpu.global.L1::no_allocate.b32 [%0], %1;" : : "l"(ptr), "r"(val));
#elif defined(__clang_llvm_bitcode_lib__)
    asm volatile("ppu.st.b32 [%0], %1;" : : "l"(ptr), "r"(val));
#else
    WRITE_ONCE(*ptr, val);
#endif
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void ibgda_store_release(uint64_t *ptr,
                                                                                  uint64_t val) {
#ifdef NVSHMEMI_IBGDA_PTX_OPTIMIZATION_STORE_RELEASE
    asm volatile("ppu.st.release.gpu.global.L1::no_allocate.b64 [%0], %1;" : : "l"(ptr), "l"(val));
#elif defined(__clang_llvm_bitcode_lib__)
    asm volatile("ppu.st.b64 [%0], %1;" : : "l"(ptr), "l"(val));
#else
    WRITE_ONCE_U64(*ptr, val);
#endif
}

/**
 * DO NOT use BSWAP(ibgda_atomic_read(x)) as it could create a bug.
 * See the comment near READ_ONCE.
 */
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE uint8_t ibgda_atomic_read(uint8_t *ptr) {
#ifdef NVSHMEMI_IBGDA_PTX_OPTIMIZATION_ATOMIC_READ_SET
    uint16_t ret;
    asm volatile("ppu.ld.relaxed.gpu.global.L1::no_allocate.b8 %0, [%1];" : "=h"(ret) : "l"(ptr));
    return (uint8_t)ret;
#else
    return READ_ONCE(*ptr);
#endif
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE uint16_t ibgda_atomic_read(uint16_t *ptr) {
#ifdef NVSHMEMI_IBGDA_PTX_OPTIMIZATION_ATOMIC_READ_SET
    uint16_t ret;
    asm volatile("ppu.ld.relaxed.gpu.global.L1::no_allocate.b16 %0, [%1];" : "=h"(ret) : "l"(ptr));
    return ret;
#else
    return READ_ONCE(*ptr);
#endif
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE uint32_t ibgda_atomic_read(uint32_t *ptr) {
#ifdef NVSHMEMI_IBGDA_PTX_OPTIMIZATION_ATOMIC_READ_SET
    uint32_t ret;
    asm volatile("ppu.ld.relaxed.gpu.global.L1::no_allocate.b32 %0, [%1];" : "=r"(ret) : "l"(ptr));
    return ret;
#else
    return READ_ONCE(*ptr);
#endif
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE uint64_t ibgda_atomic_read(uint64_t *ptr) {
#ifdef NVSHMEMI_IBGDA_PTX_OPTIMIZATION_ATOMIC_READ_SET
    uint64_t ret;
    asm volatile("ppu.ld.relaxed.gpu.global.L1::no_allocate.b64 %0, [%1];" : "=l"(ret) : "l"(ptr));
    return ret;
#else
    return READ_ONCE_U64(*ptr);
#endif
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void ibgda_atomic_set(int *ptr, int val) {
#ifdef NVSHMEMI_IBGDA_PTX_OPTIMIZATION_ATOMIC_READ_SET
    asm volatile("ppu.st.relaxed.gpu.global.L1::no_allocate.b32 [%0], %1;" : : "l"(ptr), "r"(val));
#else
    WRITE_ONCE(*ptr, val);
#endif
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE size_t
ibgda_cal_transfer_size(size_t req_size, size_t lchunk_size, size_t rchunk_size) {
    return NVSHMEMI_MIN(IBGDA_MAX_TRANSFER_SIZE,
                        NVSHMEMI_MIN(req_size, NVSHMEMI_MIN(rchunk_size, lchunk_size)));
}

template <threadgroup_t SCOPE>
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void ibgda_lock_acquire(int *lock) {
    if (nvshmemi_thread_id_in_threadgroup<SCOPE>() == 0)
        while (atomicCAS(lock, 0, 1) == 1);  // Wait until we get the lock.

    if (SCOPE == NVSHMEMI_THREADGROUP_THREAD)
        IBGDA_MFENCE();  // Prevent reordering before lock is acquired.

    // For other scopes, __syncwarp / __syncthreads guarantee the ordering
    nvshmemi_threadgroup_sync<SCOPE>();
}

template <threadgroup_t SCOPE>
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void ibgda_lock_release(int *lock) {
    // For other scopes, __syncwarp / __syncthreads guarantee the ordering
    nvshmemi_threadgroup_sync<SCOPE>();

    if (SCOPE == NVSHMEMI_THREADGROUP_THREAD)
        IBGDA_MFENCE();  // Prevent reordering before lock is released.

    if (nvshmemi_thread_id_in_threadgroup<SCOPE>() == 0) ibgda_atomic_set(lock, 0);
}

// Multiple threads may update get_head concurrently.
// Only the latest one w.r.t. wqe_idx is important.
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void ibgda_update_get_head(
    nvshmemi_ibgda_device_qp_t *qp, uint64_t new_get_head) {
    nvshmemi_ibgda_device_qp_management_t *mvars = &qp->mvars;
    atomicMax((unsigned long long int *)&mvars->tx_wq.get_head,
              (unsigned long long int)new_get_head);
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void ibgda_update_get_tail(
    nvshmemi_ibgda_device_qp_t *qp, uint64_t new_get_tail) {
    nvshmemi_ibgda_device_qp_management_t *mvars = &qp->mvars;
    atomicMax((unsigned long long int *)&mvars->tx_wq.get_tail,
              (unsigned long long int)new_get_tail);
}

/* Provider entry points used by common queue management. */
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE int mlx5_ibgda_poll_cq(
    nvshmemi_ibgda_device_cq_t *cq, uint64_t idx, int *error);
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE int troce_ibgda_poll_cq(
    nvshmemi_ibgda_device_cq_t *cq, uint64_t idx, int *error, uint16_t nwqes);
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void mlx5_ibgda_update_dbr(
    nvshmemi_ibgda_device_qp_t *qp, uint32_t dbrec_head);
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void mlx5_ibgda_ring_db(
    nvshmemi_ibgda_device_qp_t *qp, uint16_t prod_idx);
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void troce_ibgda_ring_db(
    nvshmemi_ibgda_device_qp_t *qp, uint16_t prod_idx);

template <bool need_strong_flush, nic_provider_type_t PROVIDER = NIC_PROVIDER_UNKNOWN>
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void ibgda_post_send(
    nvshmemi_ibgda_device_qp_t *qp, uint64_t new_prod_idx) {
    nvshmemi_ibgda_device_qp_management_t *mvars = &qp->mvars;
    uint64_t old_prod_idx;

    // Update prod_idx before ringing the db so that we know which index is needed in quiet/fence.
    ibgda_lock_acquire<NVSHMEMI_THREADGROUP_THREAD>(&mvars->post_send_lock);

    if (need_strong_flush)
        old_prod_idx = atomicMax((unsigned long long int *)&mvars->tx_wq.prod_idx,
                                 (unsigned long long int)new_prod_idx);
    else
        old_prod_idx = atomicMax_block((unsigned long long int *)&mvars->tx_wq.prod_idx,
                                       (unsigned long long int)new_prod_idx);

    if (likely(new_prod_idx > old_prod_idx)) {
        if constexpr (PROVIDER == NIC_PROVIDER_MLX5) {
            IBGDA_MEMBAR();
            mlx5_ibgda_update_dbr(qp, new_prod_idx);
            IBGDA_MEMBAR();
            mlx5_ibgda_ring_db(qp, new_prod_idx);
        } else if constexpr (PROVIDER == NIC_PROVIDER_TROCE) {
            IBGDA_MEMBAR();
            troce_ibgda_ring_db(qp, new_prod_idx);
        } else {
            if (qp->qp_type != NVSHMEMI_IBGDA_DEVICE_QP_TYPE_TROCE_RC) {
                IBGDA_MEMBAR();
                mlx5_ibgda_update_dbr(qp, new_prod_idx);
                IBGDA_MEMBAR();
                mlx5_ibgda_ring_db(qp, new_prod_idx);
            } else {
                IBGDA_MEMBAR();
                troce_ibgda_ring_db(qp, new_prod_idx);
            }
        }
    }

    ibgda_lock_release<NVSHMEMI_THREADGROUP_THREAD>(&mvars->post_send_lock);
}

template <bool need_strong_flush>
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void ibgda_proxy_post_send(
    nvshmemi_ibgda_device_qp_t *qp, uint64_t new_prod_idx) {
    nvshmemi_ibgda_device_qp_management_t *mvars = &qp->mvars;
    uint64_t old_prod_idx;

    if (need_strong_flush) {
        old_prod_idx = atomicMax((unsigned long long int *)&mvars->tx_wq.prod_idx,
                                 (unsigned long long int)new_prod_idx);
    } else {
        old_prod_idx = atomicMax_block((unsigned long long int *)&mvars->tx_wq.prod_idx,
                                       (unsigned long long int)new_prod_idx);
    }

    if (likely(new_prod_idx > old_prod_idx)) {
        atomicMax_system((unsigned long long int *)qp->tx_wq.bf,
                         (unsigned long long int)new_prod_idx);
    }
}

// If `qp` is shared among CTAs, need_strong_flush must be set to true because
// we must push prior writes from this CTA to L2 before coalescing DB.
template <bool need_strong_flush, nic_provider_type_t PROVIDER = NIC_PROVIDER_UNKNOWN>
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void ibgda_submit_requests(
    nvshmemi_ibgda_device_qp_t *qp, uint64_t base_wqe_idx, uint16_t num_wqes) {
    CONSTANT_ADDRESS_SPACE nvshmemi_ibgda_device_state_t *state = ibgda_get_state();
    nvshmemi_ibgda_device_qp_management_t *mvars = &qp->mvars;
    uint64_t mask = ~((uint64_t)(state->num_requests_in_batch - 1));

    uint64_t new_wqe_idx = base_wqe_idx + num_wqes;

    unsigned long long int *ready_idx = (unsigned long long int *)(&mvars->tx_wq.ready_head);

    // Wait for prior WQE slots to be filled first.
    // They might not be post-sent yet.
    if (need_strong_flush) {
        // membar from a different CTA does not push prior writes of this CTA.
        // We must push them out first because a different CTA might post-send for us.
        IBGDA_MEMBAR_NO_OPTIMIZATION();
        while (atomicCAS(ready_idx, (unsigned long long int)base_wqe_idx,
                         (unsigned long long int)new_wqe_idx) != base_wqe_idx);
        IBGDA_MFENCE();
    } else {
        // It is ok for those wqes to not be visible to the GPU scope yet.
        // ibgda_post_send will take care of that (if we choose to call it).
        IBGDA_MFENCE();
        while (atomicCAS_block(ready_idx, (unsigned long long int)base_wqe_idx,
                               (unsigned long long int)new_wqe_idx) != base_wqe_idx);
        IBGDA_MFENCE();
    }

    bool do_post_send =
        (new_wqe_idx == ibgda_atomic_read(&mvars->tx_wq.resv_head))  // No concurrent submissions
        || ((base_wqe_idx & mask) !=
            (new_wqe_idx & mask))  // Num of not-yet-posted wqes is beyond the threshold.
        || (num_wqes >= state->num_requests_in_batch);  // The number of wqes in this submission
                                                        // reaches the threshold.

    if (do_post_send) {
        if (!state->use_async_postsend) {
            ibgda_post_send<need_strong_flush, PROVIDER>(qp, new_wqe_idx);
        } else {
            ibgda_proxy_post_send<need_strong_flush>(qp, new_wqe_idx);
        }
    }
}

template <nic_provider_type_t PROVIDER = NIC_PROVIDER_UNKNOWN>
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE uint64_t
ibgda_quiet(nvshmemi_ibgda_device_qp_t *qp) {
    if constexpr (PROVIDER == NIC_PROVIDER_EIC) {
        return eic_ibgda_quiet(qp);
    } else {
        if constexpr (PROVIDER == NIC_PROVIDER_UNKNOWN) {
            if (ibgda_is_eic()) return eic_ibgda_quiet(qp);
        }
        uint64_t prod_idx = ibgda_atomic_read(&qp->mvars.tx_wq.ready_head);
        nvshmemi_ibgda_device_cq_t cq = *qp->tx_wq.cq;

        int err = 0;
        int status;
        if constexpr (PROVIDER == NIC_PROVIDER_TROCE) {
            status = troce_ibgda_poll_cq(&cq, prod_idx, &err, qp->tx_wq.nwqes);
#ifdef NVSHMEM_IBGDA_DEBUG
            if (status) {
                printf("troce_ibgda_poll_cq failed with error=%d.\n", err);
            }
#endif
        } else if constexpr (PROVIDER == NIC_PROVIDER_MLX5) {
            status = mlx5_ibgda_poll_cq(&cq, prod_idx, &err);
#ifdef NVSHMEM_IBGDA_DEBUG
            if (status) {
                printf("mlx5_ibgda_poll_cq failed with error=%d.\n", err);
            }
#endif
        } else {
            bool is_troce = qp->qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_TROCE_RC;
            if (is_troce) {
                status = troce_ibgda_poll_cq(&cq, prod_idx, &err, qp->tx_wq.nwqes);
            } else {
                status = mlx5_ibgda_poll_cq(&cq, prod_idx, &err);
            }
            // TODO: Integrate the error handler with the core NVSHMEM
#ifdef NVSHMEM_IBGDA_DEBUG
            if (status) {
                printf("%s_ibgda_poll_cq failed with error=%d.\n", is_troce ? "troce" : "mlx5",
                       err);
            }
#endif
        }
        assert(likely(status == 0));
        return prod_idx;
    }
}

template <nic_provider_type_t PROVIDER = NIC_PROVIDER_UNKNOWN>
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void ibgda_wait_for_slot_availability(
    nvshmemi_ibgda_device_qp_t *qp, uint64_t wqe_idx) {
    int status = 0;
    int err = 0;
    uint16_t nwqes = qp->tx_wq.nwqes;

    // We don't want wqe_idx - nwqes to wraparound.
    if (likely(wqe_idx >= nwqes)) {
        nvshmemi_ibgda_device_cq_t cq = *qp->tx_wq.cq;
        if constexpr (PROVIDER == NIC_PROVIDER_EIC) {
            status = eic_ibgda_poll_cq(&cq, wqe_idx - nwqes, &err);
            if (status) {
                printf("eic_ibgda_poll_cq failed with error=%d.\n", err);
            }
        } else if constexpr (PROVIDER == NIC_PROVIDER_TROCE) {
            status = troce_ibgda_poll_cq(&cq, wqe_idx - nwqes, &err, nwqes);
            if (status) {
                printf("troce_ibgda_poll_cq failed with error=%d.\n", err);
            }
        } else if constexpr (PROVIDER == NIC_PROVIDER_MLX5) {
            status = mlx5_ibgda_poll_cq(&cq, wqe_idx - nwqes, &err);
            if (status) {
                printf("mlx5_ibgda_poll_cq failed with error=%d.\n", err);
            }
        } else {
            const bool is_eic = ibgda_is_eic();
            const bool is_troce = qp->qp_type == NVSHMEMI_IBGDA_DEVICE_QP_TYPE_TROCE_RC;
            if (is_eic) {
                status = eic_ibgda_poll_cq(&cq, wqe_idx - nwqes, &err);
            } else if (is_troce) {
                status = troce_ibgda_poll_cq(&cq, wqe_idx - nwqes, &err, nwqes);
            } else {
                status = mlx5_ibgda_poll_cq(&cq, wqe_idx - nwqes, &err);
            }
            // TODO: Integrate the error handler with the core NVSHMEM
            if (status) {
                const char *provider = is_eic ? "eic" : (is_troce ? "troce" : "mlx5");
                printf("%s_ibgda_poll_cq failed with error=%d.\n", provider, err);
            }
        }
        assert(likely(status == 0));
    }
    IBGDA_MFENCE();
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE int ibgda_get_proxy_pe(int pe) {
    if (nvshmemi_device_state_d.enable_rail_opt == 1)
        return (pe / nvshmemi_device_state_d.node_npes) * nvshmemi_device_state_d.node_npes +
               nvshmemi_device_state_d.node_mype;
    return pe;
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE uint32_t ibgda_get_dct_id(int pe,
                                                                                   int dev_idx) {
    CONSTANT_ADDRESS_SPACE nvshmemi_ibgda_device_state_t *state = ibgda_get_state();
    uint32_t id = ibgda_get_ctaid();
    /* There are ndcts_per_pe * state->num_devices_initialized per pe. */
    uint32_t dct_id = (pe * state->ndcts_per_pe * state->num_devices_initialized) +
                      (((id % state->ndcts_per_pe) * state->num_devices_initialized) + dev_idx);
    return dct_id;
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE nvshmemi_ibgda_device_qp_t *ibgda_get_dci(
    int pe, bool *out_shared_among_ctas) {
    CONSTANT_ADDRESS_SPACE nvshmemi_ibgda_device_state_t *state = ibgda_get_state();
    uint32_t id;
    uint32_t dev_offset;
    bool shared_among_ctas = false;
    uint32_t warpid = nvshmemi_thread_id_in_threadgroup<NVSHMEMI_THREADGROUP_BLOCK>() / nvshmemi_threadgroup_size<NVSHMEMI_THREADGROUP_WARP>();

    switch (state->dci_map_type) {
        case NVSHMEMI_IBGDA_DEVICE_QP_MAP_TYPE_CTA:
            id = ibgda_get_ctaid();
            break;
        case NVSHMEMI_IBGDA_DEVICE_QP_MAP_TYPE_SM:
            id = ibgda_get_smid();
            shared_among_ctas = true;
            break;
        case NVSHMEMI_IBGDA_DEVICE_QP_MAP_TYPE_WARP:
            id = ibgda_get_ctaid() * nvshmemi_threadgroup_size<NVSHMEMI_THREADGROUP_BLOCK>() / nvshmemi_threadgroup_size<NVSHMEMI_THREADGROUP_WARP>() + warpid;
            break;
        case NVSHMEMI_IBGDA_DEVICE_QP_MAP_TYPE_DCT: {
            uint32_t dct_id;
            uint32_t group_id =
                ibgda_get_ctaid() * nvshmemi_threadgroup_size<NVSHMEMI_THREADGROUP_BLOCK>() / nvshmemi_threadgroup_size<NVSHMEMI_THREADGROUP_WARP>() + warpid;

            dct_id = ibgda_get_dct_id(pe, 0);
            id = (group_id % state->num_dct_groups) * state->ndcts_per_pe *
                     nvshmemi_device_state_d.npes * state->num_devices_initialized +
                 dct_id * state->num_devices_initialized;
            shared_among_ctas = true;
            break;
        }
        default:
            assert(0);
            break;
    }
    dev_offset = ++state->globalmem.qp_group_switches[id % state->num_qp_groups];

    /* round down */
    id = id / state->num_devices_initialized;
    /* add dev index */
    id = (id * state->num_devices_initialized) + (dev_offset % state->num_devices_initialized);

    uint32_t idx;
    if (id < state->num_exclusive_dcis)
        idx = id;
    else {
        idx = state->num_exclusive_dcis + (id % state->num_shared_dcis);
        shared_among_ctas = true;
    }

    *out_shared_among_ctas = shared_among_ctas;
    return &state->globalmem.dcis[idx];
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE nvshmemi_ibgda_device_qp_t *ibgda_get_rc(
    int pe, bool *out_shared_among_ctas, nvshmemx_qp_handle_t qp_index = NVSHMEMX_QP_DEFAULT) {
    CONSTANT_ADDRESS_SPACE nvshmemi_ibgda_device_state_t *state = ibgda_get_state();
    uint32_t rc_modulo;
    int qp_switch_group;
    int npes = nvshmemi_device_state_d.npes;
    int ndevices_initialized = state->num_devices_initialized;
    uint32_t id = qp_index;
    uint32_t idx;

    assert(pe != nvshmemi_device_state_d.mype ||
           nvshmemi_device_state_d.provider_type == NIC_PROVIDER_TROCE);

    if (qp_index == NVSHMEMX_QP_DEFAULT) {
        uint32_t warp_size = nvshmemi_threadgroup_size<NVSHMEMI_THREADGROUP_WARP>();
        uint32_t warpid =
            nvshmemi_thread_id_in_threadgroup<NVSHMEMI_THREADGROUP_BLOCK>() / warp_size;
        switch (state->rc_map_type) {
            case NVSHMEMI_IBGDA_DEVICE_QP_MAP_TYPE_CTA:
                id = ibgda_get_ctaid();
                break;
            case NVSHMEMI_IBGDA_DEVICE_QP_MAP_TYPE_SM:
                id = ibgda_get_smid();
                break;
            case NVSHMEMI_IBGDA_DEVICE_QP_MAP_TYPE_WARP:
                id = ibgda_get_ctaid() *
                         nvshmemi_threadgroup_size<NVSHMEMI_THREADGROUP_BLOCK>() / warp_size +
                     warpid;
                break;
            default:
                assert(0);
                id = 0;
        }
        rc_modulo = state->num_default_rc_per_pe * ndevices_initialized;
        if (unlikely(rc_modulo == 0)) {
            __trap();
            return nullptr;
        }
        idx = (id % rc_modulo) * npes + pe;
    } else if (qp_index == NVSHMEMX_QP_ANY) {
        rc_modulo = state->num_rc_per_pe * ndevices_initialized;
        qp_switch_group = 1;
        id = (++state->globalmem.qp_group_switches[qp_switch_group]) % rc_modulo;
        idx = id * npes + pe;
    } else {
        idx = id + pe;
    }

    *out_shared_among_ctas = true;
    return &state->globalmem.rcs[idx];
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE nvshmemi_ibgda_device_qp_t *ibgda_get_qp(
    int pe, bool *out_shared_among_ctas, nvshmemx_qp_handle_t qp_index = NVSHMEMX_QP_DEFAULT) {
    CONSTANT_ADDRESS_SPACE nvshmemi_ibgda_device_state_t *state = ibgda_get_state();

    if (ibgda_is_rc_enabled() && (pe != nvshmemi_device_state_d.mype ||
                                nvshmemi_device_state_d.provider_type == NIC_PROVIDER_TROCE))
        return ibgda_get_rc(pe, out_shared_among_ctas, qp_index);
    else
        return ibgda_get_dci(pe, out_shared_among_ctas);
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void ibgda_get_lkey(
    uint64_t addr, __be32 *lkey, size_t *chunk_size, bool *is_sysmem_scope, uint32_t dev_idx) {
    CONSTANT_ADDRESS_SPACE nvshmemi_ibgda_device_state_t *state = ibgda_get_state();
    uint64_t heap_start = (uint64_t)nvshmemi_device_state_d.heap_base;
    uint64_t heap_end = heap_start + nvshmemi_device_state_d.heap_size - 1;
    size_t max_len = 1ULL << 30;
    if (heap_start <= addr && addr <= heap_end) {
        // addr in the symmetric heap
        uint64_t idx = ((addr - heap_start) >> state->log2_hgmem_granularity) *
                           state->num_devices_initialized +
                       dev_idx;

        if (idx < NVSHMEMI_IBGDA_MAX_CONST_LKEYS) {
            CONSTANT_ADDRESS_SPACE nvshmemi_ibgda_device_key_t *device_key;
            device_key = state->constmem.lkeys + idx;

            assert(addr < device_key->next_addr);

            *lkey = device_key->key;
            *chunk_size = device_key->next_addr - addr;

        } else {
            nvshmemi_ibgda_device_key_t *device_key;
            device_key = state->globalmem.lkeys + idx - NVSHMEMI_IBGDA_MAX_CONST_LKEYS;

            assert(addr < device_key->next_addr);

            *lkey = device_key->key;
            *chunk_size = device_key->next_addr - addr;
        }

        *chunk_size = *chunk_size < max_len ? *chunk_size : max_len;
        *is_sysmem_scope = (nvshmemi_device_state_d.symmetric_heap_kind == 1);
        return;
    } else {
        // local-only addr
        nvshmemi_ibgda_device_local_only_mhandle_t *mhandle =
            state->globalmem.local_only_mhandle_head;

        while (mhandle) {
            if (mhandle->start <= addr && addr <= mhandle->end) {
                *lkey = mhandle->lkeys[dev_idx];
                *chunk_size = mhandle->end - addr + 1;
                *chunk_size = *chunk_size < max_len ? *chunk_size : max_len;
                *is_sysmem_scope = mhandle->is_sysmem_scope;
                return;
            }
            mhandle = mhandle->next;
        }
    }

    // lkey is not found.
    assert(0);
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void ibgda_get_raddr_rkey(
    uint64_t addr, int dst_pe, int proxy_pe, uint64_t *out_raddr, __be32 *out_rkey,
    size_t *out_chunk_size, uint32_t dev_idx) {
    CONSTANT_ADDRESS_SPACE nvshmemi_ibgda_device_state_t *state = ibgda_get_state();
    uint64_t heap_start = (uint64_t)nvshmemi_device_state_d.heap_base;
    uint64_t roffset = addr - heap_start;
    int npes;
    // WAR: Force reload of nvshmemi_device_state_d.npes. We may reload from L1
    // most of the time, so the performance hit is minimal.
    asm volatile("ppu.ld.b32 %0, [%1];" : "=r"(npes) : "l"(&nvshmemi_device_state_d.npes));

    uint64_t idx =
        ((roffset >> state->log2_hgmem_granularity) * npes * state->num_devices_initialized) +
        (proxy_pe * state->num_devices_initialized) + dev_idx;
    uint64_t raddr;

    if (idx < NVSHMEMI_IBGDA_MAX_CONST_RKEYS) {
        CONSTANT_ADDRESS_SPACE nvshmemi_ibgda_device_key_t *device_key;
        device_key = state->constmem.rkeys + idx;
        assert(roffset < device_key->next_addr);
        *out_rkey = device_key->key;
        *out_chunk_size = device_key->next_addr - roffset;
    } else {
        nvshmemi_ibgda_device_key_t *device_key;
        device_key = state->globalmem.rkeys + idx - NVSHMEMI_IBGDA_MAX_CONST_RKEYS;
        assert(roffset < device_key->next_addr);
        *out_rkey = device_key->key;
        *out_chunk_size = device_key->next_addr - roffset;
    }
    raddr = (uint64_t)nvshmemi_device_state_d.peer_heap_base_remote[proxy_pe] + roffset;
    if (dst_pe != proxy_pe)
        raddr += (dst_pe % nvshmemi_device_state_d.node_npes - nvshmemi_device_state_d.node_mype) *
                 nvshmemi_device_state_d.heap_size;

    *out_raddr = raddr;
}

template <nic_provider_type_t PROVIDER = NIC_PROVIDER_UNKNOWN>
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE uint64_t ibgda_reserve_wqe_slots(
    nvshmemi_ibgda_device_qp_t *qp, unsigned long long int num_wqes, bool is_qp_shared_among_ctas) {
    nvshmemi_ibgda_device_qp_management_t *mvars = &qp->mvars;
    uint64_t wqe_idx;

// OK to keep this conditional since we only support one build per major verion.
#if HGGCRT_VERSION >= 12000
    if (is_qp_shared_among_ctas)
        wqe_idx = atomicAdd((unsigned long long int *)&mvars->tx_wq.resv_head, num_wqes);
    else
        wqe_idx = atomicAdd_block((unsigned long long int *)&mvars->tx_wq.resv_head, num_wqes);
#else
    if (is_qp_shared_among_ctas)
        asm volatile("ppu.atom.relaxed.gpu.global.add.u64 %0, [%1], %2;"
                     : "=l"(wqe_idx)
                     : "l"(&mvars->tx_wq.resv_head), "l"(num_wqes));
    else
        asm volatile("ppu.atom.relaxed.blk.global.add.u64 %0, [%1], %2;"
                     : "=l"(wqe_idx)
                     : "l"(&mvars->tx_wq.resv_head), "l"(num_wqes));
#endif
    // If last slot is available, all prior slots are also available.
    ibgda_wait_for_slot_availability<PROVIDER>(qp, wqe_idx + num_wqes);
    return wqe_idx;
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE uint64_t
ibgda_reserve_ibuf_slots(nvshmemi_ibgda_device_qp_t *qp, unsigned long long int num_slots) {
    nvshmemi_ibgda_device_qp_management_t *mvars = &qp->mvars;
    uint32_t nslots = qp->ibuf.nslots;
    uint64_t base_idx = atomicAdd((unsigned long long int *)&mvars->ibuf.head, num_slots);
    uint64_t idx = base_idx + num_slots;

    // Wait until the slots become available.
    while (idx - ibgda_atomic_read(&mvars->ibuf.tail) > nslots);

    // Prevent the reordering of the above wait loop.
    IBGDA_MFENCE();

    return base_idx;
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void ibgda_release_ibuf(
    nvshmemi_ibgda_device_qp_t *qp, unsigned long long int base_idx,
    unsigned long long int num_slots) {
    nvshmemi_ibgda_device_qp_management_t *mvars = &qp->mvars;
    unsigned long long int new_idx = base_idx + num_slots;
    IBGDA_MFENCE();
    // Wait here.
    while (atomicCAS((unsigned long long int *)&mvars->ibuf.tail, (unsigned long long int)base_idx,
                     new_idx) != base_idx);
    IBGDA_MFENCE();
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE uint64_t
ibgda_get_ibuf_addr(nvshmemi_ibgda_device_qp_t *qp, uint64_t idx) {
    idx = idx & (qp->ibuf.nslots - 1);

    // buf[0] is reserved for non-fetch operations
    return (uint64_t)qp->ibuf.buf + NVSHMEMI_IBGDA_IBUF_SLOT_SIZE * (idx + 1);
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE bool ibgda_can_coalesce_warp(
    unsigned int amask, nvshmemi_ibgda_device_qp_t *qp) {
    int pred_same_qp;

    if (amask != IBGDA_FULL_WARP) return false;

    __match_all_sync(amask, qp->qpn, &pred_same_qp);
    return pred_same_qp;
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE bool ibgda_can_coalesce_warp_pe(
    unsigned int amask, int pe) {
    int pred_same_pe;

    if (amask != IBGDA_FULL_WARP) return false;

    __match_all_sync(amask, pe, &pred_same_pe);
    return pred_same_pe;
}

__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE void nvshmemi_warp_sync() {
    __syncwarp();
}

template <auto post_warp>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void ibgda_block_rma_nbi(
    void *rptr, void *lptr, size_t bytes, int dst_pe, nvshmemx_qp_handle_t qp_index) {
    if (nvshmemi_thread_id_in_threadgroup<NVSHMEMI_THREADGROUP_BLOCK>() < warpSize && bytes)
        post_warp(rptr, lptr, bytes, dst_pe, qp_index);
    nvshmemi_threadgroup_sync<NVSHMEMI_THREADGROUP_BLOCK>();
}

/* Each provider owns its wire protocol and high-level RMA/AMO implementation. */
#include "ibgda_device_mlx5.cuh"
#include "ibgda_device_troce.cuh"
#include "ibgda_device_eic.cuh"

template <nic_provider_type_t PROVIDER = NIC_PROVIDER_UNKNOWN>
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_ALWAYS_INLINE uint64_t
ibgda_quiet_with_cst(nvshmemi_ibgda_device_qp_t *qp, bool is_qp_shared_among_ctas) {
    if constexpr (PROVIDER == NIC_PROVIDER_EIC) {
        (void)is_qp_shared_among_ctas;
        return eic_ibgda_quiet(qp);
    } else if constexpr (PROVIDER == NIC_PROVIDER_MLX5) {
        return mlx5_ibgda_quiet_with_cst(qp, is_qp_shared_among_ctas);
    } else if constexpr (PROVIDER == NIC_PROVIDER_TROCE) {
        (void)is_qp_shared_among_ctas;
        return troce_ibgda_quiet_with_cst(qp);
    } else {
        switch (nvshmemi_device_state_d.provider_type) {
            case NIC_PROVIDER_EIC: return eic_ibgda_quiet(qp);
            case NIC_PROVIDER_MLX5: return mlx5_ibgda_quiet_with_cst(qp, is_qp_shared_among_ctas);
            case NIC_PROVIDER_TROCE: return troce_ibgda_quiet_with_cst(qp);
            default: assert(0 && "unsupported IBGDA provider"); return 0;
        }
    }
}

template <typename T>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void nvshmemi_ibgda_rma_p(
    void *rptr, const T value, int dst_pe, nvshmemx_qp_handle_t qp_index = NVSHMEMX_QP_DEFAULT) {
    switch (nvshmemi_device_state_d.provider_type) {
        case NIC_PROVIDER_EIC: return eic_nvshmemi_ibgda_rma_p<T>(rptr, value, dst_pe, qp_index);
        case NIC_PROVIDER_MLX5: return mlx5_nvshmemi_ibgda_rma_p<T>(rptr, value, dst_pe, qp_index);
        case NIC_PROVIDER_TROCE: return troce_nvshmemi_ibgda_rma_p<T>(rptr, value, dst_pe, qp_index);
        default: __trap();
    }
}

template <typename T>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE T
nvshmemi_ibgda_rma_g(void *rptr, int dst_pe, nvshmemx_qp_handle_t qp_index = NVSHMEMX_QP_DEFAULT) {
    switch (nvshmemi_device_state_d.provider_type) {
        case NIC_PROVIDER_EIC: return eic_nvshmemi_ibgda_rma_g<T>(rptr, dst_pe, qp_index);
        case NIC_PROVIDER_MLX5: return mlx5_nvshmemi_ibgda_rma_g<T>(rptr, dst_pe, qp_index);
        case NIC_PROVIDER_TROCE: return troce_nvshmemi_ibgda_rma_g<T>(rptr, dst_pe, qp_index);
        default: assert(0 && "unsupported IBGDA provider"); return T{};
    }
}

template <threadgroup_t SCOPE, nvshmemi_op_t channel_op>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void nvshmemi_ibgda_rma_nbi(
    void *rptr, void *lptr, size_t bytes, int dst_pe,
    nvshmemx_qp_handle_t qp_index = NVSHMEMX_QP_DEFAULT) {
    switch (nvshmemi_device_state_d.provider_type) {
        case NIC_PROVIDER_EIC: return eic_nvshmemi_ibgda_rma_nbi<SCOPE, channel_op>(rptr, lptr, bytes, dst_pe, qp_index);
        case NIC_PROVIDER_MLX5: return mlx5_nvshmemi_ibgda_rma_nbi<SCOPE, channel_op>(rptr, lptr, bytes, dst_pe, qp_index);
        case NIC_PROVIDER_TROCE: return troce_nvshmemi_ibgda_rma_nbi<SCOPE, channel_op>(rptr, lptr, bytes, dst_pe, qp_index);
        default: __trap();
    }
}

template <threadgroup_t SCOPE, nvshmemi_op_t channel_op>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void nvshmemi_ibgda_rma(
    void *rptr, void *lptr, size_t bytes, int dst_pe,
    nvshmemx_qp_handle_t qp_index = NVSHMEMX_QP_DEFAULT) {
    switch (nvshmemi_device_state_d.provider_type) {
        case NIC_PROVIDER_EIC: return eic_nvshmemi_ibgda_rma<SCOPE, channel_op>(rptr, lptr, bytes, dst_pe, qp_index);
        case NIC_PROVIDER_MLX5: return mlx5_nvshmemi_ibgda_rma<SCOPE, channel_op>(rptr, lptr, bytes, dst_pe, qp_index);
        case NIC_PROVIDER_TROCE: return troce_nvshmemi_ibgda_rma<SCOPE, channel_op>(rptr, lptr, bytes, dst_pe, qp_index);
        default: assert(0 && "unsupported IBGDA provider");
    }
}

template <typename T>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void nvshmemi_ibgda_amo_nonfetch(
    void *rptr, const T value, int pe, nvshmemi_amo_t op,
    nvshmemx_qp_handle_t qp_index = NVSHMEMX_QP_DEFAULT) {
    switch (nvshmemi_device_state_d.provider_type) {
        case NIC_PROVIDER_EIC: return eic_nvshmemi_ibgda_amo_nonfetch<T>(rptr, value, pe, op, qp_index);
        case NIC_PROVIDER_MLX5: return mlx5_nvshmemi_ibgda_amo_nonfetch<T>(rptr, value, pe, op, qp_index);
        case NIC_PROVIDER_TROCE: return troce_nvshmemi_ibgda_amo_nonfetch<T>(rptr, value, pe, op, qp_index);
        default: assert(0 && "unsupported IBGDA provider");
    }
}

template <typename T>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE T
nvshmemi_ibgda_amo_fetch(void *rptr, const T value, const T compare, int pe, nvshmemi_amo_t op,
                         nvshmemx_qp_handle_t qp_index = NVSHMEMX_QP_DEFAULT) {
    switch (nvshmemi_device_state_d.provider_type) {
        case NIC_PROVIDER_EIC: return eic_nvshmemi_ibgda_amo_fetch<T>(rptr, value, compare, pe, op, qp_index);
        case NIC_PROVIDER_MLX5: return mlx5_nvshmemi_ibgda_amo_fetch<T>(rptr, value, compare, pe, op, qp_index);
        case NIC_PROVIDER_TROCE: return troce_nvshmemi_ibgda_amo_fetch<T>(rptr, value, compare, pe, op, qp_index);
        default: assert(0 && "unsupported IBGDA provider"); return T{};
    }
}

template <threadgroup_t SCOPE>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void nvshmemi_ibgda_put_signal(
    void *rptr, void *lptr, size_t bytes, void *sig_rptr, uint64_t signal, nvshmemi_amo_t sig_op,
    int pe, bool is_nbi, nvshmemx_qp_handle_t qp_index = NVSHMEMX_QP_DEFAULT) {
    switch (nvshmemi_device_state_d.provider_type) {
        case NIC_PROVIDER_EIC: return eic_nvshmemi_ibgda_put_signal<SCOPE>(rptr, lptr, bytes, sig_rptr, signal, sig_op, pe, is_nbi, qp_index);
        case NIC_PROVIDER_MLX5: return mlx5_nvshmemi_ibgda_put_signal<SCOPE>(rptr, lptr, bytes, sig_rptr, signal, sig_op, pe, is_nbi, qp_index);
        case NIC_PROVIDER_TROCE: return troce_nvshmemi_ibgda_put_signal<SCOPE>(rptr, lptr, bytes, sig_rptr, signal, sig_op, pe, is_nbi, qp_index);
        default: assert(0 && "unsupported IBGDA provider");
    }
}

template <threadgroup_t SCOPE>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void nvshmemi_ibgda_fence() {
    switch (nvshmemi_device_state_d.provider_type) {
        case NIC_PROVIDER_EIC: return eic_nvshmemi_ibgda_fence<SCOPE>();
        case NIC_PROVIDER_MLX5: return mlx5_nvshmemi_ibgda_fence<SCOPE>();
        case NIC_PROVIDER_TROCE: return troce_nvshmemi_ibgda_fence<SCOPE>();
        default: assert(0 && "unsupported IBGDA provider");
    }
}

__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void nvshmemi_ibgda_enforce_consistency_at_target(
    bool use_membar) {
    switch (nvshmemi_device_state_d.provider_type) {
        case NIC_PROVIDER_EIC: return eic_nvshmemi_ibgda_enforce_consistency_at_target(use_membar);
        case NIC_PROVIDER_MLX5: return mlx5_nvshmemi_ibgda_enforce_consistency_at_target(use_membar);
        case NIC_PROVIDER_TROCE: return troce_nvshmemi_ibgda_enforce_consistency_at_target(use_membar);
        default: assert(0 && "unsupported IBGDA provider");
    }
}

template <nic_provider_type_t PROVIDER, bool ENFORCE_CST>
__device__ NVSHMEMI_STATIC NVSHMEMI_DEVICE_INLINE void nvshmemi_ibgda_qp_quiet_provider(
    uint32_t index_in_scope, uint32_t scope_size, int pe_hint, nvshmemx_qp_handle_t *qp_handle,
    int num_qps) {
    CONSTANT_ADDRESS_SPACE nvshmemi_ibgda_device_state_t *state = ibgda_get_state();
    nvshmemi_ibgda_device_qp_t *qp;
    int npes;
    int start_pe;
    uint32_t ndcis = state->num_shared_dcis + state->num_exclusive_dcis;
    uint32_t nrcs;

    if (pe_hint == NVSHMEMX_PE_ANY) {
        npes = nvshmemi_device_state_d.npes;
        start_pe = 0;
    } else {
        npes = 1;
        start_pe = pe_hint;
    }

    bool quiet_dcis = false;
    /* In all or default case, we need to quiet all DCIs too. */
    if (num_qps == NVSHMEMX_QP_ALL || (qp_handle && qp_handle[0] == NVSHMEMX_QP_ALL)) {
        nrcs = state->num_rc_per_pe * state->num_devices_initialized;
        quiet_dcis = true;
        qp_handle = NULL;
    } else if (num_qps == NVSHMEMX_QP_DEFAULT ||
               (qp_handle && qp_handle[0] == NVSHMEMX_QP_DEFAULT)) {
        nrcs = state->num_default_rc_per_pe * state->num_devices_initialized;
        quiet_dcis = true;
        qp_handle = NULL;
    } else {
        nrcs = num_qps > 0
                   ? NVSHMEMI_MIN((uint32_t)num_qps,
                                  state->num_rc_per_pe * state->num_devices_initialized)
                   : 0;
    }

    if (quiet_dcis) {
        for (uint32_t i = index_in_scope; i < ndcis; i += scope_size) {
            qp = &state->globalmem.dcis[i];
            if constexpr (ENFORCE_CST) {
                ibgda_quiet_with_cst<PROVIDER>(qp, true);
            } else {
                ibgda_quiet<PROVIDER>(qp);
            }
        }
    }

    // Match this up with the new qp addition APIs.
    // RC QPs are laid out QP-major (qp_idx * total_npes + pe_idx), so traverse in
    // QP-major order for contiguous accesses across threads and balanced per-wave work.
    const uint32_t total_npes = (uint32_t)nvshmemi_device_state_d.npes;
    const uint32_t total_rcs = nrcs * (uint32_t)npes;
    for (uint32_t i = index_in_scope; i < total_rcs; i += scope_size) {
        uint32_t qp_idx = i / (uint32_t)npes;
        int pe_idx = (int)(i % (uint32_t)npes) + start_pe;
        if constexpr (PROVIDER != NIC_PROVIDER_TROCE) {
            if (pe_idx == nvshmemi_device_state_d.mype) {
                continue;
            }
        }

        if (qp_handle == NULL) {
            qp = &state->globalmem.rcs[qp_idx * total_npes + (uint32_t)pe_idx];
        } else {
            qp = &state->globalmem.rcs[qp_handle[qp_idx] + pe_idx];
        }
        if constexpr (ENFORCE_CST) {
            ibgda_quiet_with_cst<PROVIDER>(qp, true);
        } else {
            ibgda_quiet<PROVIDER>(qp);
        }
    }
}

template <threadgroup_t SCOPE>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void nvshmemi_ibgda_qp_quiet(
    bool enforce_cst, int pe_hint, nvshmemx_qp_handle_t *qp_handle, int num_qps) {
    uint32_t index_in_scope = nvshmemi_thread_id_in_threadgroup<SCOPE>();
    uint32_t scope_size = nvshmemi_threadgroup_size<SCOPE>();

    scope_size =
        scope_size > IBGDA_MAX_THREADS_PER_QUIET ? IBGDA_MAX_THREADS_PER_QUIET : scope_size;
    if (index_in_scope >= scope_size) {
        return;
    }

    switch (nvshmemi_device_state_d.provider_type) {
        case NIC_PROVIDER_EIC:
            nvshmemi_ibgda_qp_quiet_provider<NIC_PROVIDER_EIC, false>(
                index_in_scope, scope_size, pe_hint, qp_handle, num_qps);
            break;
        case NIC_PROVIDER_MLX5:
            if (enforce_cst) {
                nvshmemi_ibgda_qp_quiet_provider<NIC_PROVIDER_MLX5, true>(
                    index_in_scope, scope_size, pe_hint, qp_handle, num_qps);
            } else {
                nvshmemi_ibgda_qp_quiet_provider<NIC_PROVIDER_MLX5, false>(
                    index_in_scope, scope_size, pe_hint, qp_handle, num_qps);
            }
            break;
        case NIC_PROVIDER_TROCE:
            if (enforce_cst) {
                nvshmemi_ibgda_qp_quiet_provider<NIC_PROVIDER_TROCE, true>(
                    index_in_scope, scope_size, pe_hint, qp_handle, num_qps);
            } else {
                nvshmemi_ibgda_qp_quiet_provider<NIC_PROVIDER_TROCE, false>(
                    index_in_scope, scope_size, pe_hint, qp_handle, num_qps);
            }
            break;
        default:
            assert(0 && "unsupported IBGDA provider");
            break;
    }
}

template <threadgroup_t SCOPE>
__device__ NVSHMEMI_DEVICE_ALWAYS_INLINE void nvshmemi_ibgda_qp_fence(
    int pe_hint, nvshmemx_qp_handle_t *qp_handle, int num_qps) {
    if (num_qps != 1 || qp_handle == NULL || qp_handle[0] == NVSHMEMX_QP_DEFAULT ||
        num_qps == NVSHMEMX_QP_ALL) {
        // Fence does not guarantee the completion of prior operations.
        // It is ok for GET to finish without data arrival.
        // Use ibgda_quiet here instead of ibgda_quiet_with_cst since it is cheaper.
        nvshmemi_ibgda_qp_quiet<SCOPE>(false, pe_hint, qp_handle, num_qps);
    }
    nvshmemi_threadgroup_sync<SCOPE>();
}

#endif /* __HGGC_ARCH__ */

#endif /* _NVSHMEMI_IBGDA_DEVICE_H_ */
