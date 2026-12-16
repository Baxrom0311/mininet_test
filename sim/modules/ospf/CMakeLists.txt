add_library(netlab_ospf
    src/constants.cpp
    src/lsa.cpp
    src/formats.cpp
    src/config.cpp
    src/stats.cpp
    src/convergence.cpp
    src/log.cpp
    src/graph.cpp
    src/model.cpp
    src/dispatch.cpp
    src/send.cpp
    src/lsadb.cpp
    src/flood.cpp
    src/statechange.cpp
    src/arrival.cpp
    src/receive.cpp
    src/interface_proc.cpp
    src/neighbor_proc.cpp
    src/root_proc.cpp
    src/process_proc.cpp
    src/spf.cpp
    src/externals.cpp)
target_include_directories(netlab_ospf PUBLIC include)
target_link_libraries(netlab_ospf PUBLIC netlab_core netlab_kernel netlab_packet netlab_netaddr netlab_process
    netlab_rng netlab_results netlab_ip netlab_warnings)

add_executable(netlab_ospf_tests
    tests/test_packets.cpp
    tests/test_lsa.cpp
    tests/test_graph.cpp
    tests/test_bringup.cpp
    tests/test_election.cpp
    tests/test_convergence.cpp
    tests/test_convergence_stat.cpp
    tests/test_timers.cpp
    tests/test_attr_interface.cpp
    tests/test_exchange.cpp
    tests/test_lsadb.cpp
    tests/test_spf.cpp
    tests/test_areas.cpp
    tests/test_vlink.cpp
    tests/test_stats.cpp
    tests/test_determinism.cpp)
target_include_directories(netlab_ospf_tests PRIVATE tests)
target_link_libraries(netlab_ospf_tests PRIVATE netlab_ospf Catch2::Catch2WithMain)
add_test(NAME netlab_ospf_tests COMMAND netlab_ospf_tests)
