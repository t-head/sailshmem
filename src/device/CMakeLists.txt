# Allow users to set the HGGC toolkit through the env.
cmake_minimum_required(VERSION 3.19)

include(CMakePackageConfigHelpers)

set(CMAKE_INSTALL_PREFIX "${CMAKE_CURRENT_BINARY_DIR}/../.." CACHE PATH "..." FORCE)

# TODO: remove later if PPU_SDK/clang renamed to PPU_SDK/ppu_clang
set(CMAKE_C_COMPILER cc)
set(CMAKE_CXX_COMPILER c++)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../../cmake_config/cmake-hgcc/cmake/Modules")
set(CMAKE_HG_ENABLE_CU_EXTENSION ON)

if (NVSHMEM_DEBUG)
	message(STATUS "Setting build type to Debug as requested by the environment.")
  set(CMAKE_BUILD_TYPE "debug" CACHE STRING "Choose the type of build." FORCE)
endif()

if(NOT DEFINED CMAKE_HG_ARCHITECTURES OR CMAKE_HG_ARCHITECTURES STREQUAL "")
  set(CMAKE_HG_ARCHITECTURES "all-ppu" CACHE STRING "HG ARCHITECTURES" FORCE)
else()
  string(REPLACE "," ";" CMAKE_HG_ARCHITECTURES "${CMAKE_HG_ARCHITECTURES}")
  set(CMAKE_HG_ARCHITECTURES "${CMAKE_HG_ARCHITECTURES}" CACHE STRING "HG ARCHITECTURES" FORCE)
endif()

project(
  NVSHMEM_DEVICE
  LANGUAGES HG CXX
  VERSION ${PROJECT_VERSION}
)

find_package(HGGCToolkit REQUIRED)
include(HGGCUtilities)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../../cmake_config")
include(NVSHMEMCxxStandard)

message(STATUS "NVSHMEM_PREFIX: ${NVSHMEM_PREFIX}")
message(STATUS "NVSHMEM_DEBUG: ${NVSHMEM_DEBUG}")

install(
  EXPORT NVSHMEMDeviceTargets
  NAMESPACE nvshmem::
  DESTINATION lib/cmake/nvshmem/
)

add_library(
  sailshmem_device STATIC
)

install(
	TARGETS sailshmem_device
  EXPORT NVSHMEMDeviceTargets
  LIBRARY DESTINATION lib
  ARCHIVE DESTINATION lib
  RUNTIME DESTINATION bin
  INCLUDES
  DESTINATION include
  PUBLIC_HEADER DESTINATION include
)

if (NVSHMEM_ENABLE_CFT_HANDLES)
    target_compile_definitions(sailshmem_device PRIVATE CFT_HANDLES_ENABLED)
    if (NVSHMEM_PRIORITIZE_LOGICAL_ENDPOINT)
        target_compile_definitions(sailshmem_device PRIVATE PRIORITIZE_LOGICAL_ENDPOINT)
    endif()
endif()

set_target_properties(sailshmem_device
                      PROPERTIES POSITION_INDEPENDENT_CODE ON
                      HG_SEPARABLE_COMPILATION ON
                      LINKER_LANGUAGE HG
                      LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/../lib"
                      ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/../lib"
		      VERSION ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}.${PROJECT_VERSION_PATCH}
		      SOVERSION ${PROJECT_VERSION_MAJOR}
)

