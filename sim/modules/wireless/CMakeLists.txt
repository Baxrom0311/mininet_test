# netlab_wireless: the radio transceiver pipeline (named, replaceable stages), antenna patterns,
# the radio medium with propagation-delayed carrier sense, and the IEEE 802.11b/g DCF MAC
# written as a process model. See sim/docs/wireless.md.
add_library(netlab_wireless
  src/constants.cpp
  src/antenna.cpp
  src/pipeline.cpp
  src/medium.cpp
  src/frames.cpp
  src/mac.cpp
  src/builder.cpp)
target_include_directories(netlab_wireless PUBLIC include)
target_link_libraries(netlab_wireless PUBLIC
  netlab_core netlab_kernel netlab_packet netlab_rng netlab_results
  netlab_netaddr netlab_netmodel netlab_process netlab_warnings)

add_executable(netlab_wireless_tests
  tests/test_helpers.cpp
  tests/test_antenna.cpp
  tests/test_pipeline.cpp
  tests/test_medium.cpp
  tests/test_phy.cpp
  tests/test_dcf.cpp
  tests/test_hidden_terminal.cpp
  tests/test_bss.cpp
  tests/test_mobility.cpp
  tests/test_determinism.cpp)
target_include_directories(netlab_wireless_tests PRIVATE tests)
target_link_libraries(netlab_wireless_tests PRIVATE netlab_wireless Catch2::Catch2WithMain)
add_test(NAME netlab_wireless_tests COMMAND netlab_wireless_tests)

# Temporary diagnostic driver; removed before the branch is finished.
add_executable(netlab_wireless_diag tests/diag_main.cpp tests/test_helpers.cpp)
target_include_directories(netlab_wireless_diag PRIVATE tests)
target_link_libraries(netlab_wireless_diag PRIVATE netlab_wireless)
