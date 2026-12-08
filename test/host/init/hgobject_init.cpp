/*
 * Copyright (c) 2025, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */
#include <cstdio>
#include <iostream>
#include <fstream>
#include <unistd.h>
#include <libgen.h>
#include <hggc_runtime.h>
#include <hggc.h>

#include <nvshmem.h>
#include <nvshmemx.h>
#include "utils.h"

#define HGGC_RUNTIME_CHECK(stmt)                                                  \
    do {                                                                          \
        hggcError_t result = (stmt);                                              \
        if (hggcSuccess != result) {                                              \
            fprintf(stderr, "[%s:%d] hggc failed with %s \n", __FILE__, __LINE__, \
                    hggcGetErrorString(result));                                  \
            status = -1;                                                          \
            goto out;                                                             \
        }                                                                         \
        assert(hggcSuccess == result);                                            \
    } while (0)

struct test_args_s {
    bool use_hglibrary;
};

class TestHGObject {
   public:
    explicit TestHGObject(std::vector<char> &fatbin_buffer, std::string kernel_name)
        : fatbin_(fatbin_buffer), name_(kernel_name) {}
    virtual ~TestHGObject() = default;
    virtual int initialize(HGfunction *function) = 0;
    virtual int finalize(void) = 0;

   protected:
    std::vector<char> fatbin_;
    std::string name_;
};

class TestHGmodule : public TestHGObject {
   public:
    explicit TestHGmodule(std::vector<char> &fatbin, std::string kernel) noexcept
        : TestHGObject(fatbin, kernel) {}
    ~TestHGmodule() = default;
    int initialize(HGfunction *function) {
        int status = -1;
        /** Load result **/
        HG_CHECK(hgModuleLoadData(&mod_, fatbin_.data()));
        status = nvshmemx_hgmodule_init(mod_);
        if (status) {
            fprintf(stderr, "error: nvshmemx_hgmodule_init failed.\n");
            return -1;
        }
        HG_CHECK(hgModuleGetFunction(function, mod_, name_.c_str()));
        printf("Successfully loaded fatbin using HGmodule\n");
        return (status);
    }

    int finalize(void) {
        /** Cleanup **/
        int status = nvshmemx_hgmodule_finalize(mod_);
        if (status) {
            fprintf(stderr, "error: nvshmemx_hgmodule_finalize failed.\n");
        }
        HG_CHECK(hgModuleUnload(mod_));
        return (status);
    }

   private:
    HGmodule mod_;
};

class TestHGLibrary : public TestHGObject {
   public:
    explicit TestHGLibrary(std::vector<char> &fatbin, std::string kernel) noexcept
        : TestHGObject(fatbin, kernel) {}
    ~TestHGLibrary() = default;
    int initialize(HGfunction *function) {
#if HGGC_VERSION > 12000
        HGkernel kernel;
        int status = -1;
        /** Load result using default JIT and library options **/
        HG_CHECK(hgLibraryLoadData(&lib_, fatbin_.data(), NULL, NULL, 0, NULL, NULL, 0));
        status = nvshmemx_hglibrary_init(lib_);
        if (status) {
            fprintf(stderr, "error: nvshmemx_hglibrary_init failed.\n");
            return -1;
        }
        HG_CHECK(hgLibraryGetKernel(&kernel, lib_, name_.c_str()));
        HG_CHECK(hgKernelGetFunction(function, kernel));
        printf("Successfully loaded fatbin using hglibrary\n");
        return (status);
#else
        return (-1); /* Unsupported */
#endif
    }

    int finalize(void) {
#if HGGC_VERSION > 12000
        /** Cleanup **/
        int status = nvshmemx_hglibrary_finalize(lib_);
        if (status) {
            fprintf(stderr, "error: nvshmemx_hglibrary_finalize failed.\n");
        }
        HG_CHECK(hgLibraryUnload(lib_));
        return (status);
#else
        return (-1); /* Unsupported */
#endif
    }

   private:
#if HGGC_VERSION > 12000
    HGlibrary lib_;
#else
    void *lib_;
#endif
};

// Default: Check for HGGC version and if on older HGGC, use module else use library
static void detect_module_or_library_support(struct test_args_s *args) {
    int hggc_driver_version = -1;
    char *use_module = NULL;
    __attribute__((unused)) int status = -1;
    (*args).use_hglibrary = false;
    HGGC_RUNTIME_CHECK(hggcDriverGetVersion(&hggc_driver_version));
    if (hggc_driver_version >= 12000) {
        (*args).use_hglibrary = true;
    } else {
        return;
    }

    use_module = getenv("NVSHMEMTEST_USE_HGmodule");
    if (use_module) (*args).use_hglibrary = false;

out:
    return;
}

int main(int argc, char **argv) {
    int mype;
    int status = 0;
    TestHGObject *t = nullptr;
    HGfunction function;
    const char *kernel_name = "_Z14kernel_nvshmemPi";

    struct test_args_s test_args = {0};

    init_wrapper(&argc, &argv);
    detect_module_or_library_support(&test_args);

    int *destination = (int *)nvshmem_malloc(sizeof(int));
    void *args[] = {&destination};
    int received = 0;

    mype = nvshmem_my_pe();

    char exe_path[1000];
    size_t count = readlink("/proc/self/exe", exe_path, 1000);
    exe_path[count] = '\0';

    char *exe_dir = dirname(exe_path);
    char fatbin_path[1000];
    strcpy(fatbin_path, exe_dir);
    strcat(fatbin_path, "/kernel_nvshmem.fatbin");

    std::ifstream file(fatbin_path, std::ios::binary | std::ios::ate);
    std::streamsize size = file.tellg();
    file.seekg(0, std::ios::beg);
    std::vector<char> fatbin_buffer(size);
    if (file.read(fatbin_buffer.data(), size)) {
        printf("Successfully loaded file %s\n", fatbin_path);
    } else {
        printf("Failed to read file %s\n", fatbin_path);
        status = 1;
        goto cleanup;
    }

    /** Load Result **/
    nvshmemx_barrier_all_on_stream(0);
    if (!test_args.use_hglibrary)
        t = new TestHGmodule(fatbin_buffer, kernel_name);
    else
        t = new TestHGLibrary(fatbin_buffer, kernel_name);
    t->initialize(&function);

    /** Run **/
    HG_CHECK(hgLaunchKernel(function, 1, 1, 1, 1, 1, 1, 0, 0, args, 0));
    nvshmemx_barrier_all_on_stream(0);
    HGGC_CHECK(hggcDeviceSynchronize());

    HGGC_CHECK(hggcMemcpy(&received, destination, sizeof(int), hggcMemcpyDeviceToHost));
    nvshmem_free(destination);
    if (received != 3 * mype + 14) {
        printf("error: expected = %d, received = %d\n", 3 * mype + 14, received);
        status = 1;
        goto cleanup;
    }

cleanup:
    /** Cleanup **/
    if (t != nullptr) t->finalize();
    if (t != nullptr) delete t;

    finalize_wrapper();

    if (!status) {
        printf("PASSED\n");
    }
    return status;
}
