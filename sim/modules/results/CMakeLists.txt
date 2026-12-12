add_library(netlab_results
  src/crc32.cpp
  src/stats.cpp
  src/ci.cpp
  src/writer.cpp
  src/mapped_file_posix.cpp
  src/reader.cpp
  src/aggregate.cpp)
target_include_directories(netlab_results PUBLIC include)
target_link_libraries(netlab_results PUBLIC netlab_core netlab_warnings)

add_executable(results_dump src/results_dump.cpp)
target_link_libraries(results_dump PRIVATE netlab_results)

add_executable(netlab_results_tests
  tests/test_stats.cpp
  tests/test_ci.cpp
  tests/test_roundtrip.cpp
  tests/test_corruption.cpp
  tests/test_aggregate.cpp
  tests/test_cli.cpp
  tests/test_throughput.cpp
  tests/test_series_bounds.cpp
  tests/test_adversarial.cpp)
add_dependencies(netlab_results_tests results_dump)
target_compile_definitions(netlab_results_tests PRIVATE RESULTS_DUMP_PATH="$<TARGET_FILE:results_dump>")
target_link_libraries(netlab_results_tests PRIVATE netlab_results Catch2::Catch2WithMain)
add_test(NAME netlab_results_tests COMMAND netlab_results_tests)
