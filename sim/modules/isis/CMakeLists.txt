add_library(netlab_isis
    src/id.cpp
    src/pdu.cpp
    src/config.cpp)
target_include_directories(netlab_isis PUBLIC include)
target_link_libraries(netlab_isis PUBLIC netlab_core netlab_kernel netlab_packet netlab_netaddr netlab_process
    netlab_rng netlab_results netlab_ip netlab_warnings)

add_executable(netlab_isis_tests
    tests/test_id.cpp
    tests/test_pdu.cpp)
target_include_directories(netlab_isis_tests PRIVATE tests)
target_link_libraries(netlab_isis_tests PRIVATE netlab_isis Catch2::Catch2WithMain)
add_test(NAME netlab_isis_tests COMMAND netlab_isis_tests)
