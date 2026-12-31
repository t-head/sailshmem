/*
 * Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include <infiniband/verbs.h>
#include <stdint.h>
#include <stdio.h>

// Four decimal components. Validate the whole record even after the first
// difference. Accept one optional trailing sysfs newline.
static inline bool troce_at_least_1_2_2_020(const char *s, size_t n) {
    const uint32_t minimum[] = {1, 2, 2, 20};
    if (n && s[n - 1] == '\n') --n;
    size_t pos = 0;
    int order = 0;
    for (unsigned i = 0; i < 4; ++i) {
        if (i && (pos == n || s[pos++] != '.')) return false;
        size_t start = pos;
        uint32_t v = 0;
        while (pos < n && s[pos] >= '0' && s[pos] <= '9') {
            unsigned digit = s[pos++] - '0';
            if (v > (UINT32_MAX - digit) / 10) return false;
            v = 10 * v + digit;
        }
        if (pos == start) return false;
        if (!order && v != minimum[i]) order = v > minimum[i] ? 1 : -1;
    }
    return pos == n && order >= 0;
}

static inline bool troce_version_ok(FILE *f) {
    if (!f) return false;
    char buf[64];
    size_t n = fread(buf, 1, sizeof(buf), f);
    return n < sizeof(buf) && feof(f) && !ferror(f) && troce_at_least_1_2_2_020(buf, n);
}

// Cookie in the existing zero-initialized RC handle padding. Pre-extension
// peers contribute zero without changing the size of the bootstrap exchange.
constexpr uint32_t TROCE_MASKED_V1 = 0x544d4101;

static inline bool troce_device_supports_masked(const ibv_device_attr &attr) {
    // fw_ver identifies the board firmware, not the installed TROCE module.
    return attr.vendor_id == 0x1ded &&
           (attr.vendor_part_id == 0x2050 || attr.vendor_part_id == 0x2051) &&
           attr.atomic_cap == IBV_ATOMIC_GLOB && attr.max_qp_rd_atom > 0 &&
           attr.max_qp_init_rd_atom > 0;
}

static inline bool troce_masked_agreed(bool enabled, uint32_t peer) {
    return enabled && peer == TROCE_MASKED_V1;
}

static inline uint32_t troce_masked_capability(const ibv_device_attr &attr) {
    FILE *f = fopen("/sys/module/troce/version", "r");
    if (!f) return 0;
    bool ok = troce_version_ok(f);
    if (fclose(f) || !ok) return 0;
    return troce_device_supports_masked(attr) ? TROCE_MASKED_V1 : 0;
}
