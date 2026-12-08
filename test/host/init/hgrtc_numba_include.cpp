/*
 * Copyright (c) 2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */
#include <hgrtc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <vector>

namespace {

const char *numba_include_kernel =
    R"(
#define __NVSHMEM_NUMBA_SUPPORT__ 1
#include <nvshmem.h>
#include <nvshmemx.h>
extern "C" __global__ void nvshmem_numba_include_kernel() {}
)";

void print_compile_log(hgrtcProgram prog) {
    size_t compile_log_size = 0;
    hgrtcGetProgramLogSize(prog, &compile_log_size);
    if (compile_log_size <= 1) return;

    std::vector<char> compile_log(compile_log_size);
    hgrtcGetProgramLog(prog, compile_log.data());
    fprintf(stderr, "Compilation log.\n%s", compile_log.data());
}

}  // namespace

int main() {
    const char *ppu_sdk = getenv("PPU_SDK");
    if (!ppu_sdk) {
        fprintf(stderr, "This test requires PPU_SDK to be set in the environment.\n");
        return 1;
    }

    const char *nvshmem_prefix = getenv("NVSHMEM_PREFIX");
    if (!nvshmem_prefix) {
        fprintf(stderr, "This test requires NVSHMEM_PREFIX to be set in the environment.\n");
        return 1;
    }

    std::string ppu_include_arg(ppu_sdk);
    std::string ppu_cccl_include_arg(ppu_sdk);
    std::string nvshmem_include_arg(nvshmem_prefix);

    ppu_include_arg.append("/include");
    ppu_cccl_include_arg.append("/include/cccl");
    nvshmem_include_arg.append("/include");

    /* Match Numba/HGRTC behavior: do not use -default-device to paper over
     * unannotated functions in headers included by nvshmem4py kernels. */
    const char *compile_opts[] = {"-std=c++17",
                                  "-arch",
                                  "ppu_10",
                                  "-rdc",
                                  "true",
                                  "-I",
                                  ppu_include_arg.c_str(),
                                  "-I",
                                  ppu_cccl_include_arg.c_str(),
                                  "-I",
                                  nvshmem_include_arg.c_str()};

    hgrtcProgram numba_include_prog;
    hgrtcResult result = hgrtcCreateProgram(&numba_include_prog, numba_include_kernel,
                                            "nvshmem_numba_include.cu", 0, NULL, NULL);
    if (result != HGRTC_SUCCESS) {
        fprintf(stderr, "Failed to create program with error %s\n", hgrtcGetErrorString(result));
        return 1;
    }

    result = hgrtcCompileProgram(numba_include_prog,
                                 sizeof(compile_opts) / sizeof(compile_opts[0]), compile_opts);
    if (result != HGRTC_SUCCESS) {
        fprintf(stderr, "Failed to compile program with error %s\n", hgrtcGetErrorString(result));
        print_compile_log(numba_include_prog);
        hgrtcDestroyProgram(&numba_include_prog);
        return 1;
    }

    hgrtcDestroyProgram(&numba_include_prog);
    return 0;
}
