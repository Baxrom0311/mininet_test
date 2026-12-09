add_library(netlab_netaddr
    src/mac.cpp
    src/ipv4.cpp
    src/ipv6.cpp
    src/ids.cpp
    src/checksum.cpp
    src/headers.cpp
    src/formats.cpp)
target_include_directories(netlab_netaddr PUBLIC include)
target_link_libraries(netlab_netaddr PUBLIC netlab_core netlab_packet netlab_warnings)

add_executable(netlab_netaddr_tests
    tests/test_mac.cpp
    tests/test_ipv4.cpp
    tests/test_ipv6.cpp
    tests/test_ids.cpp
    tests/test_hash_order.cpp
    tests/test_lpm.cpp
    tests/test_checksum.cpp
    tests/test_headers.cpp
    tests/test_formats.cpp
    tests/test_fuzz.cpp)
target_link_libraries(netlab_netaddr_tests PRIVATE netlab_netaddr Catch2::Catch2WithMain)
add_test(NAME netlab_netaddr_tests COMMAND netlab_netaddr_tests)

# Manual benchmark (not a ctest): longest-prefix-match lookups. Build with
# -DCMAKE_BUILD_TYPE=Release -DNETLAB_SANITIZE=OFF for meaningful numbers.
add_executable(netlab_netaddr_bench bench/bench_lpm.cpp)
target_link_libraries(netlab_netaddr_bench PRIVATE netlab_netaddr)
