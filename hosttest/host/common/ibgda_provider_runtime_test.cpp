/* Test the production dispatcher and init/fini traversal with optional providers.
 * Only provider ops/getters are mocked; no GPU or NIC is accessed.
 */
#include <stdio.h>
#include <stdlib.h>
#include <vector>
#include "nic_provider.h"

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr); abort(); \
} } while (0)

// Only the fields read by the extracted lifecycle functions are needed here.
struct ibgda_nic_ops {
    void (*runtime_init)(int, bool);
    void (*runtime_fini)();
    bool (*runtime_available)();
};
static ibgda_nic_ops tables[6];
static ibgda_nic_ops *selected[6];
static std::vector<int> events;
static bool disabled;

template <int ID> static void init(int log_level, bool disable_data_direct) {
    CHECK(log_level == 37 && disable_data_direct == disabled);
    events.push_back(ID * 2);
}
template <int ID> static void fini() { events.push_back(ID * 2 + 1); }
template <int ID> static bool available() { return ID % 2 == 0; }
template <int ID> static void configure(unsigned mask, unsigned hooks) {
    tables[ID] = {hooks & 1 ? init<ID> : nullptr,
                  hooks & 2 ? fini<ID> : nullptr,
                  hooks & 4 ? available<ID> : nullptr};
    selected[ID] = mask & (1U << (ID - 1)) ? &tables[ID] : nullptr;
}
static ibgda_nic_ops *ibgda_get_mlx5_ops() { return selected[NIC_PROVIDER_MLX5]; }
static ibgda_nic_ops *ibgda_get_eic_ops() { return selected[NIC_PROVIDER_EIC]; }
static ibgda_nic_ops *ibgda_get_troce_ops() { return selected[NIC_PROVIDER_TROCE]; }
static void ibgda_provider_runtimes(bool, int, bool);
static bool ibgda_provider_runtime_available(nic_provider_type_t);

static void check_case(unsigned mask, unsigned hooks) {
    configure<NIC_PROVIDER_MLX5>(mask, hooks);
    configure<NIC_PROVIDER_EIC>(mask, hooks);
    configure<NIC_PROVIDER_TROCE>(mask, hooks);
    disabled = (mask & 1) != 0;
    events.clear();
    ibgda_provider_runtimes(true, 37, disabled);
    ibgda_provider_runtimes(false, 0, false);
    std::vector<int> expected;
    const nic_provider_type_t order[] = {
        NIC_PROVIDER_MLX5, NIC_PROVIDER_EIC, NIC_PROVIDER_TROCE,
    };
    for (int phase = 0; phase < 2; ++phase)
        for (auto id : order)
            if (selected[id] && (hooks & (1U << phase)))
                expected.push_back(id * 2 + phase);
    CHECK(events == expected);
    for (auto id : order) {
        bool expected_available = selected[id] && (!(hooks & 4) || id % 2 == 0);
        CHECK(ibgda_provider_runtime_available(id) == expected_available);
    }
    for (auto id : {NIC_PROVIDER_UNKNOWN, NIC_PROVIDER_TSOE,
                    static_cast<nic_provider_type_t>(5), static_cast<nic_provider_type_t>(6)})
        CHECK(!ibgda_provider_runtime_available(id));
}

int main() {
    // Regression: HAVE_FIC2DV is off, so the EIC getter returns NULL while
    // other providers exist. Both preparation and finalization must skip it.
    check_case(31U & ~(1U << (NIC_PROVIDER_EIC - 1)), 7);
    for (unsigned mask = 0; mask < 32; ++mask)
        for (unsigned hooks = 0; hooks < 8; ++hooks)
            check_case(mask, hooks);
    puts("PASS 257 provider lifecycle cases (init/fini/availability)");
}
