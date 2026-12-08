/*
 * Copyright (c) 2016-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include <stdlib.h>
#include "nvshmem.h"
#include "nvshmemx.h"
#include "utils.h"

#define NUM_TEAMS 64

unsigned int ret = 0;
unsigned int dest_ret = 0;

int main(int argc, char **argv) {
    int me, npes, i, j;
    int team_count = 0;
    hggcStream_t cstrm;

    read_args(argc, argv);
    init_wrapper(&argc, &argv);

    me = nvshmem_my_pe();
    npes = nvshmem_n_pes();

    nvshmem_team_t new_team[NUM_TEAMS];
    unsigned int *ret_d;
    unsigned int *dest_ret_d;
    if (use_mmap) {
        ret_d = (unsigned int *)allocate_mmap_buffer(sizeof(unsigned int) * 1, _mem_handle_type,
                                                     use_egm, true);
        dest_ret_d =
            (unsigned int *)allocate_mmap_buffer(sizeof(unsigned int), _mem_handle_type, use_egm);
    } else {
        ret_d = (unsigned int *)nvshmem_calloc(1, sizeof(unsigned int));
        dest_ret_d = (unsigned int *)nvshmem_malloc(sizeof(unsigned int));
    }
    HGGC_CHECK(hggcStreamCreateWithFlags(&cstrm, hggcStreamNonBlocking));

    for (i = j = 0; i < NUM_TEAMS;) {
        ret = nvshmem_team_split_strided(NVSHMEM_TEAM_WORLD, 0, 1, 1 + i % npes, NULL, 0,
                                         &new_team[i]);

        /* Wait for all PEs to fill in ret before starting the reduction */
        nvshmem_team_sync(NVSHMEM_TEAM_WORLD);
        HGGC_CHECK(
            hggcMemcpyAsync(ret_d, &ret, sizeof(unsigned int), hggcMemcpyHostToDevice, cstrm));
        HGGC_CHECK(hggcStreamSynchronize(cstrm));
        nvshmem_uint_or_reduce(NVSHMEM_TEAM_WORLD, dest_ret_d, ret_d, 1);
        hggcMemcpy(&dest_ret, dest_ret_d, sizeof(unsigned int), hggcMemcpyDeviceToHost);

        /* If success was not global, free a team and retry */
        if (dest_ret != 0) {
            if (ret == 0) {
                printf("%d: Local success and global failure on iteration %d\n", me, i);
                exit(1);
            }

            /* No more teams to free */
            if (i == j) break;

            nvshmem_team_destroy(new_team[j]);
            j++;
        } else {
            i++;
            team_count++;
        }
    }

    printf("The number of teams created for PE %d is : %d\n", me, team_count);

    finalize_wrapper();

    return 0;
}
