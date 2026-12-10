cmake_minimum_required(VERSION 3.19)

# Set CMP0177 for path normalization in install() (CMake 3.31+)
if(POLICY CMP0177)
  cmake_policy(SET CMP0177 NEW)
endif()

set(CMAKE_HG_SEPARABLE_COMPILATION ON)

set(NVSHMEM_TEST_TLD ${CMAKE_CURRENT_SOURCE_DIR})

if (DEFINED ENV{NVSHMEM_TEST_INSTALL})
  set(NVSHMEM_TEST_INSTALL_PREFIX $ENV{NVSHMEM_TEST_INSTALL})
else()
  set(NVSHMEM_TEST_INSTALL_PREFIX "${CMAKE_CURRENT_SOURCE_DIR}/test_install")
endif()

get_directory_property(SubBuild PARENT_DIRECTORY)

if(NOT SubBuild)
  set(SDK_PATH $ENV{PPU_SDK})

  # TODO: remove later if PPU_SDK/clang renamed to PPU_SDK/ppu_clang
  set(CMAKE_C_COMPILER cc)
  set(CMAKE_CXX_COMPILER c++)

  list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../cmake_config/cmake-hgcc/cmake/Modules")
  set(CMAKE_HG_ENABLE_CU_EXTENSION ON)

  if(NOT DEFINED CMAKE_HG_ARCHITECTURES OR CMAKE_HG_ARCHITECTURES STREQUAL "")
    set(CMAKE_HG_ARCHITECTURES "all-ppu" CACHE STRING "HG ARCHITECTURES" FORCE)
  else()
    string(REPLACE "," ";" CMAKE_HG_ARCHITECTURES "${CMAKE_HG_ARCHITECTURES}")
    set(CMAKE_HG_ARCHITECTURES "${CMAKE_HG_ARCHITECTURES}" CACHE STRING "HG ARCHITECTURES" FORCE)
  endif()

  project(NVSHMEMTest VERSION 1.0.0
          LANGUAGES HG CXX)

  find_package(HGGCToolkit REQUIRED)
  include(HGGCUtilities)

  list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../cmake_config")
  include(NVSHMEMCxxStandard)

  if (DEFINED ENV{NVSHMEM_PREFIX})
    set(NVSHMEM_PREFIX_DEFAULT $ENV{NVSHMEM_PREFIX})
  else()
    set(NVSHMEM_PREFIX_DEFAULT "/usr/local/nvshmem")
  endif()

  if (DEFINED ENV{NVSHMEM_MPI_SUPPORT})
    set(NVSHMEM_MPI_SUPPORT_DEFAULT $ENV{NVSHMEM_MPI_SUPPORT})
  else()
    set(NVSHMEM_MPI_SUPPORT_DEFAULT ON)
  endif()

  if (DEFINED ENV{MPI_HOME})
    set(MPI_HOME_DEFAULT $ENV{MPI_HOME})
  else()
    set(MPI_HOME_DEFAULT "/usr/local/ompi")
  endif()

  option(NVSHMEM_BUILD_BITCODE_LIBRARY "Build the sailshmem_device bitcode library and tests" $ENV{NVSHMEM_BUILD_BITCODE_LIBRARY})
  set(NVSHMEM_CLANG_DIR $ENV{NVSHMEM_CLANG_DIR} CACHE PATH "path to force cmake to look for clang when compiling the bitcode library.")
  set(NVSHMEM_CLANG_CXX_FLAGS_EXTRA "$ENV{NVSHMEM_CLANG_CXX_FLAGS_EXTRA}" CACHE STRING "Extra C++ flags passed to clang for bitcode/hgbin compilation")
  option(NVSHMEM_DEBUG "Toggles NVSHMEM debug compilation settings" $ENV{NVSHMEM_DEBUG})
  option(NVSHMEM_DEVEL "Toggles NVSHMEM devel compilation settings" $ENV{NVSHMEM_DEVEL})
  option(NVSHMEM_MPI_SUPPORT "Enable compilation of the MPI bootstrap and MPI-specific code" ${NVSHMEM_MPI_SUPPORT_DEFAULT})
  option(NVSHMEM_SHMEM_SUPPORT "Enable Compilation of the SHMEM bootstrap and SHMEM specific code" $ENV{NVSHMEM_SHMEM_SUPPORT})
  option(NVSHMEM_VERBOSE "Enable the ptxas verbose compilation option" $ENV{NVSHMEM_VERBOSE})
  set(MPI_HOME ${MPI_HOME_DEFAULT} CACHE PATH "path to MPI installation")
  set(NVSHMEM_PREFIX ${NVSHMEM_PREFIX_DEFAULT} CACHE PATH "path to NVSHMEM install directory.")
  set(SHMEM_HOME ${MPI_HOME} CACHE PATH "path to SHMEM installation")

  if(NVSHMEM_BUILD_BITCODE_LIBRARY)
    include(${CMAKE_CURRENT_SOURCE_DIR}/../cmake_config/NVSHMEMClangSetup.cmake)
    if(NOT NVSHMEM_LLVM_LINK_AVAILABLE OR NOT NVSHMEM_OPT_AVAILABLE OR NOT NVSHMEM_LLC_AVAILABLE
       OR NOT NVSHMEM_LLD_AVAILABLE OR NOT NVSHMEM_PPU_GEN_FILE_AVAILABLE)
      message(WARNING
              "llvm-link, opt, llc, lld, or ppu-gen-file not found — bitcode hgbin test targets will be skipped")
    endif()
  endif()

  find_package(NVSHMEM REQUIRED HINTS ${NVSHMEM_PREFIX}/lib/cmake/nvshmem)
  add_library(sailshmem_host ALIAS nvshmem::sailshmem_host)
  add_library(sailshmem_device ALIAS nvshmem::sailshmem_device)

  if(NVSHMEM_MPI_SUPPORT)
    find_package(MPI REQUIRED)
  endif()

  if(NVSHMEM_SHMEM_SUPPORT)
    find_library(
      SHMEM_LIB REQUIRED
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
endif()

list(GET CMAKE_HG_ARCHITECTURES 0 NVSHMEM_HGCC_ARCH)
if(NVSHMEM_HGCC_ARCH MATCHES "^all")
  list(GET CMAKE_HG_KNOWN_ARCHITECTURES 0 NVSHMEM_HGCC_ARCH)
endif()
set(TEST_CXX_ARG "c++${CMAKE_CXX_STANDARD}")

set(HGCC_GENCODE "")
foreach(ARCH ${CMAKE_HG_ARCHITECTURES})
  list(APPEND HGCC_GENCODE "-arch=${ARCH}")
endforeach()

if (NOT SubBuild)
  configure_file(${NVSHMEM_TEST_TLD}/../src/include/non_abi/device/pt-to-pt/transfer_device.cuh.in
  ${NVSHMEM_TEST_TLD}/common/include/non_abi/device/pt-to-pt/transfer_device.cuh COPYONLY)
endif()

add_subdirectory(common)

if(NOT DEFINED NVSHMEM_BUILD_BITCODE_CUBIN_TESTS)
  set(NVSHMEM_BUILD_BITCODE_CUBIN_TESTS ON)
endif()

macro(nvshmem_add_test_prefix SOURCE PREFIX LINK_DEVICE)
  get_filename_component(NAME_ ${SOURCE} NAME_WE)
  get_filename_component(DIR_ ${SOURCE} ABSOLUTE)
  string(REPLACE ${NVSHMEM_TEST_TLD} "" DIR ${DIR_})
  string(REPLACE ${SOURCE} "" DIR ${DIR})
  set(NAME "${PREFIX}${NAME_}")
  add_executable(${NAME} ${SOURCE})
  set_target_properties(${NAME} PROPERTIES OUTPUT_NAME "${NAME_}" INSTALL_RPATH "$ORIGIN/../../../../lib" BUILD_WITH_INSTALL_RPATH TRUE)
  if (${LINK_DEVICE})
    target_link_libraries(${NAME} nvshmem_test_helper)
  else()
    target_link_libraries(${NAME} nvshmem_test_helper_no_device)
  endif()

  if (NVSHMEM_USE_NCCL)
    target_include_directories(${NAME} PRIVATE ${NCCL_INCLUDE})
  endif()

  set_target_properties(${NAME} PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    HG_SEPARABLE_COMPILATION ${LINK_DEVICE}
    LINKER_LANGUAGE HG
  )

  target_compile_options(${NAME}
  PRIVATE $<IF:$<CONFIG:Debug>,-O0;-g;,-O3>
  $<$<AND:$<BOOL:${NVSHMEM_VERBOSE}>,$<COMPILE_LANGUAGE:HG>>:--llvm-options --resource-usage>
  $<$<COMPILE_LANGUAGE:HG>:$<IF:$<CONFIG:Debug>,--dopt=0;-g,--dopt=3>>
  $<$<AND:$<COMPILE_LANGUAGE:HG>,$<BOOL:${USE_SIMD}>>:--no-simt>
  $<$<AND:$<COMPILE_LANGUAGE:HG>,$<BOOL:${KEEP}>>:--keep;-lineinfo>
  $<$<COMPILE_LANGUAGE:HG>:-Werror
  all-warnings>
  $<$<COMPILE_LANGUAGE:CXX>:-Werror
  -Wall
  -Wextra
  -Wno-unused-variable
  -Wno-unused-function
  -Wno-unused-parameter
  -Wno-missing-field-initializers>
  )

  install(TARGETS ${NAME} RUNTIME DESTINATION "${NVSHMEM_TEST_INSTALL_PREFIX}/${DIR}")
  if (NVSHMEM_TEST_RELEASE_PREFIX)
    install(TARGETS ${NAME} RUNTIME DESTINATION "${NVSHMEM_TEST_RELEASE_PREFIX}/${DIR}")
  endif()
endmacro()

function(nvshmem_add_hgbin_test_prefix SOURCE PREFIX)
  if(NOT NVSHMEM_BUILD_BITCODE_CUBIN_TESTS)
    return()
  endif()

  if(NOT (NVSHMEM_LLVM_LINK_AVAILABLE AND NVSHMEM_OPT_AVAILABLE AND NVSHMEM_LLC_AVAILABLE
      AND NVSHMEM_LLD_AVAILABLE AND NVSHMEM_PPU_GEN_FILE_AVAILABLE))
    return()
  endif()

  get_filename_component(NAME_ ${SOURCE} NAME_WE)
  get_filename_component(DIR_ ${SOURCE} ABSOLUTE)
  string(REPLACE ${NVSHMEM_TEST_TLD} "" DIR ${DIR_})
  string(REPLACE ${SOURCE} "" DIR ${DIR})
  set(CUBIN_NAME "${NAME_}_bc.hgbin")
  set(INCLUDE_DIRECTORIES "-I${NVSHMEM_TEST_TLD}/common" "-I${NVSHMEM_TEST_TLD}/../src/include/" "-I${NVSHMEM_PREFIX}/include")

  # Add debug flags for Debug and RelWithDebInfo builds
  string(TOUPPER "${CMAKE_BUILD_TYPE}" _CUBIN_BUILD_TYPE_UPPER)
  if(_CUBIN_BUILD_TYPE_UPPER STREQUAL "DEBUG" OR _CUBIN_BUILD_TYPE_UPPER STREQUAL "RELWITHDEBINFO")
    set(CUBIN_DEBUG_FLAGS "-g")
  else()
    set(CUBIN_DEBUG_FLAGS "")
  endif()

  if(NOT PPUDEVICE_BC)
    file(
      GLOB_RECURSE PPUDEVICE_BCS
      "${SDK_PATH}/targets/*/libppudevice.bc"
    )
    if(PPUDEVICE_BCS)
      list(GET PPUDEVICE_BCS 0 _ppudevice_bc)
      set(PPUDEVICE_BC "${_ppudevice_bc}" CACHE INTERNAL "Path to libppudevice.bc")
    else()
      message(FATAL_ERROR "libppudevice.bc could not be found!")
    endif()
  endif()

  if (NOT SubBuild)
    set(BITCODE_LIB_PATH ${NVSHMEM_PREFIX}/lib/libsailshmem_device_${NVSHMEM_HGCC_ARCH}.bc)
    set(CUBIN_EXTRA_DEPENDS nvshmem_test_helper ${BITCODE_LIB_PATH})
  else()
    set(BITCODE_LIB_PATH ${CMAKE_BINARY_DIR}/src/lib/libsailshmem_device_${NVSHMEM_HGCC_ARCH}.bc)
    set(CUBIN_EXTRA_DEPENDS nvshmem_test_helper libsailshmem_device_bitcode)
  endif()

  add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/${CUBIN_NAME}
                COMMAND ${CMAKE_HG_COMPILER} ${NVSHMEM_CLANG_CXX_FLAGS_EXTRA_LIST} ${CUBIN_DEBUG_FLAGS} -std=${TEST_CXX_ARG} -x hg --opt-bc
                        -arch=${NVSHMEM_HGCC_ARCH} ${INCLUDE_DIRECTORIES} -DNVSHMEM_HOSTLIB_ONLY ${DIR_} -o ${NAME_}.bc.unoptimized
                COMMAND llvm::llvm-link --only-needed ${NAME_}.bc.unoptimized ${BITCODE_LIB_PATH} -o ${NAME_}.bc.unoptimized.linked
                COMMAND llvm::opt --passes='internalize,inline,mem2reg' ${NAME_}.bc.unoptimized.linked -ppu-link-bitcode=${PPUDEVICE_BC} -o ${NAME_}.bc
                COMMAND llvm::llc ${CUBIN_OPT_LEVEL} --disable-tail-calls -march=ppu -filetype=obj -fmad=true ${NAME_}.bc -o ${NAME_}_UNLINKED.hgbin
                COMMAND llvm::ppu-gen-file -genfile-kind LinkerScript -o ${NAME_}.ld.lk
                COMMAND llvm::lld  -flavor gnu -allow-inputs-empty --emit-ppu-relocs -o ${CUBIN_NAME} ${NAME_}_UNLINKED.hgbin -T ${NAME_}.ld.lk --build-id=sha1
                COMMAND rm ${NAME_}.bc.unoptimized ${NAME_}.bc.unoptimized.linked ${NAME_}.bc ${NAME_}.ld.lk ${NAME_}_UNLINKED.hgbin
                WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
                DEPENDS ${CUBIN_EXTRA_DEPENDS})

  add_custom_target(${NAME_}_hgbin ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/${CUBIN_NAME})

  install(
    FILES ${CMAKE_CURRENT_BINARY_DIR}/${CUBIN_NAME}
    DESTINATION "${NVSHMEM_TEST_INSTALL_PREFIX}/${DIR}"
    PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE
                GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE
  )

  if (NVSHMEM_TEST_RELEASE_PREFIX)
    install(
            FILES ${CMAKE_CURRENT_BINARY_DIR}/${CUBIN_NAME}
            DESTINATION "${NVSHMEM_TEST_RELEASE_PREFIX}/${DIR}"
            PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE
                        GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
  endif()
endfunction()

macro(nvshmem_add_unit_test_prefix SOURCE PREFIX)
  get_filename_component(NAME_ ${SOURCE} NAME_WE)
  get_filename_component(DIR_ ${SOURCE} ABSOLUTE)
  string(REPLACE ${NVSHMEM_TEST_TLD} "" DIR ${DIR_})
  string(REPLACE ${SOURCE} "" DIR ${DIR})
  set(NAME "${PREFIX}${NAME_}")
  add_executable(${NAME} ${SOURCE})
  set_target_properties(${NAME} PROPERTIES OUTPUT_NAME "${NAME_}" INSTALL_RPATH "$ORIGIN/../../../../lib" BUILD_WITH_INSTALL_RPATH TRUE)
  # unit-test should never run on device
  target_link_libraries(${NAME} nvshmem_unit_test_helper)

  set_target_properties(${NAME} PROPERTIES
  POSITION_INDEPENDENT_CODE ON
  HG_SEPARABLE_COMPILATION ON
  )

  target_compile_options(${NAME}
    PRIVATE $<IF:$<CONFIG:Debug>,-O0;-g;,-O3>
    $<$<AND:$<BOOL:${NVSHMEM_VERBOSE}>,$<COMPILE_LANGUAGE:HG>>:--llvm-options --resource-usage>
    $<$<COMPILE_LANGUAGE:HG>:$<IF:$<CONFIG:Debug>,--dopt=0;-g,--dopt=3>>
    $<$<AND:$<COMPILE_LANGUAGE:HG>,$<BOOL:${USE_SIMD}>>:--no-simt>
    $<$<AND:$<COMPILE_LANGUAGE:HG>,$<BOOL:${KEEP}>>:--keep;-lineinfo>
    $<$<COMPILE_LANGUAGE:HG>:-Werror
    all-warnings>
    $<$<COMPILE_LANGUAGE:CXX>:-Werror
    -Wall
    -Wextra
    -Wno-unused-variable
    -Wno-unused-function
    -Wno-unused-parameter
    -Wno-missing-field-initializers>
  )

  install(TARGETS ${NAME} RUNTIME DESTINATION "${NVSHMEM_TEST_INSTALL_PREFIX}/${DIR}")
  if (NVSHMEM_TEST_RELEASE_PREFIX)
    install(TARGETS ${NAME} RUNTIME DESTINATION "${NVSHMEM_TEST_RELEASE_PREFIX}/${DIR}")
  endif()
endmacro()

option(INSTALL_GTEST OFF)
find_package(GTest)

if(GTest_FOUND)
include(FetchContent)

FetchContent_Declare(
googletest
GIT_REPOSITORY https://github.com/google/googletest.git
GIT_TAG "release-1.12.1"
)

FetchContent_MakeAvailable(googletest)


macro(nvshmem_add_gtest_unit_test_prefix SOURCE PREFIX FILE)
  get_filename_component(NAME_ ${SOURCE} NAME_WE)
  get_filename_component(DIR_ ${SOURCE} ABSOLUTE)
  string(REPLACE ${NVSHMEM_TEST_TLD} "" DIR ${DIR_})
  string(REPLACE ${SOURCE} "" DIR_ ${DIR_})
  string(REPLACE ${SOURCE} "" DIR ${DIR})
  set(NAME "${PREFIX}${NAME_}")
  if("${FILE}" STREQUAL "")
    add_executable(${NAME} ${SOURCE})
  else()
    add_executable(${NAME} ${SOURCE} ${FILE})
  endif()
  target_include_directories(${NAME} PRIVATE ${DIR_})
  target_link_libraries(${NAME} nvshmem_gtest_unit_test_helper)

  set_target_properties(${NAME} PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    HG_SEPARABLE_COMPILATION ON
    LINKER_LANGUAGE HG
  )

  target_compile_options(${NAME} BEFORE
    PRIVATE $<IF:$<CONFIG:Debug>,-O0;-g;,-O3>
    $<$<AND:$<BOOL:${NVSHMEM_VERBOSE}>,$<COMPILE_LANGUAGE:HG>>:--llvm-options --resource-usage>
    $<$<COMPILE_LANGUAGE:HG>:$<IF:$<CONFIG:Debug>,--dopt=0;-g,--dopt=3>>
    $<$<AND:$<COMPILE_LANGUAGE:HG>,$<BOOL:${USE_SIMD}>>:--no-simt>
    $<$<AND:$<COMPILE_LANGUAGE:HG>,$<BOOL:${KEEP}>>:--keep;-lineinfo>
    $<$<COMPILE_LANGUAGE:HG>:-Werror
    all-warnings>
    $<$<COMPILE_LANGUAGE:CXX>:-Werror
    -Wall
    -Wextra
    -Wno-unused-variable
    -Wno-unused-function
    -Wno-unused-parameter
    -fprofile-arcs -ftest-coverage
    -Wno-missing-field-initializers
    >
  )
  target_compile_options(${NAME} PRIVATE $<$<CXX_COMPILER_ID:Clang>:-Wno-vla-cxx-extension>)

  install(TARGETS ${NAME} RUNTIME DESTINATION "${NVSHMEM_TEST_INSTALL_PREFIX}/${DIR}")
endmacro()
endif()

set(FATBIN_DEFS_LIST)
if (NVSHMEM_ENABLE_CFT_HANDLES)
  list(APPEND FATBIN_DEFS_LIST -DCFT_HANDLES_ENABLED)
  if (NVSHMEM_PRIORITIZE_LOGICAL_ENDPOINT)
    list(APPEND FATBIN_DEFS_LIST -DPRIORITIZE_LOGICAL_ENDPOINT)
  endif()
endif()

set(KERNEL_NVSHMEM_EXTRA_INCLUDES)
if(SubBuild AND NVSHMEM_GPUNETIO_SUPPORT)
  if(NOT DEFINED GPUNETIO_INCLUDE)
    message(FATAL_ERROR "GPUNETIO_INCLUDE is not defined when NVSHMEM_GPUNETIO_SUPPORT is ON")
  endif()
  list(APPEND KERNEL_NVSHMEM_EXTRA_INCLUDES "-I${GPUNETIO_INCLUDE}")
endif()

if(NOT SubBuild)
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/host/init/kernel_nvshmem.fatbin
                   COMMAND ${CMAKE_HG_COMPILER}
                   -I${NVSHMEM_PREFIX}/include -I${SDK_PATH}/include ${KERNEL_NVSHMEM_EXTRA_INCLUDES} ${HGCC_GENCODE} ${FATBIN_DEFS_LIST}
                   ${CMAKE_CURRENT_SOURCE_DIR}/host/init/kernel_nvshmem.cu
                   -c --fatbin -Xcompiler -fPIC -rdc=true --std=${TEST_CXX_ARG} -o ${CMAKE_CURRENT_BINARY_DIR}/host/init/tmp.fatbin
                   COMMAND ${CMAKE_HG_COMPILER} ${HGCC_GENCODE} ${CMAKE_CURRENT_BINARY_DIR}/host/init/tmp.fatbin -c --fatbin -dlink -o ${CMAKE_CURRENT_BINARY_DIR}/host/init/kernel_nvshmem.fatbin -L${NVSHMEM_LIB_DIR} -lsailshmem_device
                   MAIN_DEPENDENCY ${CMAKE_CURRENT_SOURCE_DIR}/host/init/kernel_nvshmem.cu
                   DEPENDS nvshmem_test_helper
                   COMMAND_EXPAND_LISTS)
