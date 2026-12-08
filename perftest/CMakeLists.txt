cmake_minimum_required(VERSION 3.19)

# Set CMP0177 for path normalization in install() (CMake 3.31+)
if(POLICY CMP0177)
  cmake_policy(SET CMP0177 NEW)
endif()

set(CMAKE_HG_SEPARABLE_COMPILATION ON)

set(NVSHMEM_PERFTEST_TLD ${CMAKE_CURRENT_SOURCE_DIR})

if (DEFINED ENV{NVSHMEM_PERFTEST_INSTALL})
  set(NVSHMEM_PERFTEST_INSTALL_PREFIX $ENV{NVSHMEM_PERFTEST_INSTALL})
else()
  set(NVSHMEM_PERFTEST_INSTALL_PREFIX "${CMAKE_CURRENT_SOURCE_DIR}/perftest_install")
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
    if(DEFINED ENV{PPU_ARCHS} AND NOT "$ENV{PPU_ARCHS}" STREQUAL "")
      set(CMAKE_HG_ARCHITECTURES "$ENV{PPU_ARCHS}" CACHE STRING "HG ARCHITECTURES" FORCE)
    else()
      set(CMAKE_HG_ARCHITECTURES "all-ppu" CACHE STRING "HG ARCHITECTURES" FORCE)
    endif()
  endif()

  include(NVSHMEMCxxStandard)
  
  project(NVSHMEMPerftest VERSION 1.0.0
          LANGUAGES HG CXX)

  find_package(HGGCToolkit REQUIRED)
  include(HGGCUtilities)

  list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../cmake_config")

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
  set(NVSHMEM_CLANG_DIR $ENV{NVSHMEM_CLANG_DIR} CACHE PATH "path to force cmake to look for hgcc when compiling the bitcode library.")
  set(NVSHMEM_CLANG_CXX_FLAGS_EXTRA "$ENV{NVSHMEM_CLANG_CXX_FLAGS_EXTRA}" CACHE STRING "Extra C++ flags passed to hgcc for bitcode/hgbin compilation")
  option(NVSHMEM_DEBUG "Toggles NVSHMEM debug compilation settings" $ENV{NVSHMEM_DEBUG})
  option(NVSHMEM_DEVEL "Toggles NVSHMEM devel compilation settings" $ENV{NVSHMEM_DEVEL})
  option(NVSHMEM_MPI_SUPPORT "Enable compilation of the MPI bootstrap and MPI-specific code" ${NVSHMEM_MPI_SUPPORT_DEFAULT})
  option(NVSHMEM_SHMEM_SUPPORT "Enable Compilation of the SHMEM bootstrap and SHMEM specific code" $ENV{NVSHMEM_SHMEM_SUPPORT})
  option(NVSHMEM_VERBOSE "Enable the verbose compilation option" $ENV{NVSHMEM_VERBOSE})
  set(MPI_HOME ${MPI_HOME_DEFAULT} CACHE PATH "path to MPI installation")
  set(NVSHMEM_PREFIX ${NVSHMEM_PREFIX_DEFAULT} CACHE PATH "path to NVSHMEM install directory.")
  set(SHMEM_HOME ${MPI_HOME} CACHE PATH "path to SHMEM installation")

  if(NVSHMEM_BUILD_BITCODE_LIBRARY)
    include(${CMAKE_CURRENT_SOURCE_DIR}/../cmake_config/NVSHMEMClangSetup.cmake)
    if(NOT NVSHMEM_LLVM_LINK_AVAILABLE OR NOT NVSHMEM_OPT_AVAILABLE OR NOT NVSHMEM_LLC_AVAILABLE
       OR NOT NVSHMEM_LLD_AVAILABLE OR NOT NVSHMEM_PPU_GEN_FILE_AVAILABLE)
      message(WARNING
              "llvm-link, opt, llc, lld, or ppu-gen-file not found — bitcode hgbin perftest targets will be skipped")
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
endif()

set(PERFTEST_CXX_STANDARD 11)

add_subdirectory(common)

list(GET CMAKE_HG_ARCHITECTURES 0 NVSHMEM_HGCC_ARCH)
set(BITCODE_CXX_STD "c++${CMAKE_CXX_STANDARD}")
set(CUBIN_CXX_STD "c++${CMAKE_CXX_STANDARD}")

