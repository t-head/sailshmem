/*
 * Copyright (c) 2020, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef NVSHMEMI_COLL_CPU_H
#define NVSHMEMI_COLL_CPU_H 1

#include <hggc.h>                              // for HGdeviceptr, HG_STREAM...
#include <hggc_fp16.h>                         // for half
#include <hggc_runtime.h>                      // for HGstream_st, hggcStream_t
#include <limits.h>                            // for CHAR_MIN
#include <stdint.h>                            // for uint64_t
#include <stdio.h>                             // for size_t, stderr, fflush
#include "cpu_coll.h"                          // lines 15-15
#include "device_host/nvshmem_common.cuh"      // for P2P_SYNC_ON_STREAM, RDXN_OPS_AND
#include "device_host/nvshmem_types.h"         // for nvshmemi_team_t
#include "internal/host/nvshmem_internal.h"    // for nvshmemi_hggc_syms
#include "internal/host/nvshmemi_team.h"       // for nvshmemi_ptr, nvshmemi...
#include "internal/host/nvshmemi_types.h"      // for nvshmemi_state, nvshme...
#include "internal/host_transport/hggcwrap.h"  // for HGPFN, nvshmemi_hggc_f...
#include "non_abi/nvshmemx_error.h"            // for NVSHMEMI_NZ_EXIT

#ifdef NVSHMEM_USE_NCCL
#include "pccl.h"                           // for pcclDataType_t, pcclResult_t
#include "non_abi/nvshmem_build_options.h"  // for NVSHMEM_USE_NCCL
struct __ppu_bfloat16;

template <rdxn_ops_t op>
inline pcclRedOp_t nvshmemi_get_nccl_op();

template <>
inline pcclRedOp_t nvshmemi_get_nccl_op<RDXN_OPS_SUM>() {
    return pcclSum;
}
template <>
inline pcclRedOp_t nvshmemi_get_nccl_op<RDXN_OPS_PROD>() {
    return pcclProd;
}
template <>
inline pcclRedOp_t nvshmemi_get_nccl_op<RDXN_OPS_MIN>() {
    return pcclMin;
}
template <>
inline pcclRedOp_t nvshmemi_get_nccl_op<RDXN_OPS_MAX>() {
    return pcclMax;
}
template <>
inline pcclRedOp_t nvshmemi_get_nccl_op<RDXN_OPS_AND>() {
    return pcclNumOps;
}
template <>
inline pcclRedOp_t nvshmemi_get_nccl_op<RDXN_OPS_OR>() {
    return pcclNumOps;
}
template <>
inline pcclRedOp_t nvshmemi_get_nccl_op<RDXN_OPS_XOR>() {
    return pcclNumOps;
}

/* Reduction datatypes */
/*
 * pcclChar is an unsigned type. char in c++ can be signed or unsigned
 * so pick the "right" nccl type depending on the implementation of char.
 */
template <typename T>
inline pcclDataType_t nvshmemi_get_nccl_dt();

template <>
inline pcclDataType_t nvshmemi_get_nccl_dt<char>() {
#if (CHAR_MIN == 0)
    return pcclUint8;
#else
    return pcclChar;
#endif
}
template <>
inline pcclDataType_t nvshmemi_get_nccl_dt<signed char>() {
    return pcclChar;
}
template <>
inline pcclDataType_t nvshmemi_get_nccl_dt<short>() {
    return pcclNumTypes;
}
template <>
inline pcclDataType_t nvshmemi_get_nccl_dt<int>() {
    return pcclInt;
}
template <>
inline pcclDataType_t nvshmemi_get_nccl_dt<long>() {
    return pcclInt64;
}
template <>
inline pcclDataType_t nvshmemi_get_nccl_dt<long long>() {
    return pcclInt64;
}
template <>
inline pcclDataType_t nvshmemi_get_nccl_dt<unsigned char>() {
    return pcclUint8;
}
template <>
inline pcclDataType_t nvshmemi_get_nccl_dt<unsigned short>() {
    return pcclNumTypes;
}
template <>
inline pcclDataType_t nvshmemi_get_nccl_dt<unsigned int>() {
    return pcclUint32;
}
template <>
inline pcclDataType_t nvshmemi_get_nccl_dt<unsigned long>() {
    return pcclUint64;
}
template <>
inline pcclDataType_t nvshmemi_get_nccl_dt<unsigned long long>() {
    return pcclUint64;
}
template <>
inline pcclDataType_t nvshmemi_get_nccl_dt<__ppu_bfloat16>() {
    return pcclBfloat16;
}
template <>
inline pcclDataType_t nvshmemi_get_nccl_dt<half>() {
    return pcclHalf;
}
template <>
inline pcclDataType_t nvshmemi_get_nccl_dt<float>() {
    return pcclFloat;
}
template <>
inline pcclDataType_t nvshmemi_get_nccl_dt<double>() {
    return pcclDouble;
}
template <>
inline pcclDataType_t nvshmemi_get_nccl_dt<long double>() {
    return pcclNumTypes;
}
#ifdef NVSHMEM_COMPLEX_SUPPORT
template <>
inline pcclDataType_t nvshmemi_get_nccl_dt<complex double>() {
    return pcclNumTypes;
}
template <>
inline pcclDataType_t nvshmemi_get_nccl_dt<complex float>() {
    return pcclNumTypes;
}
#endif

