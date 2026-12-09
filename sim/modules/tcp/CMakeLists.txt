# netlab_tcp: OPNET-style TCP as process models (tcp_manager_v3 / tcp_conn_v3).
add_library(netlab_tcp
  src/params.cpp
  src/formats.cpp
  src/api.cpp
  src/manager.cpp
  src/conn.cpp
  src/tcp.cpp)
target_include_directories(netlab_tcp PUBLIC include)
target_link_libraries(netlab_tcp PUBLIC
  netlab_core netlab_kernel netlab_packet netlab_netaddr netlab_process netlab_results netlab_warnings)

add_executable(netlab_tcp_tests
  tests/test_helpers.cpp
  tests/test_params.cpp
  tests/test_segments.cpp
  tests/test_handshake.cpp
  tests/test_rtt.cpp
  tests/test_cc.cpp
  tests/test_sack.cpp
  tests/test_throughput.cpp
  tests/test_stats.cpp
  tests/test_determinism.cpp
  tests/test_regress.cpp)
target_include_directories(netlab_tcp_tests PRIVATE tests)
target_link_libraries(netlab_tcp_tests PRIVATE netlab_tcp Catch2::Catch2WithMain)
add_test(NAME netlab_tcp_tests COMMAND netlab_tcp_tests)
