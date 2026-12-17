# netlab_ethernet: the Ethernet layer (MAC/CSMA-CD, hub, bus, bridge/switch, STP/RSTP, VLAN)
# written as process models on netlab_process.
add_library(netlab_ethernet
  src/constants.cpp
  src/formats.cpp
  src/shared.cpp
  src/topology.cpp
  src/transceiver.cpp
  src/mac.cpp
  src/hub.cpp
  src/station.cpp
  src/bus.cpp
  src/bridge.cpp
  src/stp.cpp
  src/builder.cpp)
target_include_directories(netlab_ethernet PUBLIC include)
target_link_libraries(netlab_ethernet PUBLIC
  netlab_core netlab_kernel netlab_packet netlab_rng netlab_results
  netlab_netaddr netlab_netmodel netlab_process netlab_warnings)

add_executable(netlab_ethernet_tests
  tests/test_helpers.cpp
  tests/test_frames.cpp
  tests/test_fdx.cpp
  tests/test_csmacd.cpp
  tests/test_burst.cpp
  tests/test_hub.cpp
  tests/test_bus.cpp
  tests/test_bridge.cpp
  tests/test_stp.cpp
  tests/test_vlan.cpp
  tests/test_determinism.cpp
  tests/test_deference.cpp
  tests/test_stat_shape.cpp
  tests/test_node_agreement.cpp)
target_include_directories(netlab_ethernet_tests PRIVATE tests)
target_link_libraries(netlab_ethernet_tests PRIVATE netlab_ethernet Catch2::Catch2WithMain)
add_test(NAME netlab_ethernet_tests COMMAND netlab_ethernet_tests)
