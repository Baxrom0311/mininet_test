add_library(netlab_netaddr
    src/mac.cpp
    src/ipv4.cpp
    src/ipv6.cpp
    src/ids.cpp)
target_include_directories(netlab_netaddr PUBLIC include)
target_link_libraries(netlab_netaddr PUBLIC netlab_core netlab_packet netlab_warnings)

add_executable(netlab_netaddr_tests
    tests/test_mac.cpp
    tests/test_ipv4.cpp
    tests/test_ipv6.cpp
    tests/test_ids.cpp
    tests/test_hash_order.cpp)
target_link_libraries(netlab_netaddr_tests PRIVATE netlab_netaddr Catch2::Catch2WithMain)
add_test(NAME netlab_netaddr_tests COMMAND netlab_netaddr_tests)
