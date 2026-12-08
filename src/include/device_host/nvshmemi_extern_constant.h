/*
 * Copyright (c) 2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Common EXTERN_CONSTANT macro definition for device __constant__ symbols.
 *
 * Selects the appropriate linkage qualifier based on the active compiler:
 *   - RDC / HGRTC:    extern __constant__  (resolved by device linker, hgJitLink/hgLinkAddData for
 *                     HGRTC)
 *   - Clang HGGC:     extern __constant__ (e.g. when compiling as LTOIR)
 *   - Clang bitcode:  extern address_space(4) (LLVM address_space(4) maps to __constant__)
 *   - Non-RDC hgcc:   __constant__  (per-TU copy, implicit internal linkage as each module gets
 *                     its own symbol definition)
 *
 * Each consumer includes this header, declares its variable, then #undefs the
 * macro to prevent leaking.  Callers that need special handling (e.g. the
 * HGRTC+Numba path in nvshmemi_common_device_defines.cuh) may #define
 * EXTERN_CONSTANT before including this header to skip the default logic.
 */
#ifndef EXTERN_CONSTANT

#if defined(__HGGCCC_RDC__) || defined(__HGGCCC_RTC__)
#define EXTERN_CONSTANT extern __constant__
// Standalone clang only; hgcc -ccbin=clang takes the non-RDC hgcc branch below.
#elif defined(__clang__) && !defined(__HGGC__)
#ifdef __HGGCCC__
// Clang HGGC mode: use __constant__ only (avoid address_space to fix LLVM21)
#define EXTERN_CONSTANT extern __constant__
#else
// Plain Clang-to-HGTIX bitcode: use address_space(4) only
#define EXTERN_CONSTANT extern __attribute__((address_space(4)))
#endif
#elif defined(__HGGCCC__)
// Non-RDC hgcc: per-TU __constant__ copy (internal linkage is implicit).
// Only functional with nvshmemx_hgmodule_init / nvshmemx_hglibrary_init.
#define EXTERN_CONSTANT __constant__
#endif

#endif /* EXTERN_CONSTANT */