macro(nvshmem_library_set_base_config LIBNAME)
  target_compile_features(${LIBNAME} PUBLIC cxx_std_17)

  target_compile_definitions(${LIBNAME}
    PRIVATE $<$<CONFIG:Debug>:_NVSHMEM_DEBUG;NVSHMEM_IBGDA_DEBUG>
    $<IF:$<STREQUAL:"${CMAKE_HOST_SYSTEM_PROCESSOR}","x86_64">,NVSHMEM_X86_64,>
    $<IF:$<STREQUAL:"${CMAKE_HOST_SYSTEM_PROCESSOR}","ppc64le">,__STDC_LIMIT_MACROS;__STDC_CONSTANT_MACROS;NVSHMEM_PPC64LE,>
    $<IF:$<STREQUAL:"${CMAKE_HOST_SYSTEM_PROCESSOR}","aarch64">,NVSHMEM_AARCH64,>
    PUBLIC $<$<COMPILE_LANGUAGE:HG>:__STDC_LIMIT_MACROS;__STDC_CONSTANT_MACROS>
  )

  target_compile_options(${LIBNAME}
    INTERFACE $<$<AND:$<COMPILE_LANGUAGE:HG>,$<BOOL:${NVSHMEM_VERBOSE}>>:--llvm-options --resource-usage>
    PRIVATE $<IF:$<CONFIG:Debug>,-O0;-g;,-O3>
    $<$<AND:$<BOOL:${NVSHMEM_VERBOSE}>,$<COMPILE_LANGUAGE:HG>>:--llvm-options --resource-usage>
    $<$<COMPILE_LANGUAGE:HG>:$<IF:$<CONFIG:Debug>,--dopt=0;-g,--dopt=3>>
    $<IF:$<STREQUAL:${CMAKE_HOST_SYSTEM_PROCESSOR},"x86_64">,-msse,>
    $<$<AND:$<COMPILE_LANGUAGE:HG>,$<BOOL:${USE_SIMD}>>:--no-simt>
    $<$<AND:$<COMPILE_LANGUAGE:HG>,$<BOOL:${KEEP}>>:--keep;-lineinfo>
    $<$<COMPILE_LANGUAGE:HG>:-Wno-unused-but-set-variable;-Wno-unused-variable>
  )

  if(NVSHMEM_DEVEL)
    target_compile_options(
      ${LIBNAME}
      PRIVATE $<$<COMPILE_LANGUAGE:HG>:-Werror
              all-warnings>
              $<$<COMPILE_LANGUAGE:CXX>:-Werror
              -Wall
              -Wextra
              -Wno-unused-function
              -Wno-unused-parameter
              -Wno-missing-field-initializers>
    )
  endif()
endmacro()

set(NVSHMEM_DEVICE_SOURCES
    init/init_device.cu
    launch/collective_launch.cpp
)

target_include_directories(
  sailshmem_device
  PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../include
  INTERFACE $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/../include>
            $<INSTALL_INTERFACE:include>
)

if(NVSHMEM_ENABLE_ALL_DEVICE_INLINING OR NVSHMEM_BUILD_P2P_ONLY)
  configure_file(../include/non_abi/device/pt-to-pt/transfer_device.cuh.in ${CMAKE_CURRENT_SOURCE_DIR}/../include/non_abi/device/pt-to-pt/transfer_device.cuh COPYONLY)
else()
  set(NVSHMEM_DEVICE_SOURCES
      ${NVSHMEM_DEVICE_SOURCES}
      comm/transfer_device.cu
  )
  configure_file(../include/non_abi/device/pt-to-pt/transfer_device.cuh.in ${CMAKE_CURRENT_SOURCE_DIR}/comm/transfer_device.cu COPYONLY)
endif()

target_link_libraries(sailshmem_device PRIVATE HGGC::hggcrt)

if(NVSHMEM_GPUNETIO_SUPPORT)
  target_include_directories(sailshmem_device PRIVATE ${GPUNETIO_INCLUDE})
endif()

if(NVSHMEM_USE_NCCL)
  target_include_directories(sailshmem_device PRIVATE ${NCCL_INCLUDE})
endif()

nvshmem_library_set_base_config(sailshmem_device)

set_source_files_properties(${NVSHMEM_DEVICE_SOURCES} PROPERTIES COMPILE_OPTIONS $<$<COMPILE_LANGUAGE:HG>:--maxrregcount=32>)
target_sources(sailshmem_device PRIVATE ${NVSHMEM_DEVICE_SOURCES} ${NVSHMEM_DEVICE_SOURCES_NOMAXREGCOUNT})