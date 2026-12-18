add_library(netlab_ip
  src/types.cpp
  src/formats.cpp
  src/iface.cpp
  src/fib.cpp
  src/qos.cpp
  src/convergence.cpp
  src/module_data.cpp
  src/stats.cpp
  src/config.cpp
  src/forwarding.cpp
  src/routing_api.cpp
  src/dispatch.cpp
  src/central_cpu.cpp
  src/output_iface.cpp
  src/icmp.cpp
  src/encap.cpp)
target_include_directories(netlab_ip PUBLIC include)
target_link_libraries(netlab_ip PUBLIC netlab_core netlab_kernel netlab_packet netlab_netaddr netlab_process
  netlab_rng netlab_results netlab_warnings)

add_executable(netlab_ip_tests
  tests/test_fib.cpp
  tests/test_qos.cpp
  tests/test_forwarding.cpp
  tests/test_mpls_hooks.cpp
  tests/test_frag.cpp
  tests/test_ppp_framing.cpp
  tests/test_icmp.cpp
  tests/test_determinism.cpp
  tests/test_acceptance.cpp)
target_include_directories(netlab_ip_tests PRIVATE tests)
target_link_libraries(netlab_ip_tests PRIVATE netlab_ip Catch2::Catch2WithMain)
add_test(NAME netlab_ip_tests COMMAND netlab_ip_tests)
