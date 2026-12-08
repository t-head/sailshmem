cmake_minimum_required(VERSION 3.19)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED On)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake_config/cmake-hgcc/cmake/Modules")
set(CMAKE_HG_ENABLE_CU_EXTENSION ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake_config")

include(NVSHMEMCxxStandard)

set(SDK_PATH $ENV{PPU_SDK})
set(CMAKE_C_COMPILER cc)
set(CMAKE_CXX_COMPILER c++)

# Set up PPU architectures
if(NOT DEFINED CMAKE_HG_ARCHITECTURES OR CMAKE_HG_ARCHITECTURES STREQUAL "")
  if(DEFINED ENV{PPU_ARCHS} AND NOT "$ENV{PPU_ARCHS}" STREQUAL "")
    set(CMAKE_HG_ARCHITECTURES "$ENV{PPU_ARCHS}" CACHE STRING "HG ARCHITECTURES" FORCE)
    set(PPU_ARCHS "$ENV{PPU_ARCHS}" CACHE STRING "PPU ARCHITECTURES" FORCE)
  else()
    set(CMAKE_HG_ARCHITECTURES "all-ppu" CACHE STRING "HG ARCHITECTURES" FORCE)
    set(PPU_ARCHS "all-ppu" CACHE STRING "PPU ARCHITECTURES" FORCE)
  endif()
endif()

project(
  sailSHMEM
  LANGUAGES HG CXX C
  VERSION 2.3.0.0
)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(NVSHMEMVersioning)
include(NVSHMEMEnv)
include(CMakePackageConfigHelpers)
include(CheckSourceCompiles)
include(ExternalProject)

enable_testing()

if (NVSHMEM_DEBUG)
	message(STATUS "Setting build type to Debug as requested by the environment.")
  set(CMAKE_BUILD_TYPE "debug" CACHE STRING "Choose the type of build." FORCE)
endif()

set(default_build_type "release")

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  message(STATUS "Setting build type to '${default_build_type}' as none was specified.")
  set(CMAKE_BUILD_TYPE "${default_build_type}" CACHE STRING "Choose the type of build." FORCE)
endif()

# Set the possible values of build type
set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS "debug" "release"
             "MinSizeRel" "RelWithDebInfo")

# Enable code coverage if requested
if(SAILSHMEM_CODE_COVERAGE)
  add_compile_options(--coverage)
  add_link_options(--coverage)
endif()

if(NOT (CMAKE_C_COMPILER_ID STREQUAL "GNU" OR CMAKE_C_COMPILER_ID STREQUAL "Clang") OR
   NOT (CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_ID STREQUAL "Clang"))
  message(FATAL_ERROR "sailSHMEM only supports compilation with GNU (gcc) or Clang compilers.")
endif()

if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
  set_property(CACHE CMAKE_INSTALL_PREFIX PROPERTY VALUE "${NVSHMEM_PREFIX}")
endif()

message(STATUS "CMAKE_HG_ARCHITECTURES: ${CMAKE_HG_ARCHITECTURES}")

## Find Packages Start

find_package(HGGCToolkit REQUIRED)
include(HGGCUtilities)

if(NVSHMEM_UCX_SUPPORT)
  find_package(UCX PATHS ${UCX_HOME} REQUIRED)
endif()

if(NVSHMEM_BUILD_BITCODE_LIBRARY)
  include(NVSHMEMClangSetup)
endif()

if(NVSHMEM_MPI_SUPPORT)
  find_package(MPI REQUIRED)
endif()

# Find the internal pccl.h file first.
if(NVSHMEM_USE_NCCL)
  if (USE_SDK)
    find_path(NCCL_INCLUDE pccl.h PATH ${SDK_PATH}/include NO_DEFAULT_PATH REQUIRED)
  else()
    find_path(NCCL_INCLUDE pccl.h PATH ${PPU_SOURCE_HOME}/pccl/build/include NO_DEFAULT_PATH REQUIRED)
  endif()
endif()

