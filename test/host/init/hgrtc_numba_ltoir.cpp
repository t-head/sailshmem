/*
 * Copyright (c) 2025, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */
#include <hgrtc.h>
#include <hggc.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <hgJitLink.h>
#include <vector>
#include <iostream>
#include <fstream>

#define HGJITLINK_CHECK(linker, call)                                                        \
    do {                                                                                     \
        hgJitLinkResult res = (call);                                                        \
        if (res != HGJITLINK_SUCCESS) {                                                      \
            std::cerr << "HGJITLink error: " << res << " at " << __FILE__ << ":" << __LINE__ \
                      << std::endl;                                                          \
            return 1;                                                                        \
        }                                                                                    \
    } while (0)

// This kernel just includes NVSHMEM
// If it passes when run against the NVSHMEM LTOIR library
// we know NVSHMEM is HGRTC/Numba/LTO-IR compliant
const char *include_test_kernel =
    "\
#define __NVSHMEM_NUMBA_SUPPORT__ 1 \n\
#include<nvshmem.h>                 \n\
#include<nvshmemx.h>               \n";

const char *nvshmem_kernel =
    "\
    #define __NVSHMEM_NUMBA_SUPPORT__ 1 \n\
    extern \"C\" {\n\
    // Need forward declarations of the NVSHMEM functions so we can generate the LTO-IR          \n\
    // They are satisfied at link time against the LTO kernel with the headers                   \n\
    __device__ void nvshmem_int_put_nbi(int * src, int * dest, size_t num_elems, int pe);        \n\
    __device__ void nvshmem_quiet(void);                                                         \n\
    __device__ int nvshmem_my_pe(void);                                                          \n\
    __device__ int nvshmem_n_pes(void);                                                          \n\
    }                                                                                             \n\
     __global__ void nvshmem_put_quiet_kernel(int *src, int *dest, size_t num_elems)             \n\
    {                                                                                            \n\
        int pe;                                                                                  \n\
                                                                                                 \n\
        pe = (nvshmem_my_pe() + 1) % nvshmem_n_pes();                                            \n\
        nvshmem_int_put_nbi(src, dest, num_elems, pe);                                           \n\
        nvshmem_quiet();                                                                         \n\
    }                                                                                            \n\
\n";

