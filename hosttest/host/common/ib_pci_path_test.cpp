/*
 * Copyright (c) 2026, NVIDIA CORPORATION. All rights reserved.
 *
 * See License.txt for license information
 */

/* Host-only harness for the production path functions. Run with
 * bash tests/host/common/run_ib_pci_path_test.sh
 * The runner compiles the actual function bodies; only RDMA discovery and the
 * sysfs entry point are mocked. Path resolution uses real temporary symlinks.
 */
#include <errno.h>
#include <infiniband/verbs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <string>
#include <vector>

#define SAILSHMEM_ERR_LOG_GATE 0
#include "non_abi/nvshmemx_error.h"

/* MAXPATHSIZE is extracted from transport_common.h by the runner. */
#define INFO(level, ...) do { if (level) fprintf(stderr, __VA_ARGS__); } while (0)
#define CHECK(condition) do {                                                     \
    if (!(condition)) {                                                           \
        fprintf(stderr, "FAIL at line %d: %s\n", __LINE__, #condition);            \
        abort();                                                                 \
    }                                                                            \
} while (0)

struct ibgda_device {
    struct { ibv_device *dev; bool data_direct; } common_device;
};
struct nvshmemt_ibv_function_table {
    const char *(*get_device_name)(ibv_device *);
};
struct nvshmemt_mlx5dv_function_table {
    bool (*mlx5dv_internal_is_supported)(ibv_device *);
    int (*mlx5dv_internal_get_data_direct_sysfs_path)(ibv_context *, char *, size_t);
    ibv_mr *(*mlx5dv_internal_reg_dmabuf_mr)(ibv_pd *, uint64_t, size_t, uint64_t, int, int, int);
};

int nvshmemt_ib_iface_get_pci_path(const char *, char **, int);
int nvshmemt_ib_iface_get_mlx_path(ibv_device *, ibv_context *, char **,
                                const nvshmemt_ibv_function_table *,
                                const nvshmemt_mlx5dv_function_table *, bool *, int);
static int eic_get_pci_path(ibgda_device *, char **, int);

/* IBRC uses a separate callback signature from IBGDA. */
static int eic_get_pci_path(ibv_device *, ibv_context *, const nvshmemt_ibv_function_table *,
                          char **, bool *, int);

static const char *get_device_name(ibv_device *dev) { return dev->name; }
static nvshmemt_ibv_function_table ftable = {get_device_name};
static std::string fixture_link;
static std::string last_path;
static int realpath_error;
static int realpath_calls;

static char *test_realpath(const char *path, char *resolved) {
    CHECK(resolved == NULL);
    ++realpath_calls;
    last_path = path;
    if (realpath_error) {
        errno = realpath_error;
        return NULL;
    }
    return ::realpath(fixture_link.c_str(), NULL);
}

#ifdef NVSHMEM_USE_MLX5DV
static bool dmabuf_capable = true;
static int data_direct_result;
static bool is_supported(ibv_device *) { return true; }
static int get_data_direct_path(ibv_context *, char *buf, size_t size) {
    if (data_direct_result) return data_direct_result;
    const int length = snprintf(buf, size, "/devices/pci-direct");
    CHECK(length >= 0 && (size_t)length < size);
    return 0;
}
static ibv_mr *reg_dmabuf(ibv_pd *, uint64_t, size_t, uint64_t, int, int, int) { return NULL; }
bool nvshmemt_mlx5dv_dmabuf_capable(ibv_context *, const nvshmemt_ibv_function_table *,
                                  const nvshmemt_mlx5dv_function_table *) {
    return dmabuf_capable;
}
#endif

