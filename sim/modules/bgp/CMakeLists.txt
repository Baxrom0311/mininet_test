add_library(netlab_bgp
    src/constants.cpp
    src/attrs.cpp
    src/formats.cpp
    src/rib.cpp
    src/decision.cpp
    src/policy.cpp
    src/stats.cpp
    src/config.cpp
    src/session.cpp
    src/export.cpp
    src/import.cpp
    src/speaker_core.cpp
    src/processes.cpp
    src/bgp_proc.cpp
    src/conn_proc.cpp)
target_include_directories(netlab_bgp PUBLIC include)
target_link_libraries(netlab_bgp PUBLIC netlab_core netlab_kernel netlab_packet netlab_netaddr netlab_process
    netlab_rng netlab_results netlab_ip netlab_tcp netlab_rtesupport netlab_warnings)

add_executable(netlab_bgp_tests
    tests/test_attrs.cpp
    tests/test_formats.cpp
    tests/test_rib.cpp
    tests/test_decision.cpp
    tests/test_policy.cpp
    tests/test_stats.cpp
    tests/test_config.cpp
    tests/test_export.cpp
    tests/test_import.cpp
    tests/test_speaker.cpp
    tests/test_fsm.cpp
    tests/test_session.cpp
    tests/test_network.cpp)
target_include_directories(netlab_bgp_tests PRIVATE tests)
target_link_libraries(netlab_bgp_tests PRIVATE netlab_bgp Catch2::Catch2WithMain)
add_test(NAME netlab_bgp_tests COMMAND netlab_bgp_tests)
