add_library(netlab_ospf
    src/constants.cpp
    src/lsa.cpp
    src/formats.cpp
    src/config.cpp
    src/stats.cpp
    src/log.cpp
    src/graph.cpp)
target_include_directories(netlab_ospf PUBLIC include)
target_link_libraries(netlab_ospf PUBLIC netlab_core netlab_kernel netlab_packet netlab_netaddr netlab_process
    netlab_rng netlab_results netlab_ip netlab_rtesupport netlab_warnings)

add_executable(netlab_ospf_tests
    tests/test_packets.cpp
    tests/test_lsa.cpp
    tests/test_graph.cpp)
target_include_directories(netlab_ospf_tests PRIVATE tests)
target_link_libraries(netlab_ospf_tests PRIVATE netlab_ospf Catch2::Catch2WithMain)
add_test(NAME netlab_ospf_tests COMMAND netlab_ospf_tests)