int main() {
    char fixture_root[] = "/tmp/sailshmem-pci-path.XXXXXX";
    CHECK(mkdtemp(fixture_root) != NULL);
    std::vector<std::string> dirs(1, fixture_root);
    for (int i = 0; i < 16; ++i) {
        const std::string next = dirs.back() + "/" + std::string(80, 'a' + i);
        CHECK(mkdir(next.c_str(), 0700) == 0);
        dirs.push_back(next);
    }
    fixture_link = dirs.front() + "/short";
    CHECK(symlink(dirs.back().c_str(), fixture_link.c_str()) == 0);
    char *expected = ::realpath(fixture_link.c_str(), NULL);
    CHECK(expected != NULL && strlen(expected) > MAXPATHSIZE);

    char sentinel;
    char *path = &sentinel;
    CHECK(nvshmemt_ib_iface_get_pci_path(NULL, &path, 0) == NVSHMEMX_ERROR_INVALID_VALUE);
    CHECK(path == &sentinel);
    CHECK(nvshmemt_ib_iface_get_pci_path("mlx5_0", NULL, 0) == NVSHMEMX_ERROR_INVALID_VALUE);
    CHECK(realpath_calls == 0);

    const size_t overhead = strlen("/sys/class/infiniband/") + strlen("/device");
    const std::string exact_fit(MAXPATHSIZE - 1 - overhead, 'x');
    CHECK(nvshmemt_ib_iface_get_pci_path(exact_fit.c_str(), &path, 0) == NVSHMEMX_SUCCESS);
    CHECK(path != NULL && strcmp(path, expected) == 0);
    CHECK(last_path.size() == MAXPATHSIZE - 1);
    free(path);
    const int calls_before_truncation = realpath_calls;
    path = &sentinel;
    CHECK(nvshmemt_ib_iface_get_pci_path((exact_fit + "x").c_str(), &path, 0) ==
          NVSHMEMX_ERROR_INVALID_VALUE);
    CHECK(path == NULL && realpath_calls == calls_before_truncation);

    const int errors[] = {ENOENT, ENOMEM};
    for (size_t i = 0; i < sizeof(errors) / sizeof(errors[0]); ++i) {
        realpath_error = errors[i];
        path = &sentinel;
        const int status = nvshmemt_ib_iface_get_pci_path("mlx5_0", &path, 0);
        CHECK(status == NVSHMEMX_ERROR_INTERNAL);
        CHECK(path == NULL);
    }
    realpath_error = 0;

    ibv_device verbs_dev = {};
    ibgda_device device = {{&verbs_dev, true}};
    const char *names[] = {"fic2_soe_bond0"};
    int (*callbacks[])(ibgda_device *, char **, int) = {
        eic_get_pci_path};
    for (size_t i = 0; i < sizeof(callbacks) / sizeof(callbacks[0]); ++i) {
        strcpy(verbs_dev.name, names[i]);
        device.common_device.data_direct = true;
        CHECK(callbacks[i](&device, &path, 0) == NVSHMEMX_SUCCESS);
        CHECK(!device.common_device.data_direct && path != NULL && strcmp(path, expected) == 0);
        CHECK(last_path == std::string("/sys/class/infiniband/") + names[i] + "/device");
        free(path);
    }



    const char *ibrc_names[] = {"fic2_soe_bond0"};
    int (*ibrc_callbacks[])(ibv_device *, ibv_context *, const nvshmemt_ibv_function_table *,
                           char **, bool *, int) = {
        eic_get_pci_path};
    for (size_t i = 0; i < sizeof(ibrc_callbacks) / sizeof(ibrc_callbacks[0]); ++i) {
        strcpy(verbs_dev.name, ibrc_names[i]);
        bool direct = true;
        CHECK(ibrc_callbacks[i](&verbs_dev, NULL, NULL, &path, &direct, 0) == NVSHMEMX_SUCCESS);
        CHECK(!direct && path != NULL && strcmp(path, expected) == 0);
        CHECK(last_path == std::string("/sys/class/infiniband/") + ibrc_names[i] + "/device");
        free(path);

        const int calls_before_invalid = realpath_calls;
        path = &sentinel;
        direct = true;
        CHECK(ibrc_callbacks[i](NULL, NULL, &ftable, &path, &direct, 0) ==
              NVSHMEMX_ERROR_INVALID_VALUE);
        CHECK(path == &sentinel && direct);
        CHECK(ibrc_callbacks[i](&verbs_dev, NULL, &ftable, NULL, &direct, 0) ==
              NVSHMEMX_ERROR_INVALID_VALUE);
        CHECK(direct);
        CHECK(ibrc_callbacks[i](&verbs_dev, NULL, &ftable, &path, NULL, 0) ==
              NVSHMEMX_ERROR_INVALID_VALUE);
        CHECK(path == &sentinel && realpath_calls == calls_before_invalid);

        for (size_t j = 0; j < sizeof(errors) / sizeof(errors[0]); ++j) {
            realpath_error = errors[j];
            path = &sentinel;
            direct = true;
            const int status = ibrc_callbacks[i](&verbs_dev, NULL, &ftable, &path, &direct, 0);
            CHECK(status == NVSHMEMX_ERROR_INTERNAL);
            CHECK(path == NULL && !direct);
        }
        realpath_error = 0;
    }

    strcpy(verbs_dev.name, "mlx5_0");
    bool data_direct = true;
    CHECK(nvshmemt_ib_iface_get_mlx_path(&verbs_dev, NULL, &path, &ftable, NULL,
                                        &data_direct, 0) == NVSHMEMX_SUCCESS);
    CHECK(!data_direct && path != NULL && strcmp(path, expected) == 0);
    CHECK(last_path == "/sys/class/infiniband/mlx5_0/device");
    free(path);

#ifdef NVSHMEM_USE_MLX5DV
    ibv_context context = {};
    nvshmemt_mlx5dv_function_table dv = {is_supported, get_data_direct_path, reg_dmabuf};
    for (int mode = 0; mode < 3; ++mode) {
        data_direct_result = mode == 1 ? ENOTSUP : 0;
        dmabuf_capable = mode != 2;
        CHECK(nvshmemt_ib_iface_get_mlx_path(&verbs_dev, &context, &path, &ftable, &dv,
                                            &data_direct, 0) == NVSHMEMX_SUCCESS);
        CHECK(data_direct == (mode == 0));
        CHECK(path != NULL && strcmp(path, expected) == 0);
        CHECK(last_path == (mode == 0 ? "/sys/devices/pci-direct"
                                     : "/sys/class/infiniband/mlx5_0/device"));
        free(path);
    }
#endif

    free(expected);
    CHECK(unlink(fixture_link.c_str()) == 0);
    for (std::vector<std::string>::reverse_iterator i = dirs.rbegin(); i != dirs.rend(); ++i)
        CHECK(rmdir(i->c_str()) == 0);
    puts("PASS: PCI path boundaries, long symlink output, errors and provider callbacks");
    return EXIT_SUCCESS;
}

/* Redirect only the production functions appended by the runner. */
#define realpath test_realpath
