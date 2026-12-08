add_library(nvshmem_perftest_helper STATIC utils.cu)

set_target_properties(nvshmem_perftest_helper PROPERTIES
  POSITION_INDEPENDENT_CODE ON
  CXX_STANDARD_REQUIRED ON
  HG_STANDARD_REQUIRED ON
  CXX_STANDARD "${PERFTEST_CXX_STANDARD}"
  HG_STANDARD "${PERFTEST_CXX_STANDARD}"
)

find_package(Threads REQUIRED)

target_include_directories(nvshmem_perftest_helper
                           PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}
                           PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../src/include/internal/host)
target_link_libraries(nvshmem_perftest_helper PUBLIC HGGC::hggcrt HGGC::hggc)
target_link_libraries(nvshmem_perftest_helper PUBLIC sailshmem_host sailshmem_device dl Threads::Threads rt)

if(NVSHMEM_SHMEM_SUPPORT)
  target_compile_definitions(nvshmem_perftest_helper PUBLIC NVSHMEMTEST_SHMEM_SUPPORT)
  target_include_directories(nvshmem_perftest_helper PUBLIC SHMEM_INCLUDE)
endif()

if(NVSHMEM_MPI_SUPPORT)
   target_compile_definitions(nvshmem_perftest_helper PUBLIC NVSHMEMTEST_MPI_SUPPORT OMPI_SKIP_MPICXX MPICH_SKIP_MPICXX)
   target_include_directories(nvshmem_perftest_helper PUBLIC $<BUILD_INTERFACE:${MPI_C_INCLUDE_DIRS}> ${MPI_HOME}/include)
   target_link_libraries(nvshmem_perftest_helper PUBLIC MPI::MPI_C)
endif()

target_compile_options(nvshmem_perftest_helper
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
