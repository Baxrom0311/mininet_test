add_library(netlab_arp
    src/formats.cpp
    src/codec.cpp
    src/interface.cpp
    src/cache.cpp
    src/ip_arp_v4.cpp
    src/models.cpp)
target_include_directories(netlab_arp PUBLIC include)
target_link_libraries(netlab_arp PUBLIC netlab_core netlab_packet netlab_netaddr netlab_process netlab_warnings)

add_executable(netlab_arp_tests
    tests/test_formats.cpp
    tests/test_codec.cpp
    tests/test_cache.cpp
    tests/test_resolution.cpp
    tests/test_timers.cpp
    tests/test_vlan.cpp
    tests/test_efficiency.cpp
    tests/test_acceptance.cpp
    tests/test_determinism.cpp)
target_include_directories(netlab_arp_tests PRIVATE tests)
target_link_libraries(netlab_arp_tests PRIVATE netlab_arp Catch2::Catch2WithMain)
add_test(NAME netlab_arp_tests COMMAND netlab_arp_tests)
