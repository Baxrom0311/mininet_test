# netlab_rip: RIP (RFC 1058 / RFC 2453) as the process model `rip_v3` on netlab_process, with
# the behaviour of sim/docs/spec-rip.md.
add_library(netlab_rip
  src/formats.cpp
  src/table.cpp
  src/attributes.cpp
  src/rip_v3.cpp
  src/rip_io.cpp
  src/models.cpp)
target_include_directories(netlab_rip PUBLIC include)
target_link_libraries(netlab_rip PUBLIC
  netlab_core netlab_kernel netlab_packet netlab_netaddr netlab_process netlab_rng
  netlab_ip netlab_udp netlab_warnings)

add_executable(netlab_rip_tests
  tests/test_formats.cpp
  tests/test_table.cpp
  tests/test_attributes.cpp
  tests/test_timers.cpp
  tests/test_convergence.cpp
  tests/test_output.cpp
  tests/test_input.cpp
  tests/test_failure.cpp
  tests/test_redist.cpp
  tests/test_determinism.cpp
  tests/test_acceptance.cpp
  tests/test_hardening.cpp)
target_include_directories(netlab_rip_tests PRIVATE tests)
target_link_libraries(netlab_rip_tests PRIVATE netlab_rip Catch2::Catch2WithMain)
add_test(NAME netlab_rip_tests COMMAND netlab_rip_tests)
