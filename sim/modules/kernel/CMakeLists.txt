add_library(netlab_kernel src/scheduler.cpp src/simulation.cpp src/trace.cpp src/worker_pool.cpp)
target_include_directories(netlab_kernel PUBLIC include PRIVATE src)
target_link_libraries(netlab_kernel PUBLIC netlab_core netlab_warnings)
find_package(Threads REQUIRED)
target_link_libraries(netlab_kernel PUBLIC Threads::Threads)

add_executable(netlab_kernel_tests
  tests/test_scheduler.cpp
  tests/test_simulation.cpp
  tests/test_determinism.cpp
  tests/test_stress.cpp
  tests/test_mm1.cpp
  tests/test_review.cpp)
target_include_directories(netlab_kernel_tests PRIVATE tests)
target_link_libraries(netlab_kernel_tests PRIVATE netlab_kernel Catch2::Catch2WithMain)
add_test(NAME netlab_kernel_tests COMMAND netlab_kernel_tests)

# Benchmark: prints events/sec for 1..8 threads. Not registered with ctest.
add_executable(netlab_kernel_bench bench/bench_kernel.cpp)
target_include_directories(netlab_kernel_bench PRIVATE tests)
target_link_libraries(netlab_kernel_bench PRIVATE netlab_kernel)
