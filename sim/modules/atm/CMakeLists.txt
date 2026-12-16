add_library(netlab_atm
    src/formats.cpp
    src/crc32.cpp
    src/aal5.cpp
    src/gcra.cpp
    src/conntable.cpp
    src/queueing.cpp
    src/stats.cpp
    src/switch.cpp
    src/processes.cpp
    src/attributes.cpp
    src/proc_switch.cpp
    src/proc_uni.cpp
    src/builder.cpp
    src/scenario.cpp)
target_include_directories(netlab_atm PUBLIC include)
target_link_libraries(netlab_atm PUBLIC netlab_core netlab_kernel netlab_packet netlab_netaddr netlab_process
    netlab_rng netlab_results netlab_ip netlab_udp netlab_warnings)

add_executable(netlab_atm_tests
    tests/test_cell.cpp
    tests/test_aal5.cpp
    tests/test_gcra.cpp
    tests/test_switching.cpp
    tests/test_queueing.cpp
    tests/atmnet.cpp
    tests/test_endtoend.cpp
    tests/test_edges.cpp
    tests/test_determinism.cpp
    tests/test_cost.cpp
    tests/test_ipoveratm.cpp
    tests/test_udpoveratm.cpp
    tests/test_scenario.cpp
    tests/test_attributes.cpp
    ../udp/tests/harness.cpp)
# The IP and UDP modules' own test harnesses are reused as they are, so that the integration is
# tested against the real ip and udp modules rather than against stubs of them.
target_include_directories(netlab_atm_tests PRIVATE tests ${CMAKE_CURRENT_SOURCE_DIR}/../ip/tests
    ${CMAKE_CURRENT_SOURCE_DIR}/../udp/tests)
target_link_libraries(netlab_atm_tests PRIVATE netlab_atm Catch2::Catch2WithMain)
add_test(NAME netlab_atm_tests COMMAND netlab_atm_tests)
