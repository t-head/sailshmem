/* CPU-only checks of the production provider detection and IBRC registry. */
#include <assert.h>
#include <alloca.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nic_provider.h"

struct ibv_device { const char *name; };
struct ibv_context {};
struct nvshmemt_ibv_function_table {
    const char *(*get_device_name)(ibv_device *);
};
struct ibrc_nic_ops {};
static ibrc_nic_ops mlx5_ops, eic_ops, troce_ops;
static ibrc_nic_ops *ibrc_get_mlx5_ops() { return &mlx5_ops; }
static ibrc_nic_ops *ibrc_get_eic_ops() { return &eic_ops; }
static ibrc_nic_ops *ibrc_get_troce_ops() { return &troce_ops; }
inline const ibrc_nic_ops *ibrc_ops_for_provider(nic_provider_type_t);
nic_provider_type_t nic_provider_from_name(const char *);
nic_provider_type_t nic_provider_from_ibv_device(ibv_device *,
                                                const nvshmemt_ibv_function_table *);
static const char *name(ibv_device *device) { return device->name; }

// Compile the actual default, environment parser, and three consumer blocks.
#define SAILSHMEM_ERR_LOG_GATE 0
using nvshmemi_env_string = const char *;
static inline int nvshmemi_getenv_string(const char *, nvshmemi_env_string,
                                        nvshmemi_env_string *, bool *, bool);
static const char *hca_default();
static const char *nvshmemi_conf_get(const char *) { return nullptr; }
#define INFO(...) ((void)0)
#define NVSHMEMI_WARN_PRINT(...) ((void)0)
struct filter_options { const char *HCA_PREFIX; bool HCA_PREFIX_provided; };
struct filter_state { const filter_options *options; };
using nvshmemi_options_s = filter_options;
static bool filter_ibrc(const filter_options &, const char *);
static bool filter_ibgda(const filter_options &, const char *);

static void check_prefix_filters() {
    assert(unsetenv("SAILSHMEM_HCA_PREFIX") == 0);
    assert(unsetenv("NVSHMEM_HCA_PREFIX") == 0);
    assert(hca_default() && strcmp(hca_default(), "^smi") == 0);
    filter_options options = {};
    assert(nvshmemi_getenv_string("HCA_PREFIX", hca_default(), &options.HCA_PREFIX,
                                 &options.HCA_PREFIX_provided, false) == 0);
    assert(!options.HCA_PREFIX_provided && options.HCA_PREFIX);
    char text[64];
    assert(snprintf(text, sizeof(text), "default=%s current=%s", hca_default(),
                    options.HCA_PREFIX) == 25);
    for (const char *device : {"mlx5_0", "ibp13s0", "fic2_soe_bond0", "vsolar0", "rxe0", "troce_0"}) {
        auto provider = nic_provider_from_name(device);
        assert(filter_ibrc(options, device) == (provider != NIC_PROVIDER_UNKNOWN));
        assert(filter_ibgda(options, device) == (provider != NIC_PROVIDER_UNKNOWN));
    }
    for (const char *prefix : {"mlx5", "fic2", "vsolar", "ibp", "troce", ""}) {
        assert(setenv("SAILSHMEM_HCA_PREFIX", prefix, 1) == 0);
        // The primary prefix takes precedence over the legacy fallback.
        assert(setenv("NVSHMEM_HCA_PREFIX", "unmatched", 1) == 0);
        assert(nvshmemi_getenv_string("HCA_PREFIX", hca_default(), &options.HCA_PREFIX,
                                     &options.HCA_PREFIX_provided, false) == 0);
        assert(options.HCA_PREFIX_provided && strcmp(options.HCA_PREFIX, prefix) == 0);
        for (const char *device : {"mlx5_0", "ibp13s0", "fic2_soe_bond0", "vsolar0", "troce_bond_0", "rxe0"}) {
            bool expected = strstr(device, prefix) != nullptr;
            assert(filter_ibrc(options, device) == expected);
            assert(filter_ibgda(options, device) == expected);
        }
    }
    assert(unsetenv("SAILSHMEM_HCA_PREFIX") == 0);
    assert(setenv("NVSHMEM_HCA_PREFIX", "fic2", 1) == 0);
    assert(nvshmemi_getenv_string("HCA_PREFIX", hca_default(), &options.HCA_PREFIX,
                                 &options.HCA_PREFIX_provided, false) == 0);
    assert(options.HCA_PREFIX_provided && strcmp(options.HCA_PREFIX, "fic2") == 0);
    assert(filter_ibrc(options, "fic2_soe_bond0") && !filter_ibrc(options, "mlx5_0"));
    assert(unsetenv("NVSHMEM_HCA_PREFIX") == 0);
}

int main() {
    static_assert(NIC_PROVIDER_MLX5 == 1 && NIC_PROVIDER_EIC == 3 &&
                      NIC_PROVIDER_TROCE == 4,
                  "Keep provider IDs stable across release branches");
    const struct { const char *name; nic_provider_type_t provider; } cases[] = {
        {"mlx5_0", NIC_PROVIDER_MLX5}, {"ibp13s0", NIC_PROVIDER_MLX5},
        {"fic2_soe_bond0", NIC_PROVIDER_EIC}, {"vsolar0", NIC_PROVIDER_EIC},
        {"troce_bond_0", NIC_PROVIDER_TROCE},
        {"tsoe_bond_0", NIC_PROVIDER_UNKNOWN}, {"srdma_bond_0", NIC_PROVIDER_UNKNOWN},
        {"unknown", NIC_PROVIDER_UNKNOWN},
        {"", NIC_PROVIDER_UNKNOWN}, {nullptr, NIC_PROVIDER_UNKNOWN},
    };
    nvshmemt_ibv_function_table table = {name};
    for (const auto &entry : cases) {
        ibv_device device = {entry.name};
        assert(nic_provider_from_name(entry.name) == entry.provider);
        assert(nic_detect_provider(entry.name, nullptr) == entry.provider);
        assert(nic_provider_from_ibv_device(&device, &table) == entry.provider);
    }
    ibv_device device = {"mlx5_0"};
    assert(nic_provider_from_ibv_device(nullptr, &table) == NIC_PROVIDER_UNKNOWN);
    assert(nic_provider_from_ibv_device(&device, nullptr) == NIC_PROVIDER_UNKNOWN);
    table.get_device_name = nullptr;
    assert(nic_provider_from_ibv_device(&device, &table) == NIC_PROVIDER_UNKNOWN);
    assert(ibrc_ops_for_provider(NIC_PROVIDER_MLX5) == &mlx5_ops);
    assert(ibrc_ops_for_provider(NIC_PROVIDER_EIC) == &eic_ops);
    assert(ibrc_ops_for_provider(NIC_PROVIDER_TROCE) == &troce_ops);
    for (int id : {0, 2, 5, 6})
        assert(ibrc_ops_for_provider(static_cast<nic_provider_type_t>(id)) == nullptr);
    check_prefix_filters();
    puts("PASS: MLX5/EIC/TROCE detection, virtual EIC names and unsupported provider rejection");
    puts("PASS: printable HCA default, auto-detection, explicit filters and primary-prefix precedence with legacy fallback");
}
