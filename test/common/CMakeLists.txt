add_library(nvshmem_test_helper STATIC data_check.cpp ring_alltoall.cpp
                                       test_teams.cpp utils.cu perf_utils.cu
                                       test-simple-pmi/test_simple_pmi.cpp test-simple-pmi/test_simple_pmiutil.cpp)
add_library(nvshmem_test_helper_no_device INTERFACE)

add_library(nvshmem_unit_test_helper INTERFACE)

add_library(nvshmem_gtest_unit_test_helper INTERFACE)
if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    target_compile_options(nvshmem_gtest_unit_test_helper INTERFACE -fprofile-instr-generate -fcoverage-mapping)
    target_link_libraries(nvshmem_gtest_unit_test_helper INTERFACE clang_rt.profile)
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    # Add GCC-specific coverage flags
    target_compile_options(nvshmem_gtest_unit_test_helper INTERFACE -fprofile-arcs -ftest-coverage)
    target_link_libraries(nvshmem_gtest_unit_test_helper INTERFACE gcov)
endif()

set_target_properties(nvshmem_test_helper PROPERTIES
  POSITION_INDEPENDENT_CODE ON
  HG_SEPARABLE_COMPILATION ON
  LINKER_LANGUAGE HG
)

set_target_properties(nvshmem_test_helper PROPERTIES POSITION_INDEPENDENT_CODE ON)
set_target_properties(nvshmem_test_helper_no_device PROPERTIES POSITION_INDEPENDENT_CODE ON)
set_target_properties(nvshmem_unit_test_helper PROPERTIES POSITION_INDEPENDENT_CODE ON)
set_target_properties(nvshmem_gtest_unit_test_helper PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(nvshmem_test_helper
                           PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_include_directories(nvshmem_test_helper_no_device
			   INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_include_directories(nvshmem_unit_test_helper
			   INTERFACE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src/include
			   ${CMAKE_SOURCE_DIR}/../src/include)
target_include_directories(nvshmem_gtest_unit_test_helper
         INTERFACE ${CMAKE_CURRENT_SOURCE_DIR} 
         ${CMAKE_SOURCE_DIR}/src/include/
         ${CMAKE_SOURCE_DIR}/src/include/host/env/
         ${CMAKE_SOURCE_DIR}/src/include/internal/host/
         ${CMAKE_SOURCE_DIR}/../src/include/
         ${CMAKE_SOURCE_DIR}/../src/include/host/env/
         ${CMAKE_SOURCE_DIR}/../src/include/internal/host/
         ${NVSHMEM_PREFIX}/include/
         )
find_package(HGGCToolkit REQUIRED COMPONENTS hgJitLink hggcrt hggc hgrtc)
if(NOT TARGET HGGC::hgJitLink)
  find_library(HGJITLINK_LIB
    NAMES hgJitLink
    PATHS "${HGGCToolkit_LIBRARY_DIR}" "${HGGCToolkit_ROOT}/lib64" "${PPU_SDK}/lib64"
    NO_DEFAULT_PATH)
  if(NOT HGJITLINK_LIB)
    message(FATAL_ERROR "libhgJitLink not found under HGGCToolkit_ROOT='${HGGCToolkit_ROOT}'")
  endif()
  add_library(HGGC::hgJitLink UNKNOWN IMPORTED)
  set_target_properties(HGGC::hgJitLink PROPERTIES
    IMPORTED_LOCATION "${HGJITLINK_LIB}"
    INTERFACE_INCLUDE_DIRECTORIES "${HGGCToolkit_INCLUDE_DIRS}")
endif()
target_link_libraries(nvshmem_test_helper PUBLIC HGGC::hggcrt HGGC::hggc HGGC::hgrtc HGGC::hgJitLink)
target_link_libraries(nvshmem_test_helper_no_device INTERFACE HGGC::hggcrt HGGC::hggc HGGC::hgrtc HGGC::hgvm)
target_link_libraries(nvshmem_unit_test_helper INTERFACE HGGC::hggcrt HGGC::hggc HGGC::hgrtc HGGC::hgvm)
target_link_libraries(nvshmem_gtest_unit_test_helper INTERFACE gtest gmock pthread gcov)
target_link_libraries(nvshmem_test_helper PUBLIC sailshmem_host sailshmem_device)
target_link_libraries(nvshmem_test_helper_no_device INTERFACE sailshmem_host)
target_link_libraries(nvshmem_unit_test_helper INTERFACE sailshmem_host ${CMAKE_DL_LIBS})

if(NVSHMEM_SHMEM_SUPPORT)
  target_link_libraries(nvshmem_test_helper PUBLIC shmem)
  target_compile_definitions(nvshmem_test_helper PUBLIC NVSHMEMTEST_SHMEM_SUPPORT)
  target_link_libraries(nvshmem_test_helper_no_device INTERFACE shmem)
  target_compile_definitions(nvshmem_test_helper_no_device INTERFACE NVSHMEMTEST_SHMEM_SUPPORT)
  target_link_libraries(nvshmem_unit_test_helper INTERFACE shmem)
  target_compile_definitions(nvshmem_unit_test_helper INTERFACE NVSHMEMTEST_SHMEM_SUPPORT)
endif()

if(NVSHMEM_MPI_SUPPORT)
   target_link_libraries(nvshmem_test_helper PUBLIC MPI::MPI_C)
   target_compile_definitions(nvshmem_test_helper PUBLIC NVSHMEMTEST_MPI_SUPPORT OMPI_SKIP_MPICXX MPICH_SKIP_MPICXX)
   target_link_libraries(nvshmem_test_helper_no_device INTERFACE MPI::MPI_C)
   target_compile_definitions(nvshmem_test_helper_no_device INTERFACE NVSHMEMTEST_MPI_SUPPORT OMPI_SKIP_MPICXX MPICH_SKIP_MPICXX)
   target_link_libraries(nvshmem_unit_test_helper INTERFACE MPI::MPI_C)
   target_compile_definitions(nvshmem_unit_test_helper INTERFACE NVSHMEMTEST_MPI_SUPPORT OMPI_SKIP_MPICXX MPICH_SKIP_MPICXX)
endif()

target_compile_options(nvshmem_test_helper
  PRIVATE $<IF:$<CONFIG:Debug>,-O0;-g;,-O3>
  $<$<AND:$<BOOL:${NVSHMEM_VERBOSE}>,$<COMPILE_LANGUAGE:HG>>:--llvm-options --resource-usage>
  $<$<COMPILE_LANGUAGE:HG>:$<IF:$<CONFIG:Debug>,--dopt=0;-g,--dopt=3>>
  $<$<AND:$<COMPILE_LANGUAGE:HG>,$<BOOL:${USE_SIMD}>>:--no-simt>
  $<$<AND:$<COMPILE_LANGUAGE:HG>,$<BOOL:${KEEP}>>:--keep;-lineinfo>
)
