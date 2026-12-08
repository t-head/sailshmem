/*
 * Copyright (c) 2018-2025, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

/* This example performs user buffer registration and
 * unmap using NVSHMEM buffer register/unregister API. The API requires user
 * buffer to be VMM based or EGM based
 */

#include <stdio.h>
#include <iostream>
#include <stdlib.h>
#include <unistd.h>
#include "nvshmem.h"
#include "nvshmemx.h"
#include "hggc_runtime.h"

#define GRANULARITY 536870912UL
#define COLL_NELEMS 4096

#undef HGGC_CHECK
#define HGGC_CHECK(stmt)                                                          \
    do {                                                                          \
        hggcError_t result = (stmt);                                              \
        if (hggcSuccess != result) {                                              \
            fprintf(stderr, "[%s:%d] hggc failed with %s \n", __FILE__, __LINE__, \
                    hggcGetErrorString(result));                                  \
            exit(-1);                                                             \
        }                                                                         \
        assert(hggcSuccess == result);                                            \
    } while (0)

#undef HG_CHECK
#define HG_CHECK(stmt)                                                                  \
    do {                                                                                \
        HGresult result = (stmt);                                                       \
        const char *str;                                                                \
        if (HGGC_SUCCESS != result) {                                                   \
            HGresult ret = hgGetErrorString(result, &str);                              \
            if (ret == HGGC_ERROR_INVALID_VALUE) str = "Unknown error";                 \
            fprintf(stderr, "[%s:%d] hggc failed with %s \n", __FILE__, __LINE__, str); \
            exit(-1);                                                                   \
        }                                                                               \
        assert(HGGC_SUCCESS == result);                                                 \
    } while (0)

__global__ void init_data_kernel(float *source, size_t nelems) {
    for (int i = 0; i < nelems; ++i) {
        source[i] = (float)i;
    }
}

void *createUserBuffer(size_t size, HGmemAllocationProp &prop) {
    void *bufAddr = nullptr;

    HGmemAccessDesc accessDescriptor;
    accessDescriptor.location.id = prop.location.id;
    accessDescriptor.location.type = prop.location.type;
    accessDescriptor.flags = HG_MEM_ACCESS_FLAGS_PROT_READWRITE;

    HGmemGenericAllocationHandle userAllocHandle;

    HG_CHECK(hgMemCreate(&userAllocHandle, size, (const HGmemAllocationProp *)&prop, 0));
    HG_CHECK(hgMemAddressReserve((HGdeviceptr *)&bufAddr, size, 0, (HGdeviceptr)NULL, 0));
    HG_CHECK(hgMemMap((HGdeviceptr)bufAddr, size, 0, userAllocHandle, 0));
    HG_CHECK(
        hgMemSetAccess((HGdeviceptr)bufAddr, size, (const HGmemAccessDesc *)&accessDescriptor, 1));
    return bufAddr;
}

void releaseUserBuf(void *ptr, size_t size) {
    HGmemGenericAllocationHandle memHandle;
    HG_CHECK(hgMemRetainAllocationHandle(&memHandle, ptr));
    HG_CHECK(hgMemUnmap((HGdeviceptr)ptr, size));
    HG_CHECK(hgMemAddressFree((HGdeviceptr)ptr, size));
    HG_CHECK(hgMemRelease(memHandle));
}

int main(int argc, char **argv) {
    nvshmem_init();
    int status = 0;
    int mype, npes;
    int npes_node, mype_node;
    const size_t size = GRANULARITY;
    void *buffer;
    void *mmaped_buffer;
    HGmemAllocationProp prop = {};
    int dev_id;
    float *source, *dest, *dest_h;
    size_t nelems;
    hggcStream_t stream;
    nvshmem_team_t team = NVSHMEM_TEAM_WORLD;

    mype = nvshmem_my_pe();
    mype_node = nvshmem_team_my_pe(NVSHMEMX_TEAM_NODE);
    npes_node = nvshmem_team_n_pes(NVSHMEMX_TEAM_NODE);
    npes = nvshmem_n_pes();
    dev_id = mype_node % npes_node;
    HGGC_CHECK(hggcSetDevice(dev_id));

    if (!mype) printf("creating and mmapping buffer of size: %lu\n", size);
    // Allocation of user buffer is local
    prop.type = HG_MEM_ALLOCATION_TYPE_PINNED;
    prop.location.type = HG_MEM_LOCATION_TYPE_DEVICE;
    prop.location.id = dev_id;
    prop.allocFlags.gpuDirectRDMACapable = 1;
    prop.requestedHandleTypes =
        (HGmemAllocationHandleType)(HG_MEM_HANDLE_TYPE_POSIX_FILE_DESCRIPTOR);

    buffer = createUserBuffer(size, prop);
    if (!buffer) {
        fprintf(stderr, "Failed to create user buffer \n");
        status = 1;
        goto out;
    }
    mmaped_buffer = (void *)nvshmemx_buffer_register_symmetric(buffer, size, 0);
    if (!mmaped_buffer) {
        fprintf(stderr, "shmem_mmap failed \n");
        status = 1;
        goto out;
    }
    HGGC_CHECK(hggcMemset(mmaped_buffer, 0, size));

    // test heap usage to verify mmap correctness
    HGGC_CHECK(hggcStreamCreateWithFlags(&stream, hggcStreamNonBlocking));
    nelems = COLL_NELEMS;
    nelems = nelems / 2;  // split the buffer into source and dest

    source = (float *)mmaped_buffer;
    dest = (float *)(mmaped_buffer) + nelems;
    dest_h = (float *)malloc(nelems * sizeof(float));

    init_data_kernel<<<1, 1, 0, stream>>>((float *)source, nelems);
    nvshmemx_barrier_on_stream(team, stream);
    nvshmemx_float_sum_reduce_on_stream(team, (float *)dest, (const float *)source, nelems, stream);
    hggcStreamSynchronize(stream);

    HGGC_CHECK(hggcMemcpy(dest_h, dest, nelems * sizeof(float), hggcMemcpyDeviceToHost));
    for (size_t i = 0; i < nelems; i++) {
        if (dest_h[i] != (float)i * npes) {
            printf("PE %d error, data[%zu] = %f expected data[%zu] = %f\n", mype, i, dest_h[i], i,
                   (float)i * npes);
            status = -1;
        }
    }
    if (!status) {
        fprintf(stderr, "No errors found\n");
    }
    HGGC_CHECK(hggcDeviceSynchronize());
    nvshmem_barrier_all();

    // free all buffers
    status = nvshmemx_buffer_unregister_symmetric(mmaped_buffer, size);
    if (status) {
        fprintf(stderr, "nvshmemx_buffer_unregister_symmetric failed\n");
    }
    free(dest_h);
    nvshmem_finalize();
    releaseUserBuf(buffer, size);
out:
    return status;
}