struct nccl_function_table {
    pcclResult_t (*GetVersion)(int* version);
    const char* (*GetErrorString)(pcclResult_t result);
    pcclResult_t (*GetUniqueId)(pcclUniqueId* uniqueId);
    pcclResult_t (*CommInitRank)(pcclComm_t* comm, int nranks, pcclUniqueId commId, int rank);
    pcclResult_t (*CommDestroy)(pcclComm_t comm);
    pcclResult_t (*AllReduce)(const void* sendbuff, void* recvbuff, size_t count,
                              pcclDataType_t datatype, pcclRedOp_t op, pcclComm_t comm,
                              hggcStream_t stream);
    pcclResult_t (*ReduceScatter)(const void* sendbuff, void* recvbuff, size_t count,
                                  pcclDataType_t datatype, pcclRedOp_t op, pcclComm_t comm,
                                  hggcStream_t stream);
    pcclResult_t (*Broadcast)(const void* sendbuff, void* recvbuff, size_t count,
                              pcclDataType_t datatype, int root, pcclComm_t comm,
                              hggcStream_t stream);
    pcclResult_t (*AllGather)(const void* sendbuff, void* recvbuff, size_t sendcount,
                              pcclDataType_t datatype, pcclComm_t comm, hggcStream_t stream);
    pcclResult_t (*GroupStart)();
    pcclResult_t (*GroupEnd)();
    pcclResult_t (*Send)(const void* sendbuff, size_t count, pcclDataType_t datatype, int peer,
                         pcclComm_t comm, hggcStream_t stream);
    pcclResult_t (*Recv)(void* recvbuff, size_t count, pcclDataType_t datatype, int peer,
                         pcclComm_t comm, hggcStream_t stream);
};

extern struct nccl_function_table nccl_ftable;

#endif /* NVSHMEM_USE_NCCL */

/* macro definitions */
#define NVSHMEMI_COLL_CPU_STATUS_SUCCESS 0
#define NVSHMEMI_COLL_CPU_STATUS_ERROR 1

int nvshmemi_coll_common_cpu_init();
void nvshmemi_coll_common_cpu_check_ll128_availability();
int nvshmemi_coll_common_cpu_finalize();

static inline void nvshmemi_coll_p2p_sync(nvshmemi_team_t* teami, HGstream stream) {
    long* pWrk = (long*)nvshmemi_team_get_psync(teami, P2P_SYNC_ON_STREAM);
    uint64_t seq_num = ++teami->p2p_sync_on_stream_count;
    for (int i = 0; i < teami->size; i++) {
        if (i != teami->my_pe) {
            int status = HGPFN(
                nvshmemi_hggc_syms,
                hgStreamWriteValue64(stream, (HGdeviceptr)nvshmemi_ptr(pWrk + teami->my_pe, i),
                                     seq_num, HG_STREAM_WRITE_VALUE_DEFAULT));
            NVSHMEMI_HG_NZ_EXIT(
                nvshmemi_hggc_syms, status, "nvshmemi_coll_p2p_sync hgStreamWriteValue64() failed\n");
        }
    }
    for (int i = 0; i < teami->size; i++) {
        if (i != teami->my_pe) {
            long* sync_addr = (long*)(pWrk + i);
            int status =
                HGPFN(nvshmemi_hggc_syms, hgStreamWaitValue64(stream, (HGdeviceptr)sync_addr,
                                                              seq_num, HG_STREAM_WAIT_VALUE_GEQ));
            NVSHMEMI_HG_NZ_EXIT(
                nvshmemi_hggc_syms, status, "nvshmemi_coll_p2p_sync hgStreamWaitValue64() failed\n");
        }
    }
}

#define NVSHMEMI_COLL_CPU_ERR_POP()                                                         \
    do {                                                                                    \
        fprintf(stderr, "[pe = %d] Error at %s:%d in %s\n", nvshmemi_state->mype, __FILENAME__, \
                __LINE__, __FUNCTION__);                                                    \
        fflush(stderr);                                                                     \
        goto fn_fail;                                                                       \
    } while (0)

#endif /* NVSHMEMI_COLL_CPU_H */