if(NVSHMEM_USE_GDRCOPY)
  find_path(
    GDRCOPY_INCLUDE gdrapi.h
    PATHS /usr/local/gdrcopy /usr/local/gdrdrv ${CMAKE_SOURCE_DIR}
    HINTS ${CMAKE_SOURCE_DIR} /usr/local/gdrcopy /usr/local/gdrdrv ${GDRCOPY_HOME}
    PATH_SUFFIXES include_gdrcopy include
  )
endif()

if(NVSHMEM_SHMEM_SUPPORT)
  find_library(
    SHMEM_LIB
    NAMES oshmem
    HINTS ${SHMEM_HOME}
    PATH_SUFFIXES lib lib64)
  find_path(SHMEM_INCLUDE NAME shmem.h HINTS ${SHMEM_HOME}
            PATH_SUFFIXES include
  )
  add_library(shmem IMPORTED INTERFACE)
  target_link_libraries(shmem INTERFACE ${SHMEM_LIB})
  target_include_directories(shmem INTERFACE ${SHMEM_INCLUDE})
  if(NVSHMEM_MPI_SUPPORT)
    separate_arguments(SHMEM_C_LINK_FLAGS NATIVE_COMMAND "${MPI_C_LINK_FLAGS}")
    target_link_options(shmem INTERFACE ${SHMEM_C_LINK_FLAGS})
    target_compile_definitions(shmem INTERFACE ${MPI_C_COMPILE_DEFINITIONS})
    target_compile_options(shmem INTERFACE ${MPI_C_COMPILE_OPTIONS})
  endif()
endif()

if(NVSHMEM_GPUNETIO_SUPPORT)
  add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/externals/gpunetio)
  if(NOT DOCA_HOME)
    set(DOCA_HOME ${CMAKE_CURRENT_SOURCE_DIR}/externals/gpunetio)
  endif()
  # Headers are at include/gpunetio/*.h, so -I include/ allows "gpunetio/..." includes.
  set(GPUNETIO_INCLUDE ${DOCA_HOME}/include)
endif()

## Find Packages End

# set these flags to add a RUNPATH entry to the libraries that points at the lib dir in a portable way.
set(CMAKE_SKIP_BUILD_RPATH  FALSE)
set(CMAKE_BUILD_WITH_INSTALL_RPATH TRUE)
set(CMAKE_INSTALL_RPATH "$\{ORIGIN\}")
set(CMAKE_EXE_LINKER_FLAGS "-Wl,--enable-new-dtags")

cmake_policy(SET CMP0105 NEW)

# Set CMP0177 for path normalization in install() (CMake 3.31+)
if(POLICY CMP0177)
  cmake_policy(SET CMP0177 NEW)
endif()

configure_file(License.txt License.txt COPYONLY)

set(INCLUDE_INSTALL_DIR include/)
set(LIB_INSTALL_DIR lib/)
set(BIN_INSTALL_DIR bin/)

configure_package_config_file(
  ${CMAKE_SOURCE_DIR}/cmake_config/NVSHMEMConfig.cmake.in ${CMAKE_CURRENT_BINARY_DIR}/NVSHMEMConfig.cmake
  INSTALL_DESTINATION ${LIB_INSTALL_DIR}/cmake/nvshmem
  PATH_VARS INCLUDE_INSTALL_DIR LIB_INSTALL_DIR BIN_INSTALL_DIR)

write_basic_package_version_file(
  NVSHMEMVersion.cmake
  VERSION ${NVSHMEM_BASE_VERSION}
  COMPATIBILITY AnyNewerVersion)

add_subdirectory(src)

find_package(Python3 REQUIRED COMPONENTS Interpreter)
# If Python3 version is lower than 3.9, we can't build nvshmem4py
# Avoid breaking other stuff by turning off the python lib if this is the case
if(Python3_VERSION VERSION_LESS "3.9")
    message("Disabling Python library build due to insufficient version")
    set(NVSHMEM_BUILD_PYTHON_LIB OFF)
endif()

# TODO
# if (NVSHMEM_BUILD_LIBS_WHEEL)
#   add_subdirectory(python_libs_wheel)
# endif()
