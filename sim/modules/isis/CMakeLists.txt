add_library(netlab_isis
    src/id.cpp
    src/pdu.cpp
    src/config.cpp
    src/formats.cpp
    src/graph.cpp
    src/log.cpp
    src/stats.cpp
    src/system.cpp
    src/interface.cpp
    src/ls.cpp
    src/spf.cpp
    src/root.cpp
    src/intf_fsm.cpp
    src/nbr_fsm.cpp
    src/register.cpp)
target_include_directories(netlab_isis PUBLIC include)
target_link_libraries(netlab_isis PUBLIC netlab_core netlab_kernel netlab_packet netlab_netaddr netlab_process
    netlab_rng netlab_results netlab_ip netlab_warnings)

add_executable(netlab_isis_tests
    tests/test_id.cpp
    tests/test_pdu.cpp
    tests/test_graph.cpp
    tests/test_adjacency.cpp
    tests/test_dis.cpp
    tests/test_flooding.cpp
    tests/test_levels.cpp
    tests/test_failure.cpp
    tests/test_attributes.cpp
    tests/test_determinism.cpp
    tests/test_notify.cpp)
target_include_directories(netlab_isis_tests PRIVATE tests)
target_link_libraries(netlab_isis_tests PRIVATE netlab_isis Catch2::Catch2WithMain)
add_test(NAME netlab_isis_tests COMMAND netlab_isis_tests)

# Temporary diagnostic driver, not a test.
add_executable(netlab_isis_debug_lan tests/debug_lan.cpp)
target_include_directories(netlab_isis_debug_lan PRIVATE tests)
target_link_libraries(netlab_isis_debug_lan PRIVATE netlab_isis)
