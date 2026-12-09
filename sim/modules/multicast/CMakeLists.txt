add_library(netlab_multicast
    src/custom_mrp.cpp
    src/formats.cpp
    src/igmp.cpp
    src/igmp_attrs.cpp
    src/mroute.cpp
    src/node.cpp
    src/pim.cpp
    src/pim_nbr.cpp
    src/registry.cpp
    src/rp.cpp)
target_include_directories(netlab_multicast PUBLIC include)
target_link_libraries(netlab_multicast PUBLIC netlab_core netlab_kernel netlab_packet netlab_netaddr netlab_process
    netlab_rng netlab_results netlab_ip netlab_warnings)

add_executable(netlab_multicast_tests
    tests/test_acceptance.cpp
    tests/test_formats.cpp
    tests/test_igmp.cpp
    tests/test_igmp_attrs.cpp
    tests/test_mroute.cpp
    tests/test_pim.cpp
    tests/test_pim_nbr.cpp
    tests/test_pim_state.cpp
    tests/test_registry.cpp
    tests/test_rp.cpp)
target_include_directories(netlab_multicast_tests PRIVATE tests)
target_link_libraries(netlab_multicast_tests PRIVATE netlab_multicast Catch2::Catch2WithMain)
add_test(NAME netlab_multicast_tests COMMAND netlab_multicast_tests)
