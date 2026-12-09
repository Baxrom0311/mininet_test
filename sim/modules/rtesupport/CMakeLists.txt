add_library(netlab_rtesupport
    src/ids.cpp
    src/prefix.cpp
    src/table_core.cpp
    src/table_lookup.cpp
    src/table_default.cpp
    src/table_redist.cpp
    src/redist_metric.cpp
    src/redist_config.cpp
    src/connected.cpp
    src/policy.cpp
    src/attributes.cpp
    src/otable.cpp
    src/registry.cpp
    src/processes.cpp)
target_include_directories(netlab_rtesupport PUBLIC include)
target_link_libraries(netlab_rtesupport PUBLIC netlab_core netlab_kernel netlab_packet netlab_netaddr netlab_process
    netlab_rng netlab_results netlab_ip netlab_warnings)

add_executable(netlab_rtesupport_tests
    tests/test_ids.cpp
    tests/test_table.cpp
    tests/test_lookup.cpp
    tests/test_defaults.cpp
    tests/test_static.cpp
    tests/test_redist.cpp
    tests/test_policy.cpp
    tests/test_otable.cpp
    tests/test_connected.cpp
    tests/test_processes.cpp
    tests/test_attributes.cpp
    tests/test_determinism.cpp
    tests/test_acceptance.cpp
    tests/test_regressions.cpp)
target_include_directories(netlab_rtesupport_tests PRIVATE tests)
target_link_libraries(netlab_rtesupport_tests PRIVATE netlab_rtesupport Catch2::Catch2WithMain)
add_test(NAME netlab_rtesupport_tests COMMAND netlab_rtesupport_tests)
