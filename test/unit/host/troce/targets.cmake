# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0

# Included by src/CMakeLists.txt for the standalone TROCE regression targets.
add_executable(troce_gate_test EXCLUDE_FROM_ALL ../test/unit/host/troce/masked.cpp)
target_include_directories(troce_gate_test PRIVATE include modules/transport/common modules/transport/ibrc)
target_link_libraries(troce_gate_test PRIVATE dl)
add_executable(troce_masked EXCLUDE_FROM_ALL ../test/device/pt-to-pt/troce_masked.cu)
target_include_directories(troce_masked PRIVATE include)
target_link_libraries(troce_masked PRIVATE HGGC::hggcrt HGGC::hggc sailshmem_host sailshmem_device Threads::Threads rt dl)
set_target_properties(troce_masked PROPERTIES HG_SEPARABLE_COMPILATION ON LINKER_LANGUAGE HG)
