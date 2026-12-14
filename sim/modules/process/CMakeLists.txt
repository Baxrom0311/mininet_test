add_library(netlab_process
  src/types.cpp
  src/attributes.cpp
  src/fsm.cpp
  src/generate.cpp
  src/json.cpp
  src/subqueue.cpp
  src/process.cpp
  src/module.cpp
  src/network.cpp
  src/kp.cpp
  src/coverage.cpp
  src/models.cpp)
target_include_directories(netlab_process PUBLIC include)
target_link_libraries(netlab_process PUBLIC netlab_core netlab_kernel netlab_packet netlab_rng netlab_results netlab_warnings)

# Prints the KP coverage table (sim/docs/process-kp-coverage.md is this output, checked by a test).
add_executable(netlab_process_kpcov src/kpcov_main.cpp)
target_link_libraries(netlab_process_kpcov PRIVATE netlab_process)

add_executable(netlab_process_tests
  tests/test_fsm.cpp
  tests/test_generate.cpp
  tests/test_json.cpp
  tests/test_subqueue.cpp
  tests/test_streams.cpp
  tests/test_processes.cpp
  tests/test_kp.cpp
  tests/test_mm1.cpp
  tests/test_determinism.cpp
  tests/test_series_bounds.cpp
  tests/test_coverage.cpp)
target_include_directories(netlab_process_tests PRIVATE tests)
target_compile_definitions(netlab_process_tests PRIVATE
  NETLAB_PROCESS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
  NETLAB_SIM_DOCS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../docs")
target_link_libraries(netlab_process_tests PRIVATE netlab_process Catch2::Catch2WithMain)
add_test(NAME netlab_process_tests COMMAND netlab_process_tests)
