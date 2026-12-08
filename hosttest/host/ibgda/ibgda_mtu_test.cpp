/*
 * Copyright (c) 2026, NVIDIA CORPORATION. All rights reserved.
 *
 * See License.txt for license information
 */

/* Standalone host-only test; no GPU or RDMA device/library is needed.
 * From the repository root:
 *   bash tests/host/ibgda/run_ibgda_mtu_test.sh
 */
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

#include "ibgda_mtu.h"

#define CHECK(condition)                                                          \
    do {                                                                          \
        if (!(condition)) {                                                       \
            fprintf(stderr, "FAIL at line %d: %s\n", __LINE__, #condition);         \
            return EXIT_FAILURE;                                                  \
        }                                                                         \
    } while (0)

int main() {
    const uint32_t expected_sizes[] = {0, 256, 512, 1024, 2048, 4096, 8192, 4480, 8576};
    const int num_encodings = sizeof(expected_sizes) / sizeof(expected_sizes[0]);
    const uint32_t limits[] = {4096, 8192};

    for (int local = 1; local < num_encodings; ++local) {
        CHECK(ibgda_mtu_to_bytes(local) == expected_sizes[local]);
        CHECK(ibgda_mtu_from_bytes(expected_sizes[local]) == local);
        for (int peer = 1; peer < num_encodings; ++peer) {
            const uint32_t expected = expected_sizes[local] < expected_sizes[peer]
                                          ? expected_sizes[local]
                                          : expected_sizes[peer];
            const uint32_t common = ibgda_common_mtu_bytes(local, peer);
            CHECK(common == expected);
            CHECK(common == ibgda_common_mtu_bytes(peer, local));

            /* Applying either supported ceiling must remain encodable and
             * must not exceed either endpoint's advertised MTU.
             */
            for (size_t i = 0; i < sizeof(limits) / sizeof(limits[0]); ++i) {
                const uint32_t capped = common < limits[i] ? common : limits[i];
                const int encoding = ibgda_mtu_from_bytes(capped);
                CHECK(encoding != 0);
                CHECK(ibgda_mtu_to_bytes(encoding) == capped);
                CHECK(capped <= expected_sizes[local]);
                CHECK(capped <= expected_sizes[peer]);
            }
        }
    }

    CHECK(ibgda_common_mtu_bytes(6, 7) == 4480);
    CHECK(ibgda_common_mtu_bytes(7, 6) == 4480);
    CHECK(ibgda_common_mtu_bytes(6, 6) == 8192);
    CHECK(ibgda_common_mtu_bytes(6, 5) == 4096);

    const int invalid_encodings[] = {INT_MIN, -1, 0, 9, INT_MAX};
    for (size_t i = 0; i < sizeof(invalid_encodings) / sizeof(invalid_encodings[0]); ++i) {
        const int invalid = invalid_encodings[i];
        CHECK(ibgda_mtu_to_bytes(invalid) == 0);
        CHECK(ibgda_common_mtu_bytes(invalid, invalid) == 0);
        for (int valid = 1; valid < num_encodings; ++valid) {
            CHECK(ibgda_common_mtu_bytes(invalid, valid) == 0);
            CHECK(ibgda_common_mtu_bytes(valid, invalid) == 0);
        }
    }

    CHECK(ibgda_mtu_from_bytes(0) == 0);
    CHECK(ibgda_mtu_from_bytes(257) == 0);
    CHECK(ibgda_mtu_from_bytes(9000) == 0);
    CHECK(ibgda_mtu_from_bytes(UINT32_MAX) == 0);
    puts("PASS: MTU conversion, all 64 endpoint pairs, 4K/8K ceilings and invalid inputs");
    return EXIT_SUCCESS;
}
