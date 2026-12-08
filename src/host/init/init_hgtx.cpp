/*
 * Copyright (c) 2020-2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

#include "internal/host/nvshmem_hgtx.hpp"  // for hgtxOpt_t, ALLOC_OPT
// IWYU pragma: no_include <hgtx3/hgtxDetail/hgtxImplCore.h>

#ifndef HGTX_DISABLE
#include <stdio.h>                                       // for snprintf, NULL, printf
#include <stdlib.h>                                      // for free
#include <string.h>                                      // for strtok, strdup
#include <syscall.h>                                     // for SYS_gettid
#include <unistd.h>                                      // for syscall
#include "internal/host/debug.h"                         // for strcmp_case_insensi...
#include "internal/host/util.h"                          // for nvshmemi_options
#include "bootstrap_host_transport/env_defs_internal.h"  // for nvshmemi_options_s

int nvshmem_hgtx_options = 0;  // HGTX instrumentation is disabled by default

// mapping of environment variable options to internal ID
static const struct hgtxOptMap {
    hgtxOpt_t opt;
    const char *name;
    const char *desc;
} options[] = {
    {INIT_OPT, "init", "library setup"},
    {ALLOC_OPT, "alloc", "memory management"},
    {LAUNCH_OPT, "launch", "kernel launch routines"},
    {COLL_OPT, "coll", "collective communications"},
    {WAIT_OPT, "wait", "blocking point-to-point synchronization"},
    {WAIT_ON_STREAM_OPT, "wait_on_stream", "point-to-point synchronization (on stream)"},
    {TEST_OPT, "test", "non-blocking point-to-point synchronization"},
    {MEMORDER_OPT, "memorder", "memory ordering (quiet, fence)"},
    {QUIET_ON_STREAM_OPT, "quiet_on_stream", "nvshmemx_quiet_on_stream"},
    {ATOMIC_FETCH_OPT, "atomic_fetch", "fetching atomic memory operations"},
    {ATOMIC_SET_OPT, "atomic_set", "non-fetchong atomic memory operations"},
    {RMA_BLOCKING_OPT, "rma_blocking", "blocking remote memory access operations"},
    {RMA_NONBLOCKING_OPT, "rma_nonblocking", "non-blocking remote memory access operations"},
    {PROXY_OPT, "proxy", "activity of the proxy thread"},
    {DEFAULT_OPT, "common", "init,alloc,launch,coll,memorder,wait,atomic_fetch,rma_blocking,proxy"},
    {ALL_OPT, "all", "all groups"},
    {(hgtxOpt_t)0, "off", "disable all HGTX instrumentation"}};
static const int num_options = sizeof(options) / sizeof(options[0]);
static const int num_options_enable = num_options - 1;

void nvshmem_hgtx_set_thread_name(int pe, const char *suffix) {
    char name[32];
    if (suffix) {
        snprintf(name, sizeof(name), "NVSHMEM PE %d %s", pe, suffix);
    } else {
        snprintf(name, sizeof(name), "NVSHMEM PE %d", pe);
    }
    hgtxNameOsThreadA(syscall(SYS_gettid), name);
}

static bool initialized = false;
void nvshmem_hgtx_init() {
    if (initialized) {
        return;
    }
    initialized = true;

    // evaluate what should be instrumented from environment variable
    if (nvshmemi_options.HGTX_provided) {
        char *groups = strdup(nvshmemi_options.HGTX);
        char seps[] = ",";

        // iterate over all options from the environment variable
        char *gname = strtok(groups, seps);
        while (gname != NULL) {
            // handle enable options
            for (int i = 0; i < num_options_enable; ++i) {
                if (strcmp_case_insensitive(gname, options[i].name) == 0) {
                    nvshmem_hgtx_options |= options[i].opt;
                }
            }

            // handle disable options ('0' or last entry of options)
            if (strcmp_case_insensitive(gname, "0") == 0 ||
                strcmp_case_insensitive(gname, options[num_options - 1].name) == 0) {
                nvshmem_hgtx_options = 0;
            }

            gname = strtok(NULL, seps);
        }
        if (groups != NULL) {
            free(groups);
        }
    }
}

void nvshmem_hgtx_print_options() {
    for (int i = 0; i < num_options; ++i) {
        printf("\t  %-20s: %s\n", options[i].name, options[i].desc);
    }
}

#else /* !HGTX_DISABLE */

#include "internal/host/util.h"
void nvshmem_hgtx_init() {
    if (nvshmemi_options.HGTX_provided &&
        strcmp_case_insensitive(nvshmemi_options.HGTX, "off") != 0 &&
        strcmp(nvshmemi_options.HGTX, "") != 0) {
        printf(
            "HGTX instrumentation is not available. Check your NVSHMEM "
            "build. HGTX support requires C++11 or newer.\n");
    }
}

#endif /* !HGTX_DISABLE */
