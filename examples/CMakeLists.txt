cmake_minimum_required(VERSION 3.19)

if (DEFINED ENV{NVSHMEM_EXAMPLES_INSTALL})
  set(NVSHMEM_EXAMPLES_INSTALL_PREFIX $ENV{NVSHMEM_EXAMPLES_INSTALL})
else()
  set(NVSHMEM_EXAMPLES_INSTALL_PREFIX "${CMAKE_CURRENT_SOURCE_DIR}/examples_install")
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

  project(NVSHMEMExamples VERSION 1.0.0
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

  option(NVSHMEM_DEBUG "Toggles NVSHMEM debug compilation settings" $ENV{NVSHMEM_DEBUG})
  option(NVSHMEM_DEVEL "Toggles NVSHMEM devel compilation settings" $ENV{NVSHMEM_DEVEL})
  option(NVSHMEM_MPI_SUPPORT "Enable compilation of the MPI bootstrap and MPI-specific code" ${NVSHMEM_MPI_SUPPORT_DEFAULT})
  option(NVSHMEM_SHMEM_SUPPORT "Enable Compilation of the SHMEM bootstrap and SHMEM specific code" $ENV{NVSHMEM_SHMEM_SUPPORT})
  option(NVSHMEM_VERBOSE "Enable the verbose compilation option" $ENV{NVSHMEM_VERBOSE})
  set(MPI_HOME ${MPI_HOME_DEFAULT} CACHE PATH "path to MPI installation")
  set(NVSHMEM_PREFIX ${NVSHMEM_PREFIX_DEFAULT} CACHE PATH "path to NVSHMEM install directory.")
  set(SHMEM_HOME ${MPI_HOME} CACHE PATH "path to SHMEM installation")

  find_package(NVSHMEM REQUIRED HINTS ${NVSHMEM_PREFIX}/lib/cmake/nvshmem)
  add_library(sailshmem_host ALIAS nvshmem::sailshmem_host)
  add_library(sailshmem_device ALIAS nvshmem::sailshmem_device)

  if(NVSHMEM_MPI_SUPPORT)
    find_package(MPI REQUIRED)
  endif()

  # Unused by any examples currently compiled.
# TODO: Resurrect the shmem-based-init example.
#  if(NVSHMEM_SHMEM_SUPPORT)
#    find_library(
#      SHMEM_LIB
#      NAMES oshmem
#      HINTS ${SHMEM_HOME}
#      PATH_SUFFIXES lib lib64)
#    find_path(SHMEM_INCLUDE NAME shmem.h HINTS ${SHMEM_HOME}
#              PATH_SUFFIXES include
#    )
#    add_library(shmem IMPORTED INTERFACE)
#    target_link_libraries(shmem INTERFACE ${SHMEM_LIB})
#    target_include_directories(shmem INTERFACE ${SHMEM_INCLUDE})
#    if(NVSHMEM_MPI_SUPPORT)
#      separate_arguments(SHMEM_C_LINK_FLAGS NATIVE_COMMAND "${MPI_C_LINK_FLAGS}")
#      target_link_options(shmem INTERFACE ${SHMEM_C_LINK_FLAGS})
#      target_compile_definitions(shmem INTERFACE ${MPI_C_COMPILE_DEFINITIONS})
#      target_compile_options(shmem INTERFACE ${MPI_C_COMPILE_OPTIONS})
endif()

set(EXAMPLES_CXX_STANDARD 11)

add_library(nvshmem_example_helper INTERFACE)
find_package(Threads REQUIRED)

target_link_libraries(nvshmem_example_helper INTERFACE HGGC::hggcrt HGGC::hggc)
target_link_libraries(nvshmem_example_helper INTERFACE sailshmem_host sailshmem_device dl Threads::Threads rt) # TODO: remove these system lib later
# Unused by any examples currently compiled.
# TODO: Resurrect the shmem-based-init example.
#if(NVSHMEM_SHMEM_SUPPORT)
#  target_link_libraries(nvshmem_example_helper INTERFACE shmem)
#  target_compile_definitions(nvshmem_example_helper INTERFACE NVSHMEMTEST_SHMEM_SUPPORT)
#endif()

set(MPI_EXAMPLES "")
set(ALL_EXAMPLES "")
if(NVSHMEM_MPI_SUPPORT)
  target_compile_definitions(nvshmem_example_helper INTERFACE NVSHMEMTEST_MPI_SUPPORT OMPI_SKIP_MPICXX MPICH_SKIP_MPICXX)
  target_include_directories(nvshmem_example_helper INTERFACE $<BUILD_INTERFACE:${MPI_C_INCLUDE_DIRS}>)
  target_link_libraries(nvshmem_example_helper INTERFACE MPI::MPI_C)
  list(APPEND MPI_EXAMPLES
    mpi-based-init.cu
    uid-based-init.cu
    dev-guide-ring-mpi.cu
    )

  foreach(example ${MPI_EXAMPLES})
    get_filename_component(NAME_ ${example} NAME_WE)
    add_executable(${NAME_} ${example})

    target_compile_definitions(${NAME_} PRIVATE NVSHMEMTEST_MPI_SUPPORT OMPI_SKIP_MPICXX MPICH_SKIP_MPICXX)
    target_link_libraries(${NAME_} HGGC::hggcrt HGGC::hggc MPI::MPI_C)
    target_link_libraries(${NAME_} sailshmem_host sailshmem_device dl Threads::Threads rt)
  endforeach()

endif()

set(OPTIONAL_MPI_EXAMPLES
  collective-launch.cu
  on-stream.cu
  thread-group.cu
  put-block.cu
  dev-guide-ring.cu
  ring-bcast.cu
  ring-reduce.cu
  moe_shuffle.cu
  user-buffer.cu
  tma-smem.cu
  )

LIST(APPEND ALL_EXAMPLES ${MPI_EXAMPLES} ${OPTIONAL_MPI_EXAMPLES})

foreach(example ${OPTIONAL_MPI_EXAMPLES})
  get_filename_component(NAME_ ${example} NAME_WE)
  add_executable(${NAME_} ${example})
  target_link_libraries(${NAME_} nvshmem_example_helper)
endforeach()


foreach(example ${ALL_EXAMPLES})
  get_filename_component(NAME_ ${example} NAME_WE)

  set_target_properties(${NAME_} PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    HG_SEPARABLE_COMPILATION ON
    LINKER_LANGUAGE HG
    CXX_STANDARD_REQUIRED ON
    HG_STANDARD_REQUIRED ON
    CXX_STANDARD "${EXAMPLES_CXX_STANDARD}"
    HG_STANDARD "${EXAMPLES_CXX_STANDARD}"
  )

  target_compile_options(${NAME_}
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

  set_target_properties(${NAME_} PROPERTIES OUTPUT_NAME "${NAME_}" INSTALL_RPATH "$ORIGIN/../../lib" BUILD_WITH_INSTALL_RPATH TRUE)
  install(TARGETS ${NAME_} RUNTIME DESTINATION "${NVSHMEM_EXAMPLES_INSTALL_PREFIX}")
  if (NVSHMEM_EXAMPLES_RELEASE_PREFIX)
    install(TARGETS ${NAME_} RUNTIME DESTINATION "${NVSHMEM_EXAMPLES_RELEASE_PREFIX}")
  endif()
endforeach()