if(NOT DEFINED NVSHMEM_BUILD_BITCODE_CUBIN_TESTS)
  set(NVSHMEM_BUILD_BITCODE_CUBIN_TESTS ON)
endif()

if (NOT SubBuild)
  configure_file(${NVSHMEM_PERFTEST_TLD}/../src/include/non_abi/device/pt-to-pt/transfer_device.cuh.in
  ${NVSHMEM_PERFTEST_TLD}/common/include/non_abi/device/pt-to-pt/transfer_device.cuh COPYONLY)
endif()

macro(nvshmem_add_perftest_prefix SOURCE PREFIX)
  get_filename_component(NAME_ ${SOURCE} NAME_WE)
  get_filename_component(DIR_ ${SOURCE} ABSOLUTE)
  string(REPLACE ${NVSHMEM_PERFTEST_TLD} "" DIR ${DIR_})
  string(REPLACE ${SOURCE} "" DIR ${DIR})
  set(NAME "${PREFIX}${NAME_}")
  add_executable(${NAME} ${SOURCE})
  set_target_properties(${NAME} PROPERTIES OUTPUT_NAME "${NAME_}" INSTALL_RPATH "$ORIGIN/../../../../lib" BUILD_WITH_INSTALL_RPATH TRUE)
  set_target_properties(${NAME} PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    HG_SEPARABLE_COMPILATION ON
    LINKER_LANGUAGE HG
    CXX_STANDARD_REQUIRED ON
    HG_STANDARD_REQUIRED ON
    CXX_STANDARD "${PERFTEST_CXX_STANDARD}"
    HG_STANDARD "${PERFTEST_CXX_STANDARD}"
  )

  target_compile_options(${NAME}
    PRIVATE $<IF:$<CONFIG:Debug>,-O0;-g;,-O3>
    $<$<AND:$<BOOL:${NVSHMEM_VERBOSE}>,$<COMPILE_LANGUAGE:HG>>:--llvm-options --resource-usage>
    $<$<COMPILE_LANGUAGE:HG>:$<IF:$<CONFIG:Debug>,--dopt=0;-g,--dopt=3>>
    $<$<AND:$<COMPILE_LANGUAGE:HG>,$<BOOL:${USE_SIMD}>>:--no-simt>
    $<$<AND:$<COMPILE_LANGUAGE:HG>,$<BOOL:${KEEP}>>:--keep;-lineinfo>
    -Wall -Wvla
    -Wno-unused-but-set-variable
    -Wno-unused-variable
    -Wno-unused-function
    -Wno-sign-compare
    -Wno-deprecated-declarations
  )

  set_target_properties(${NAME} PROPERTIES OUTPUT_NAME "${NAME_}")
  target_link_libraries(${NAME} nvshmem_perftest_helper)
  install(TARGETS ${NAME} RUNTIME DESTINATION "${NVSHMEM_PERFTEST_INSTALL_PREFIX}/${DIR}")
  if (NVSHMEM_PERFTEST_RELEASE_PREFIX)
    install(TARGETS ${NAME} RUNTIME DESTINATION "${NVSHMEM_PERFTEST_RELEASE_PREFIX}/${DIR}")
  endif()

endmacro()

