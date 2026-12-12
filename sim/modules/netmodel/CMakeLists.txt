# netlab_netmodel: nodes, links, transceivers and the OPNET-style transceiver pipeline.
add_library(netlab_netmodel
  src/geometry.cpp src/pipeline.cpp src/statistics.cpp src/partition.cpp
  src/network.cpp src/instantiate.cpp src/behaviours.cpp)
target_include_directories(netlab_netmodel PUBLIC include)
target_link_libraries(netlab_netmodel PUBLIC
  netlab_core netlab_kernel netlab_packet netlab_rng netlab_results netlab_model netlab_warnings)

add_executable(netlab_netmodel_tests
  tests/test_helpers.cpp
  tests/test_pipeline.cpp
  tests/test_partition.cpp
  tests/test_ptp.cpp
  tests/test_bus.cpp
  tests/test_radio.cpp
  tests/test_determinism.cpp
  tests/test_progress.cpp
  tests/test_instantiate.cpp
  tests/test_statistics.cpp
  tests/test_series_bounds.cpp)
target_include_directories(netlab_netmodel_tests PRIVATE tests)
target_link_libraries(netlab_netmodel_tests PRIVATE netlab_netmodel Catch2::Catch2WithMain)
add_test(NAME netlab_netmodel_tests COMMAND netlab_netmodel_tests)
