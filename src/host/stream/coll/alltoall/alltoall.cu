/*
 * Copyright (c) 2021, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#include <hggc.h>
#include <hggc_runtime.h>
#include <map>
#include <string>
#include <typeinfo>

#include "internal/host/util.h"
#include "non_abi/device/coll/alltoall.cuh"

template <typename TYPE>
__global__ void alltoall_on_stream_kernel(nvshmem_team_t team, TYPE *dest, const TYPE *source,
                                          size_t nelems, int in_hggc_graph) {
#ifdef __HGGC_ARCH__
    if (!blockIdx.x) {
        nvshmemi_alltoall_threadgroup<TYPE, NVSHMEMI_THREADGROUP_BLOCK>(team, dest, source, nelems);
    }
#endif
}

std::map<std::string, size_t> nvshmemi_alltoall_maxblocksize;

template <typename TYPE>
void nvshmemi_call_alltoall_on_stream_kernel(nvshmem_team_t team, TYPE *dest, const TYPE *source,
                                             size_t nelems, hggcStream_t stream) {
    int tmp;
    std::string type_str(typeid(TYPE).name());
    int in_hggc_graph = 0;
    if (nvshmemi_alltoall_maxblocksize.find(type_str) == nvshmemi_alltoall_maxblocksize.end()) {
        HGGC_RUNTIME_CHECK(hggcOccupancyMaxPotentialBlockSize(
            &tmp, (int *)&nvshmemi_alltoall_maxblocksize[type_str],
            alltoall_on_stream_kernel<TYPE>));
    }
    int num_threads_per_block = (nvshmemi_alltoall_maxblocksize[type_str] > nelems)
                                    ? nelems
                                    : nvshmemi_alltoall_maxblocksize[type_str];
    int num_blocks = 1;
    hggcStreamCaptureStatus status;
    HGGC_RUNTIME_CHECK(hggcStreamIsCapturing(stream, &status));
    if (status == hggcStreamCaptureStatusActive) in_hggc_graph = 1;

    alltoall_on_stream_kernel<TYPE><<<num_blocks, num_threads_per_block, 0, stream>>>(
        team, dest, source, nelems, in_hggc_graph);
    HGGC_RUNTIME_CHECK(hggcGetLastError());
}

#define INSTANTIATE_NVSHMEMI_CALL_ALLTOALL_ON_STREAM_KERNEL(TYPE) \
    template void nvshmemi_call_alltoall_on_stream_kernel<TYPE>(  \
        nvshmem_team_t, TYPE *, const TYPE *, size_t, hggcStream_t);
INSTANTIATE_NVSHMEMI_CALL_ALLTOALL_ON_STREAM_KERNEL(uint8_t)
INSTANTIATE_NVSHMEMI_CALL_ALLTOALL_ON_STREAM_KERNEL(uint16_t)
INSTANTIATE_NVSHMEMI_CALL_ALLTOALL_ON_STREAM_KERNEL(uint32_t)
INSTANTIATE_NVSHMEMI_CALL_ALLTOALL_ON_STREAM_KERNEL(uint64_t)
INSTANTIATE_NVSHMEMI_CALL_ALLTOALL_ON_STREAM_KERNEL(int8_t)
INSTANTIATE_NVSHMEMI_CALL_ALLTOALL_ON_STREAM_KERNEL(int16_t)
INSTANTIATE_NVSHMEMI_CALL_ALLTOALL_ON_STREAM_KERNEL(int32_t)
INSTANTIATE_NVSHMEMI_CALL_ALLTOALL_ON_STREAM_KERNEL(int64_t)
INSTANTIATE_NVSHMEMI_CALL_ALLTOALL_ON_STREAM_KERNEL(half)
INSTANTIATE_NVSHMEMI_CALL_ALLTOALL_ON_STREAM_KERNEL(__ppu_bfloat16)
INSTANTIATE_NVSHMEMI_CALL_ALLTOALL_ON_STREAM_KERNEL(float)
INSTANTIATE_NVSHMEMI_CALL_ALLTOALL_ON_STREAM_KERNEL(char)
INSTANTIATE_NVSHMEMI_CALL_ALLTOALL_ON_STREAM_KERNEL(double)
INSTANTIATE_NVSHMEMI_CALL_ALLTOALL_ON_STREAM_KERNEL(long long)
INSTANTIATE_NVSHMEMI_CALL_ALLTOALL_ON_STREAM_KERNEL(unsigned long long)
