/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <climits>
#include <hggc.h>
#include <hggc_runtime.h>
#if __has_include(<hggc_ad.h>)
#include <hggc_ad.h>
#endif
#if defined(HGGCAD_VERSION) && HGGCAD_VERSION >= 1009
#pragma weak hgLaunchKernelExAD
#endif

namespace sailshmem {
inline bool has_launch_attributes() {
#if defined(HGGCAD_VERSION) && HGGCAD_VERSION >= 1009
    return hgLaunchKernelExAD != nullptr;
#else
    return false;
#endif
}

inline HGresult launch_with_attributes(HGfunction function, dim3 grid, dim3 block, void **args,
                                       size_t smem, HGstream stream, bool sub_dispatch,
                                       bool cooperative) {
#if defined(HGGCAD_VERSION) && HGGCAD_VERSION >= 1009
    if (smem > UINT_MAX) return HGGC_ERROR_INVALID_VALUE;
    HGlaunchAttributeAD attrs[2]{};
    HGlaunchConfigAD config = {grid.x, grid.y, grid.z, block.x, block.y, block.z,
                               static_cast<unsigned int>(smem), stream, attrs, 1};

    attrs[0].id = HGAD_LAUNCH_ATTRIBUTE_SCHED_PREFERENCE;
    auto &preference = attrs[0].value.schedPreference;
    preference.blocksPerMultiprocessor = 1;
    preference.gridStepX = 1;
    preference.gridStepY = 1;
    preference.flags = sub_dispatch ? HGAD_SCHED_PREFER_SYMM : HGAD_SCHED_PREFER_NONE;

    if (cooperative) {
        attrs[config.numAttrs].id = HGAD_LAUNCH_ATTRIBUTE_COOPERATIVE;
        attrs[config.numAttrs].value.cooperative = 1;
        ++config.numAttrs;
    }
    return hgLaunchKernelExAD(&config, function, args, nullptr);
#else
    return HGGC_ERROR_NOT_SUPPORTED;
#endif
}

// Both registered kernels and loaded modules use the same driver launch configuration.
#define SAILSHMEM_LAUNCH_KERNEL(function, grid, block, args, smem, stream, sub_dispatch, cooperative) \
    ::sailshmem::launch_with_attributes(function, grid, block, args, smem, stream, sub_dispatch, cooperative)

inline hggcError_t launch_runtime_kernel(const void *kernel, dim3 grid, dim3 block, void **args,
                                         size_t smem, hggcStream_t stream, bool sub_dispatch,
                                         bool cooperative) {
    hggcFunction_t function;
    if (has_launch_attributes() && hggcGetFuncBySymbol(&function, kernel) == hggcSuccess) {
        HGresult result = SAILSHMEM_LAUNCH_KERNEL(function, grid, block, args, smem, stream,
                                                sub_dispatch, cooperative);
        if (result != HGGC_ERROR_NOT_SUPPORTED) return static_cast<hggcError_t>(result);
    }
    return cooperative ? hggcLaunchCooperativeKernel(kernel, grid, block, args, smem, stream)
                       : hggcLaunchKernel(kernel, grid, block, args, smem, stream);
}
}  // namespace sailshmem
