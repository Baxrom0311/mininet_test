add_library(netlab_packet
    src/format.cpp
    src/record.cpp
    src/packet.cpp
    src/ici.cpp
    src/pool.cpp)
target_include_directories(netlab_packet PUBLIC include)
target_link_libraries(netlab_packet PUBLIC netlab_core netlab_warnings)

add_executable(netlab_packet_tests
    tests/test_format.cpp
    tests/test_packet.cpp
    tests/test_serialize.cpp
    tests/test_pool.cpp
    tests/test_adversarial.cpp)
target_link_libraries(netlab_packet_tests PRIVATE netlab_packet Catch2::Catch2WithMain)
add_test(NAME netlab_packet_tests COMMAND netlab_packet_tests)

# Manual benchmark (not a ctest): pool vs default allocator. Build with
# -DCMAKE_BUILD_TYPE=Release -DNETLAB_SANITIZE=OFF for meaningful numbers.
add_executable(netlab_packet_bench bench/bench_pool.cpp)
target_link_libraries(netlab_packet_bench PRIVATE netlab_packet)
