/*
 * Copyright (c) 2020, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#include <hggc.h>
#include <hggc_runtime.h>
#include <map>
#include <typeinfo>

#include "internal/host/util.h"
#include "non_abi/device/coll/broadcast.cuh"

template <typename T>
__global__ void broadcast_on_stream_kernel(nvshmem_team_t team, T *dest, const T *source,
                                           size_t nelems, int PE_root, int in_hggc_graph) {
#ifdef __HGGC_ARCH__
    if (!blockIdx.x)
        nvshmemi_broadcast_threadgroup<T, NVSHMEMI_THREADGROUP_BLOCK>(team, dest, source, nelems,
                                                                      PE_root);
#endif
}

std::map<std::string, size_t> nvshmemi_broadcast_maxblocksize;

template <typename T>
void nvshmemi_call_broadcast_on_stream_kernel(nvshmem_team_t team, T *dest, const T *source,
                                              size_t nelems, int PE_root, hggcStream_t stream) {
    int tmp;
    int in_hggc_graph = 0;
    std::string type_str(typeid(T).name());
    if (nvshmemi_broadcast_maxblocksize.find(type_str) == nvshmemi_broadcast_maxblocksize.end()) {
        HGGC_RUNTIME_CHECK(hggcOccupancyMaxPotentialBlockSize(
            &tmp, (int *)&nvshmemi_broadcast_maxblocksize[type_str],
            broadcast_on_stream_kernel<T>));
    }
    int num_threads_per_block = (nvshmemi_broadcast_maxblocksize[type_str] > nelems)
                                    ? nelems
                                    : nvshmemi_broadcast_maxblocksize[type_str];
    int num_blocks = 1;
    hggcStreamCaptureStatus status;
    HGGC_RUNTIME_CHECK(hggcStreamIsCapturing(stream, &status));
    if (status == hggcStreamCaptureStatusActive) in_hggc_graph = 1;

    broadcast_on_stream_kernel<T><<<num_blocks, num_threads_per_block, 0, stream>>>(
        team, dest, source, nelems, PE_root, in_hggc_graph);
    HGGC_RUNTIME_CHECK(hggcGetLastError());
}

#define INSTANTIATE_NVSHMEMI_CALL_BROADCAST_ON_STREAM_KERNEL(TYPE) \
    template void nvshmemi_call_broadcast_on_stream_kernel<TYPE>(  \
        nvshmem_team_t, TYPE *, const TYPE *, size_t, int, hggcStream_t);
INSTANTIATE_NVSHMEMI_CALL_BROADCAST_ON_STREAM_KERNEL(uint8_t)
INSTANTIATE_NVSHMEMI_CALL_BROADCAST_ON_STREAM_KERNEL(uint16_t)
INSTANTIATE_NVSHMEMI_CALL_BROADCAST_ON_STREAM_KERNEL(uint32_t)
INSTANTIATE_NVSHMEMI_CALL_BROADCAST_ON_STREAM_KERNEL(uint64_t)
INSTANTIATE_NVSHMEMI_CALL_BROADCAST_ON_STREAM_KERNEL(int8_t)
INSTANTIATE_NVSHMEMI_CALL_BROADCAST_ON_STREAM_KERNEL(int16_t)
INSTANTIATE_NVSHMEMI_CALL_BROADCAST_ON_STREAM_KERNEL(int32_t)
INSTANTIATE_NVSHMEMI_CALL_BROADCAST_ON_STREAM_KERNEL(int64_t)
INSTANTIATE_NVSHMEMI_CALL_BROADCAST_ON_STREAM_KERNEL(half)
INSTANTIATE_NVSHMEMI_CALL_BROADCAST_ON_STREAM_KERNEL(__ppu_bfloat16)
INSTANTIATE_NVSHMEMI_CALL_BROADCAST_ON_STREAM_KERNEL(float)
INSTANTIATE_NVSHMEMI_CALL_BROADCAST_ON_STREAM_KERNEL(char)
INSTANTIATE_NVSHMEMI_CALL_BROADCAST_ON_STREAM_KERNEL(double)
INSTANTIATE_NVSHMEMI_CALL_BROADCAST_ON_STREAM_KERNEL(long long)
INSTANTIATE_NVSHMEMI_CALL_BROADCAST_ON_STREAM_KERNEL(unsigned long long)
