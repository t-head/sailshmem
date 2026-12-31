/*
 * Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include <dlfcn.h>
#include <infiniband/verbs.h>
#include <link.h>
#include <string.h>
#include "device_host_transport/troce_masked_atomic.h"

// Private post_send ABI from the 1.2.2.020 provider. The version marker
// is local (not exported). Check the DSO supplying the actual callback,
// not a possibly different libtroce.so on the loader search path.
static inline bool ibrc_troce_has_ext_wr(ibv_context *ctx) {
    Dl_info info = {};
    if (!ctx || !ctx->ops.post_send ||
        !dladdr(reinterpret_cast<void *>(ctx->ops.post_send), &info) || !info.dli_sname ||
        strcmp(info.dli_sname, "troce_post_send") || !info.dli_fbase) return false;
    return dl_iterate_phdr([](dl_phdr_info *dso, size_t, void *base) -> int {
        if (dso->dlpi_addr != reinterpret_cast<uintptr_t>(base)) return 0;
        const char marker[] = "libtroce version 1.2.2.020";
        for (unsigned i = 0; i < dso->dlpi_phnum; ++i) {
            const auto &seg = dso->dlpi_phdr[i];
            if (seg.p_type != PT_LOAD || !(seg.p_flags & PF_R) || (seg.p_flags & PF_W)) continue;
            auto *p = reinterpret_cast<const char *>(dso->dlpi_addr + seg.p_vaddr);
            if (memmem(p, seg.p_filesz, marker, sizeof(marker))) return 1;
        }
        return 0;
    }, info.dli_fbase) == 1;
}

struct ibrc_troce_wr {
    ibv_send_wr wr;
    uint32_t count;
    struct {
        uint32_t swap_add, compare_limit, swap_mask, compare_mask;
    } words[4];
};

static inline void ibrc_troce_encode(ibrc_troce_wr &ext, const troce_masked_atomic &a,
                                      unsigned bytes) {
    // 100/101 are not C++ enumerators in stock verbs.h.
    uint32_t opcode = a.cs ? 100 : 101;
    static_assert(sizeof(ext.wr.opcode) == sizeof(opcode), "unexpected verbs ABI");
    memcpy(&ext.wr.opcode, &opcode, sizeof(opcode));
    ext.count = bytes / 4;
    for (unsigned i = 0; i < ext.count; ++i) {
        unsigned shift = (ext.count - 1 - i) * 32;
        ext.words[i] = {uint32_t(a.swap_add >> shift), uint32_t(a.compare_limit >> shift),
                        uint32_t(a.swap_mask >> shift), uint32_t(a.compare_mask >> shift)};
    }
}
