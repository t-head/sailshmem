/*
 * Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */
// Standalone host test. No driver or device required for the synthetic cases.
#include "troce_version.h"
#include "ibrc_troce_atomic.h"
#include <stdlib.h>
#include <string>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static void version(const std::string &s, bool expected) {
    FILE *file = tmpfile();
    CHECK(file);
    CHECK(fwrite(s.data(), 1, s.size(), file) == s.size());
    rewind(file);
    bool result = troce_version_ok(file);
    fclose(file);
    printf("version case %zu bytes input=[", s.size());
    for (unsigned char ch : s) {
        if (ch > 32 && ch < 127) putchar(ch);
        else printf("\\x%02x", ch);
    }
    printf("] expected=%d actual=%d\n", expected, result);
    CHECK(result == expected);
}

static void test_versions() {
    version("1.2.2.019\n", false);
    version("1.2.2.020\n", true);
    version("1.2.2.021", true);
    version("1.2.2.0200", true);
    version("1.2.2.018", false);
    version("1.2.2.00020", true);
    version("1.2.2.9", false);
    version("1.2.2.20", true);
    version("1.2.10.0", true);
    version("1.10.0.0", true);
    version("2.0.0.0", true);
    version("1.1.10.005", false);
    version("0.99.99.99", false);
    for (const char *s : {"", "\n", " 2.2.2.20", "2.2.2.20 ", "2.2.2", "2.2.2.",
                          "2.2..20", "2.2.2.20.1", "1.2.2.0x20", "1.2.2.+20", "-1.2.2.020",
                          "2.2.2.020suffix", "2.2.2.20\r\n", "2.2.2.20\n\n", "2.2.2.20\n0",
                          "4294967296.2.2.20", "2.2.2.4294967296"})
        version(s, false);
    version(std::string("2.2.2.20\0x", 10), false);
    version("2.2.2." + std::string(65, '0'), false);
    CHECK(!troce_version_ok(nullptr));
    FILE *missing = fopen("/sys/module/troce/no-such-version-file", "r");
    CHECK(!missing && !troce_version_ok(missing));
    FILE *bad = fopen(".", "r");
    CHECK(bad && !troce_version_ok(bad) && ferror(bad));
    fclose(bad);
    printf("PASS version, missing file, read error\n");
}

static void test_capability() {
    ibv_device_attr dev = {};
    dev.atomic_cap = IBV_ATOMIC_GLOB;
    dev.vendor_id = 0x1ded;
    dev.vendor_part_id = 0x2050;
    dev.max_qp_init_rd_atom = dev.max_qp_rd_atom = 1;
    strcpy(dev.fw_ver, "1.2.2.020");
    CHECK(troce_device_supports_masked(dev));
    dev.atomic_cap = IBV_ATOMIC_NONE;
    CHECK(!troce_device_supports_masked(dev));
    dev.atomic_cap = IBV_ATOMIC_GLOB;
    dev.max_qp_rd_atom = 0;
    CHECK(!troce_device_supports_masked(dev));
    dev.max_qp_rd_atom = 1;
    dev.max_qp_init_rd_atom = 0;
    CHECK(!troce_device_supports_masked(dev));
    dev.max_qp_init_rd_atom = 1;
    dev.vendor_part_id = 0x2051;
    CHECK(troce_device_supports_masked(dev));
    dev.vendor_part_id = 0x2052;
    CHECK(!troce_device_supports_masked(dev));
    dev.vendor_part_id = 0x2050;
    dev.vendor_id = 0;
    CHECK(!troce_device_supports_masked(dev));
    dev.vendor_id = 0x1ded;
    strcpy(dev.fw_ver, "1.1.10.005");
    CHECK(troce_device_supports_masked(dev));
    for (unsigned bitmap = 0; bitmap < 16; ++bitmap) {
        bool ok = true;
        for (unsigned i = 0; i < 4; ++i)
            ok = troce_masked_agreed(ok, bitmap & (1u << i) ? TROCE_MASKED_V1 : 0);
        CHECK(ok == (bitmap == 15));
    }
    CHECK(!troce_masked_agreed(true, TROCE_MASKED_V1 + 1));
    ibv_context ctx = {};
    CHECK(!ibrc_troce_has_ext_wr(nullptr) && !ibrc_troce_has_ext_wr(&ctx));
    puts("PASS device caps, all 16 peer combinations, unknown peer cookie");
}