else()
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/host/init/kernel_nvshmem.fatbin
                   COMMAND ${CMAKE_HG_COMPILER}
                   -I${CMAKE_SOURCE_DIR}/src/include -I${SDK_PATH}/include ${KERNEL_NVSHMEM_EXTRA_INCLUDES} ${HGCC_GENCODE} ${FATBIN_DEFS_LIST}
                   ${CMAKE_CURRENT_SOURCE_DIR}/host/init/kernel_nvshmem.cu
                   -c --fatbin -Xcompiler -fPIC -rdc=true --std=${TEST_CXX_ARG} -o ${CMAKE_CURRENT_BINARY_DIR}/host/init/tmp.fatbin
                   COMMAND ${CMAKE_HG_COMPILER} ${HGCC_GENCODE} ${CMAKE_CURRENT_BINARY_DIR}/host/init/tmp.fatbin -c --fatbin -dlink -o ${CMAKE_CURRENT_BINARY_DIR}/host/init/kernel_nvshmem.fatbin -L${CMAKE_BINARY_DIR}/src/lib -lsailshmem_device
                   MAIN_DEPENDENCY ${CMAKE_CURRENT_SOURCE_DIR}/host/init/kernel_nvshmem.cu
                   DEPENDS nvshmem_test_helper
                   COMMAND_EXPAND_LISTS)
