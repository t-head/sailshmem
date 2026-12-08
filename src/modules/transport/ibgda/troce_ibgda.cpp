/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 * See LICENSE.txt for more license information
 */

#include <dlfcn.h>   // for dlopen, dlsym, dlclose, dlerror
#include <string.h>  // for memset

#include "transport_common.h"  // for LOAD_SYM, INFO
#include "troce_ibgda.h"       // for nvshmemt_troce_function_table

/* troce dlopen init/fini - called when SNIC NIC is detected at device enumeration */
int nvshmemt_troce_ftable_init(void **handle, struct nvshmemt_troce_function_table *ftable,
                               int log_level) {
    *handle = dlopen("libtroce.so", RTLD_LAZY);
    if (*handle == NULL) {
        *handle = dlopen("libtroce.so.1", RTLD_LAZY);
    }
    if (*handle == NULL) {
        INFO(log_level, "Failed to open libtroce.so[.1]: %s", dlerror());
        memset(ftable, 0, sizeof(*ftable));
        return -1;
    }

    LOAD_SYM(*handle, "troce_create_qp_with_context", ftable->troce_create_qp_with_context);
    LOAD_SYM(*handle, "troce_destroy_qp_with_context", ftable->troce_destroy_qp_with_context);
    LOAD_SYM(*handle, "troce_create_cq_with_context", ftable->troce_create_cq_with_context);
    LOAD_SYM(*handle, "troce_destroy_cq_with_context", ftable->troce_destroy_cq_with_context);
    LOAD_SYM(*handle, "trocedv_query_qp_attr", ftable->trocedv_query_qp_attr);

    return 0;
}

void nvshmemt_troce_ftable_fini(void **handle) {
    if (handle && *handle) {
        dlclose(*handle);
        *handle = NULL;
    }
}
