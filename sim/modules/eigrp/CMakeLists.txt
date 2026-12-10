add_library(netlab_eigrp
    src/strings.cpp
    src/config.cpp
    src/metric.cpp
    src/message.cpp
    src/tables.cpp
    src/engine_core.cpp
    src/engine_dual.cpp
    src/engine_msg.cpp
    src/engine_summary.cpp
    src/engine_fail.cpp
    src/engine_redist.cpp
    src/attributes.cpp
    src/processes.cpp)
target_include_directories(netlab_eigrp PUBLIC include)
target_link_libraries(netlab_eigrp PUBLIC netlab_core netlab_kernel netlab_packet netlab_netaddr netlab_process
    netlab_rng netlab_results netlab_ip netlab_netmodel netlab_warnings)

add_executable(netlab_eigrp_tests
    tests/test_metric.cpp
    tests/test_tables.cpp
    tests/test_dual.cpp
    tests/test_summary.cpp
    tests/test_message.cpp
    tests/test_failure.cpp
    tests/test_redist.cpp
    tests/test_acceptance.cpp
    tests/test_determinism.cpp
    tests/test_modes.cpp
    tests/test_deviations.cpp
    tests/test_processes.cpp)
target_include_directories(netlab_eigrp_tests PRIVATE tests)
target_link_libraries(netlab_eigrp_tests PRIVATE netlab_eigrp Catch2::Catch2WithMain)
add_test(NAME netlab_eigrp_tests COMMAND netlab_eigrp_tests)