function(nvshmem_add_hgbin_perftest_prefix SOURCE PREFIX)
  if(NOT NVSHMEM_BUILD_BITCODE_CUBIN_TESTS)
    return()
  endif()

  if(NOT (NVSHMEM_LLVM_LINK_AVAILABLE AND NVSHMEM_OPT_AVAILABLE AND NVSHMEM_LLC_AVAILABLE
      AND NVSHMEM_LLD_AVAILABLE AND NVSHMEM_PPU_GEN_FILE_AVAILABLE))
    return()
  endif()

  get_filename_component(NAME_ ${SOURCE} NAME_WE)
  get_filename_component(DIR_ ${SOURCE} ABSOLUTE)
  string(REPLACE ${NVSHMEM_PERFTEST_TLD} "" DIR ${DIR_})
  string(REPLACE ${SOURCE} "" DIR ${DIR})
  set(CUBIN_UNLINKED_NAME "${NAME_}_UNLINKED.hgbin")
  set(CUBIN_NAME "${NAME_}_bc.hgbin")
  set(INCLUDE_DIRECTORIES "-I${NVSHMEM_PERFTEST_TLD}/common" "-I${NVSHMEM_PERFTEST_TLD}/../src/include/" "-I${NVSHMEM_PREFIX}/include")

  # Set hgbin build flags based on build type
  string(TOUPPER "${CMAKE_BUILD_TYPE}" _CUBIN_BUILD_TYPE_UPPER)
  if(_CUBIN_BUILD_TYPE_UPPER STREQUAL "DEBUG")
    set(CUBIN_OPT_LEVEL "-O0")
  else()
    set(CUBIN_OPT_LEVEL "-O3")
  endif()
  if(_CUBIN_BUILD_TYPE_UPPER STREQUAL "DEBUG" OR _CUBIN_BUILD_TYPE_UPPER STREQUAL "RELWITHDEBINFO")
    set(CUBIN_DEBUG_FLAGS "-g")
  else()
    set(CUBIN_DEBUG_FLAGS "")
  endif()

  set(CUBIN_CLEANUP rm ${NAME_}.bc.unoptimized ${NAME_}.bc.unoptimized.linked ${NAME_}.bc ${NAME_}.ld.lk ${CUBIN_UNLINKED_NAME})
  #set(CUBIN_CLEANUP ${CMAKE_COMMAND} -E true)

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
    set(CUBIN_EXTRA_DEPENDS nvshmem_perftest_helper ${BITCODE_LIB_PATH})
  else()
    set(BITCODE_LIB_PATH ${CMAKE_BINARY_DIR}/src/lib/libsailshmem_device_${NVSHMEM_HGCC_ARCH}.bc)
    set(CUBIN_EXTRA_DEPENDS nvshmem_perftest_helper libsailshmem_device_bitcode)
  endif()

  add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/${CUBIN_NAME}
                  COMMAND ${CMAKE_HG_COMPILER} ${NVSHMEM_CLANG_CXX_FLAGS_EXTRA_LIST} ${CUBIN_DEBUG_FLAGS} ${CUBIN_OPT_LEVEL} -std=${BITCODE_CXX_STD} -x hg --opt-bc
                          -arch=${NVSHMEM_HGCC_ARCH} ${INCLUDE_DIRECTORIES} -DNVSHMEM_HOSTLIB_ONLY ${DIR_} -o ${NAME_}.bc.unoptimized
                  COMMAND llvm::llvm-link --only-needed ${NAME_}.bc.unoptimized ${BITCODE_LIB_PATH} -o ${NAME_}.bc.unoptimized.linked
                  COMMAND llvm::opt ${CUBIN_OPT_LEVEL} ${NAME_}.bc.unoptimized.linked -ppu-link-bitcode=${PPUDEVICE_BC} -o ${NAME_}.bc
                  COMMAND llvm::llc ${CUBIN_OPT_LEVEL} --disable-tail-calls -march=ppu -filetype=obj -fmad=true ${NAME_}.bc -o ${CUBIN_UNLINKED_NAME}
                  COMMAND llvm::ppu-gen-file -genfile-kind LinkerScript -o ${NAME_}.ld.lk
                  COMMAND llvm::lld  -flavor gnu -allow-inputs-empty --emit-ppu-relocs -o ${CUBIN_NAME} ${CUBIN_UNLINKED_NAME} -T ${NAME_}.ld.lk --build-id=sha1
                  COMMAND ${CUBIN_CLEANUP}
                  WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
                  DEPENDS ${CUBIN_EXTRA_DEPENDS})

  add_custom_target(${NAME_}_hgbin ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/${CUBIN_NAME})

  install(
    FILES ${CMAKE_CURRENT_BINARY_DIR}/${CUBIN_NAME}
    DESTINATION "${NVSHMEM_PERFTEST_INSTALL_PREFIX}/${DIR}"
    PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE
                GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE
  )
  if (NVSHMEM_PERFTEST_RELEASE_PREFIX)
    install(
            FILES ${CMAKE_CURRENT_BINARY_DIR}/${CUBIN_NAME}
            DESTINATION "${NVSHMEM_PERFTEST_RELEASE_PREFIX}/${DIR}"
            PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE
                        GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE
  )
  endif()
endfunction()

add_subdirectory(device)
add_subdirectory(host)
