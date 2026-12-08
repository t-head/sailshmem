# Copyright (c) 2026, NVIDIA CORPORATION & AFFILIATES. All rights reserved.
# SPDX-FileCopyrightText: Modifications Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0

# Common Clang/bitcode toolchain setup for NVSHMEM.
#
# Preconditions:
#   - NVSHMEM_CLANG_DIR, NVSHMEM_CLANG_CXX_FLAGS_EXTRA may be set by the caller
#
# After inclusion the following variables are available:
#   NVSHMEM_CLANG_EXECUTABLE        – path to the clang binary
#   NVSHMEM_CLANG_CXX_FLAGS_EXTRA_LIST – list of extra flags for bitcode builds

include_guard(GLOBAL)

# --- Clang executable ----------------------------------------------------------

foreach(_tool opt llc lld llvm-link ppu-gen-file)
  string(TOUPPER "${_tool}" _TOOL_UC)
  string(REPLACE "-" "_" _TOOL_UC "${_TOOL_UC}")
  find_program(NVSHMEM_${_TOOL_UC}_EXECUTABLE ${_tool}
               HINTS "${LLVM_TOOLS_BINARY_DIR}"
               DOC "Path to ${_tool} used for bitcode/hgbin builds")
  set(_NVSHMEM_${_TOOL_UC}_CANDIDATE "")
  if(NVSHMEM_${_TOOL_UC}_EXECUTABLE)
    set(_NVSHMEM_${_TOOL_UC}_CANDIDATE "${NVSHMEM_${_TOOL_UC}_EXECUTABLE}")
  elseif(TARGET llvm::${_tool} AND NOT "${_tool}" STREQUAL "llvm-link")
    get_target_property(_NVSHMEM_${_TOOL_UC}_CANDIDATE
                        llvm::${_tool} IMPORTED_LOCATION)
  endif()
  set(NVSHMEM_${_TOOL_UC}_AVAILABLE FALSE)
  if(_NVSHMEM_${_TOOL_UC}_CANDIDATE AND EXISTS "${_NVSHMEM_${_TOOL_UC}_CANDIDATE}")
    if(NOT TARGET llvm::${_tool})
      add_executable(llvm::${_tool} IMPORTED GLOBAL)
    endif()
    set_target_properties(llvm::${_tool} PROPERTIES
      IMPORTED_LOCATION "${_NVSHMEM_${_TOOL_UC}_CANDIDATE}")
    set(NVSHMEM_${_TOOL_UC}_AVAILABLE TRUE)
  endif()
endforeach()

# --- Extra CXX flags (string -> list) ------------------------------------------
if(NOT DEFINED NVSHMEM_CLANG_CXX_FLAGS_EXTRA_LIST)
  if(NVSHMEM_CLANG_CXX_FLAGS_EXTRA)
    separate_arguments(NVSHMEM_CLANG_CXX_FLAGS_EXTRA_LIST NATIVE_COMMAND
                       "${NVSHMEM_CLANG_CXX_FLAGS_EXTRA}")
  else()
    set(NVSHMEM_CLANG_CXX_FLAGS_EXTRA_LIST "")
  endif()
endif()
