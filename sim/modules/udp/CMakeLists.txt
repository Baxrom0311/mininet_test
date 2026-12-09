# netlab_udp: the UDP socket layer and the transport adaptation layer (TPAL), written as
# process models on netlab_process.
add_library(netlab_udp
  src/inet_address.cpp
  src/formats.cpp
  src/topo_util.cpp
  src/udp.cpp
  src/tpal_globals.cpp
  src/tpal_root.cpp
  src/tpal_intf_udp.cpp
  src/api.cpp)
target_include_directories(netlab_udp PUBLIC include)
target_link_libraries(netlab_udp PUBLIC
  netlab_core netlab_kernel netlab_packet netlab_netaddr netlab_process netlab_warnings)

add_executable(netlab_udp_tests
  tests/harness.cpp
  tests/test_formats.cpp
  tests/test_udp_bind.cpp
  tests/test_udp_send.cpp
  tests/test_udp_arrive.cpp
  tests/test_tpal.cpp
  tests/test_tpal_mcast.cpp
  tests/test_tpal_fidelity.cpp
  tests/test_e2e.cpp
  tests/test_determinism.cpp)
target_include_directories(netlab_udp_tests PRIVATE tests)
target_link_libraries(netlab_udp_tests PRIVATE netlab_udp Catch2::Catch2WithMain)
add_test(NAME netlab_udp_tests COMMAND netlab_udp_tests)