int main() {
    const char *ppu_sdk, *nvshmem_prefix;
    std::string ppu_include_arg;
    std::string nvshmem_include_arg;
    hgrtcResult result1, result2;
    hgrtcProgram nvshmem_kern, include_test_kern;
    size_t compile_log_size, ptx_size;
    char *compile_log, *ptx;

    ppu_sdk = getenv("PPU_SDK");
    if (!ppu_sdk) {
        fprintf(stderr, "This test requires PPU_SDK to be set in the environment.\n");
        return 1;
    }

    nvshmem_prefix = getenv("NVSHMEM_PREFIX");
    if (!nvshmem_prefix) {
        fprintf(stderr, "this test requires NVSHMEM_PREFIX to be set in the environment.\n");
        return 1;
    }

    ppu_include_arg.assign(ppu_sdk);
    nvshmem_include_arg.assign(nvshmem_prefix);

    ppu_include_arg.append("/include");
    nvshmem_include_arg.append("/include");

    const char *compile_opts_header_only[] = {"-std=c++17",
                                              "-default-device",
                                              "-arch",
                                              "ppu_10",
                                              "-rdc",
                                              "true",
                                              "-dlto",
                                              "-I",
                                              ppu_include_arg.c_str(),
                                              "-I",
                                              nvshmem_include_arg.c_str()};

    const char *compile_opts[] = {
        "-std=c++17", "-default-device",       "-rdc", "true", "-arch", "ppu_10", "-dlto",
        "-I",         ppu_include_arg.c_str()};

    /**
     * Compile NVSHMEM Kernel
     */

    result1 = hgrtcCreateProgram(&nvshmem_kern, nvshmem_kernel, "put_quiet.cu", 0, NULL, NULL);
    if (result1 != HGRTC_SUCCESS) {
        fprintf(stderr, "Failed to create program with error %s\n", hgrtcGetErrorString(result1));
        return 1;
    }

    result1 = hgrtcCompileProgram(nvshmem_kern, sizeof(compile_opts) / sizeof(compile_opts[0]),
                                  compile_opts);
    if (result1 != HGRTC_SUCCESS) {
        fprintf(stderr, "Failed to compile nvshmem kernel with error %s\n",
                hgrtcGetErrorString(result1));
        result1 = hgrtcGetProgramLogSize(nvshmem_kern, &compile_log_size);
        if (compile_log_size > 0) {
            compile_log = (char *)malloc(compile_log_size);
            if (compile_log) {
                hgrtcGetProgramLog(nvshmem_kern, compile_log);
                fprintf(stderr, "Compilation log. \n%s", compile_log);
            }
        }
        return 1;
    }

    /**
     * Compile include kernel as header-only library
     */
    result2 = hgrtcCreateProgram(&include_test_kern, include_test_kernel, "include_nvshmem.cu", 0,
                                 NULL, NULL);
    if (result2 != HGRTC_SUCCESS) {
        fprintf(stderr, "Failed to create program with error %s\n", hgrtcGetErrorString(result2));
        return 1;
    }

    result2 = hgrtcCompileProgram(
        include_test_kern, sizeof(compile_opts_header_only) / sizeof(compile_opts_header_only[0]),
        compile_opts_header_only);
    if (result2 != HGRTC_SUCCESS) {
        fprintf(stderr, "Failed to compile nvshmem include program with error %s\n",
                hgrtcGetErrorString(result2));
        result2 = hgrtcGetProgramLogSize(include_test_kern, &compile_log_size);
        if (compile_log_size > 0) {
            compile_log = (char *)malloc(compile_log_size);
            if (compile_log) {
                hgrtcGetProgramLog(include_test_kern, compile_log);
                fprintf(stderr, "Compilation log. \n%s", compile_log);
            }
        }
        return 1;
    }

    // Get LTO IR for nvshmem_kernel
    size_t prog1_size;
    hgrtcGetLTOIRSize(nvshmem_kern, &prog1_size);
    std::vector<char> lto_ir1(prog1_size);
    hgrtcGetLTOIR(nvshmem_kern, lto_ir1.data());

    // Get LTO IR for include_test_kernel
    size_t prog2_size;
    hgrtcGetLTOIRSize(include_test_kern, &prog2_size);
    std::vector<char> lto_ir2(prog2_size);
    hgrtcGetLTOIR(include_test_kern, lto_ir2.data());
    std::cout << "NVSHMEM kernel size " << prog1_size << "\n";
    std::cout << "NVSHMEM header-only library size " << prog2_size << "\n";
    std::ofstream ostrm("header_only.ll", std::ios::binary);
    ostrm.write(lto_ir2.data(), prog2_size);
    // Create HGJitLink linker
    hgJitLinkHandle linker;
    const char *link_opts[] = {"-arch=ppu_10", "-lto", "-verbose"};
    HGJITLINK_CHECK(linker, hgJitLinkCreate(&linker, 2, link_opts));

    // Add both LTO IRs to linker
    HGJITLINK_CHECK(linker, hgJitLinkAddData(linker, HGJITLINK_INPUT_LTOIR, lto_ir2.data(),
                                             prog2_size, "include_test_kernel"));
    HGJITLINK_CHECK(linker, hgJitLinkAddData(linker, HGJITLINK_INPUT_LTOIR, lto_ir1.data(),
                                             prog1_size, "nvshmem_kernel"));
    // Finalize and get cubin
    size_t cubin_size;
    HGJITLINK_CHECK(linker, hgJitLinkComplete(linker));

    size_t log_size = 0;
    hgJitLinkGetErrorLogSize(linker, &log_size);

    if (log_size > 1) {
        std::vector<char> link_log(log_size);
        hgJitLinkGetErrorLog(linker, link_log.data());
        std::cout << "Linker log:\n" << link_log.data() << "\n";
    }

    HGJITLINK_CHECK(linker, hgJitLinkGetLinkedHgbinSize(linker, &cubin_size));
    std::vector<char> cubin(cubin_size);
    HGJITLINK_CHECK(linker, hgJitLinkGetLinkedHgbin(linker, cubin.data()));

    // Cleanup
    HGJITLINK_CHECK(linker, hgJitLinkDestroy(&linker));
    hgrtcDestroyProgram(&nvshmem_kern);
    hgrtcDestroyProgram(&include_test_kern);

    std::cout << "Linking successful. Final CUBIN size: " << cubin_size << " bytes\n";
    return 0;
}