endif()
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/host/init/kernel_nvshmem.fatbin
        DESTINATION "${NVSHMEM_TEST_INSTALL_PREFIX}/host/init")
if (NVSHMEM_TEST_RELEASE_PREFIX)
  install(FILES ${CMAKE_CURRENT_BINARY_DIR}/host/init/kernel_nvshmem.fatbin DESTINATION "${NVSHMEM_TEST_RELEASE_PREFIX}/host/init")
endif()
add_custom_target(kernel_nvshmem_dummy ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/host/init/kernel_nvshmem.fatbin)

# Non-RDC fatbin: compiled without -rdc=true, with all device functions inlined.
# Single-stage compilation — no device-link step needed.
# Non-RDC fatbin generation disabled temporarily until bitcode library is built
# TODO: Enable this when NVSHMEM_BUILD_BITCODE_LIBRARY=ON
if(FALSE)
if(NOT SubBuild)
  set(KERNEL_NVSHMEM_NO_RDC_INCLUDE_DIR "${NVSHMEM_PREFIX}/include")
else()
  set(KERNEL_NVSHMEM_NO_RDC_INCLUDE_DIR "${CMAKE_SOURCE_DIR}/src/include")
endif()
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/host/init/kernel_nvshmem_no_rdc.fatbin
                   COMMAND ${CMAKE_HG_COMPILER}
                   -I${KERNEL_NVSHMEM_NO_RDC_INCLUDE_DIR} -I${SDK_PATH}/include ${KERNEL_NVSHMEM_EXTRA_INCLUDES} ${HGCC_GENCODE}
                   -DNVSHMEM_ENABLE_ALL_DEVICE_INLINING
                   ${CMAKE_CURRENT_SOURCE_DIR}/host/init/kernel_nvshmem_no_rdc.cu
                   -c --fatbin -Xcompiler -fPIC -rdc=false --std=${TEST_CXX_ARG}
                   -o ${CMAKE_CURRENT_BINARY_DIR}/host/init/kernel_nvshmem_no_rdc.fatbin
                   MAIN_DEPENDENCY ${CMAKE_CURRENT_SOURCE_DIR}/host/init/kernel_nvshmem_no_rdc.cu
                   COMMAND_EXPAND_LISTS)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/host/init/kernel_nvshmem_no_rdc.fatbin
        DESTINATION "${NVSHMEM_TEST_INSTALL_PREFIX}/host/init")
if (NVSHMEM_TEST_RELEASE_PREFIX)
  install(FILES ${CMAKE_CURRENT_BINARY_DIR}/host/init/kernel_nvshmem_no_rdc.fatbin DESTINATION "${NVSHMEM_TEST_RELEASE_PREFIX}/host/init")
endif()
add_custom_target(kernel_nvshmem_no_rdc_dummy ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/host/init/kernel_nvshmem_no_rdc.fatbin)
endif()

add_subdirectory(apps)
add_subdirectory(device)
add_subdirectory(host)
