# netlab_framerelay: the Frame Relay layer (Q.922 frames, PVC switching, CIR/Bc/Be enforcement,
# FECN/BECN/DE congestion notification) written as process models on netlab_process.
add_library(netlab_framerelay
  src/formats.cpp
  src/policer.cpp
  src/pvc.cpp
  src/stats.cpp
  src/config.cpp
  src/fr_switch.cpp
  src/access.cpp
  src/builder.cpp
  src/models.cpp
  src/registration.cpp)
target_include_directories(netlab_framerelay PUBLIC include)
target_link_libraries(netlab_framerelay PUBLIC
  netlab_core netlab_kernel netlab_packet netlab_rng netlab_results
  netlab_netaddr netlab_netmodel netlab_process netlab_model netlab_cli_registry netlab_warnings)

set_property(GLOBAL APPEND PROPERTY NETLAB_CLI_PLUGINS
             "netlab_framerelay:netlab_register_framerelay")

add_executable(netlab_framerelay_tests
  tests/test_address.cpp
  tests/test_encap.cpp
  tests/test_policer.cpp
  tests/test_switching.cpp
  tests/test_policing.cpp
  tests/test_congestion.cpp
  tests/test_ip_over_fr.cpp
  tests/test_registration.cpp
  tests/test_determinism.cpp
  tests/test_review_fidelity.cpp
  tests/test_review_determinism.cpp)
# tests/test_ip_over_fr.cpp builds its IP routers with the ip module's own header-only test
# topology helper, so the IP half of that test is the one the ip module is itself tested against
# rather than a second copy of it. Nothing outside that one include path is shared.
target_include_directories(netlab_framerelay_tests PRIVATE tests ../ip/tests)
target_link_libraries(netlab_framerelay_tests PRIVATE netlab_framerelay netlab_ip Catch2::Catch2WithMain)
add_test(NAME netlab_framerelay_tests COMMAND netlab_framerelay_tests)
