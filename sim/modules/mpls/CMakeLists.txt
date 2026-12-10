add_library(netlab_mpls
    src/exp_phb.cpp
    src/fec.cpp
    src/lib.cpp
    src/node.cpp
    src/path.cpp
    src/shim.cpp
    src/stats.cpp
    src/forward.cpp
    src/codec.cpp
    src/ldp.cpp
    src/rsvp.cpp
    src/log.cpp
    src/processes.cpp
    src/proc_mpls_mgr.cpp
    src/proc_ldp.cpp
    src/proc_lsp.cpp
    src/proc_rsvp.cpp
    src/cspf.cpp
    src/attributes.cpp)
target_include_directories(netlab_mpls PUBLIC include)
target_link_libraries(netlab_mpls PUBLIC netlab_core netlab_kernel netlab_packet netlab_netaddr netlab_process
    netlab_rng netlab_results netlab_ip netlab_warnings)

add_executable(netlab_mpls_tests
    tests/test_lib.cpp
    tests/test_fec.cpp
    tests/test_forward.cpp
    tests/test_ldp.cpp
    tests/test_rsvp_msg.cpp
    tests/test_processes.cpp
    tests/test_rsvp_proc.cpp
    tests/test_attributes.cpp
    tests/test_protection.cpp
    tests/test_determinism.cpp
    tests/test_invoke.cpp)
target_include_directories(netlab_mpls_tests PRIVATE tests)
target_link_libraries(netlab_mpls_tests PRIVATE netlab_mpls Catch2::Catch2WithMain)
add_test(NAME netlab_mpls_tests COMMAND netlab_mpls_tests)