static void test_operands(unsigned n) {
    uint64_t full = n == 4 ? UINT32_MAX : UINT64_MAX;
    for (unsigned off = 0; off < 16; ++off)
        CHECK(troce_amo_aligned(0x1000 + off, n) == (off % n == 0));
    uint64_t old = 0x123456789abcdef0ULL & full;
    uint64_t masks[] = {0, full, 1, full ^ (full >> 1), 0xaaaaaaaa55555555ULL & full};
    for (uint64_t mask : masks) {
        for (int op = NVSHMEMI_AMO_INC; op <= NVSHMEMI_AMO_COMPARE_SWAP; ++op) {
            troce_masked_atomic a = {};
            bool ok = troce_masked_operands(a, nvshmemi_amo_t(op), n, false, mask, old);
            if (op >= NVSHMEMI_AMO_SIGNAL && op <= NVSHMEMI_AMO_END_OF_NONFETCH) {
                CHECK(!ok);
                continue;
            }
            CHECK(ok);
            uint64_t result = a.cs ? (old & ~a.swap_mask) | (a.swap_add & a.swap_mask)
                                   : a.compare_limit == full ? old ^ a.swap_add
                                                             : (old + a.swap_add) & full;
            switch (op) {
                case NVSHMEMI_AMO_COMPARE_SWAP:
                    CHECK(a.compare_mask == full && a.compare_limit == old);
                    CHECK(result == mask); break;
                case NVSHMEMI_AMO_SET: case NVSHMEMI_AMO_SWAP: CHECK(result == mask); break;
                case NVSHMEMI_AMO_AND: case NVSHMEMI_AMO_FETCH_AND: CHECK(result == (old & mask)); break;
                case NVSHMEMI_AMO_OR: case NVSHMEMI_AMO_FETCH_OR: CHECK(result == (old | mask)); break;
                case NVSHMEMI_AMO_XOR: case NVSHMEMI_AMO_FETCH_XOR: CHECK(result == (old ^ mask)); break;
                case NVSHMEMI_AMO_INC: case NVSHMEMI_AMO_FETCH_INC: CHECK(result == old + 1); break;
                case NVSHMEMI_AMO_ADD: case NVSHMEMI_AMO_FETCH_ADD: CHECK(result == ((old + mask) & full)); break;
                case NVSHMEMI_AMO_FETCH: CHECK(result == old); break;
                default: CHECK(false);
            }
            ibrc_troce_wr ext = {};
            ibrc_troce_encode(ext, a, n);
            unsigned code;
            memcpy(&code, &ext.wr.opcode, sizeof(code));
            CHECK(code == (a.cs ? 100U : 101U) && ext.count == n / 4);
            for (unsigned i = 0; i < ext.count; ++i) {
                unsigned shift = (ext.count - i - 1) * 32;
                CHECK(ext.words[i].swap_add == uint32_t(a.swap_add >> shift));
                CHECK(ext.words[i].compare_limit == uint32_t(a.compare_limit >> shift));
                CHECK(ext.words[i].swap_mask == uint32_t(a.swap_mask >> shift));
                CHECK(ext.words[i].compare_mask == uint32_t(a.compare_mask >> shift));
            }
        }
    }
    troce_masked_atomic a = {};
    CHECK(!troce_masked_operands(a, NVSHMEMI_AMO_ADD, n, true, 1, 0));
    CHECK(troce_masked_operands(a, NVSHMEMI_AMO_SWAP, n, true, old, 0) && a.swap_add == old);
    CHECK(!troce_masked_operands(a, NVSHMEMI_AMO_SWAP, 16, false, old, 0));
    CHECK(!troce_masked_operands(a, NVSHMEMI_AMO_ADD, 2, false, 1, 0));
    printf("PASS operands and WR, %u bytes, alignment and masks\n", n);
}

int main(int argc, char **argv) {
    test_versions();
    test_capability();
    test_operands(4);
    test_operands(8);
    FILE *actual = fopen("/sys/module/troce/version", "r");
    bool gate = troce_version_ok(actual);
    bool readable = actual != nullptr;
    if (actual) fclose(actual);
    printf("actual module readable=%d threshold=%d\n", readable, gate);
    if (argc > 1) CHECK(readable && gate == bool(atoi(argv[1])));
    ibv_device_attr attr = {};
    attr.atomic_cap = IBV_ATOMIC_GLOB;
    attr.vendor_id = 0x1ded;
    attr.vendor_part_id = 0x2050;
    attr.max_qp_init_rd_atom = attr.max_qp_rd_atom = 1;
    strcpy(attr.fw_ver, "1.2.2.020");
    CHECK(troce_masked_capability(attr) == (gate ? TROCE_MASKED_V1 : 0));
    strcpy(attr.fw_ver, "1.1.10.005");
    CHECK(troce_masked_capability(attr) == (gate ? TROCE_MASKED_V1 : 0));
    puts("PASS real sysfs + synthetic capable device, independent firmware versions");
}
