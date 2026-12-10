# netlab_validate: the OPNET comparison harness (validation cases, statistics, reports).
add_library(netlab_validate
  src/reduction.cpp
  src/stats.cpp
  src/reference.cpp
  src/opnet_export.cpp
  src/case.cpp
  src/cases.cpp
  src/case_eth_switched_lan.cpp
  src/runner.cpp
  src/report.cpp
  src/vm.cpp)
target_include_directories(netlab_validate PUBLIC include)
target_link_libraries(netlab_validate PUBLIC
  netlab_core netlab_kernel netlab_rng netlab_results netlab_model netlab_packet netlab_netmodel netlab_process
  netlab_ethernet
  netlab_warnings)

# Default locations of the checked-in reference tree and of the OPNET-side scripts, so the CLI
# works from any working directory inside a checkout.
set(NETLAB_VALIDATE_REFERENCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../validation/reference")
set(NETLAB_VALIDATE_TOOLS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../tools/opnet")
target_compile_definitions(netlab_validate PRIVATE
  NETLAB_VALIDATE_REFERENCE_DIR="${NETLAB_VALIDATE_REFERENCE_DIR}"
  NETLAB_VALIDATE_TOOLS_DIR="${NETLAB_VALIDATE_TOOLS_DIR}")

add_executable(netlab-validate src/main.cpp)
target_link_libraries(netlab-validate PRIVATE netlab_validate)
target_compile_definitions(netlab-validate PRIVATE
  NETLAB_VALIDATE_REFERENCE_DIR="${NETLAB_VALIDATE_REFERENCE_DIR}"
  NETLAB_VALIDATE_TOOLS_DIR="${NETLAB_VALIDATE_TOOLS_DIR}")

add_executable(netlab_validate_tests
  tests/test_stats.cpp
  tests/test_reference.cpp
  tests/test_opnet_export.cpp
  tests/test_cases.cpp
  tests/test_report.cpp
  tests/test_endtoend.cpp
  tests/test_vm.cpp)
target_include_directories(netlab_validate_tests PRIVATE tests)
target_compile_definitions(netlab_validate_tests PRIVATE
  NETLAB_VALIDATE_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
  NETLAB_VALIDATE_REFERENCE_DIR="${NETLAB_VALIDATE_REFERENCE_DIR}"
  NETLAB_VALIDATE_TOOLS_DIR="${NETLAB_VALIDATE_TOOLS_DIR}")
target_link_libraries(netlab_validate_tests PRIVATE netlab_validate Catch2::Catch2WithMain)
add_test(NAME netlab_validate_tests COMMAND netlab_validate_tests)

# The validation suite itself, as a test: every ready case over its full seed list against the
# checked-in reference numbers. This is the one that would notice a protocol regression, so it runs
# in ctest and not only by hand. Exit status 0 = every compared statistic passed.
#
# --require-pass pins how much evidence the run must produce. Without it the test could not fail
# when its own reference data goes missing: a renamed or deleted file under
# sim/validation/reference/, or a stale NETLAB_VALIDATE_REFERENCE in the environment, turns every
# comparison into 'no-reference', which is not a failure, and the suite would exit 0 having
# compared nothing at all. The number is the total of the ready cases' statistics:
#   ptp-link-throughput-delay 2 + mm1-queue 4 + aloha-bus-collisions 2 + eth-coax-bus-csmacd 4
#   + eth-switched-lan 6 = 18.
# Adding a ready case (or a statistic to one) means raising it, which is the point.
add_test(NAME netlab_validate_suite
  COMMAND netlab-validate run
          --reference-root "${NETLAB_VALIDATE_REFERENCE_DIR}"
          --work-dir "${CMAKE_CURRENT_BINARY_DIR}/suite-work"
          --json "${CMAKE_CURRENT_BINARY_DIR}/validation-report.json"
          --ci "${CMAKE_CURRENT_BINARY_DIR}/validation-report.ci"
          --require-pass 18)
# The server is shared by many agents, so the wall-clock budget is generous - but the figure has to
# be the measured one, because the next person adding a ten-seed, 100 s case needs to know how much
# of it is left. MEASURED 2026-12-10 on this machine, GCC 15 + ASan/UBSan:
#
#   this test alone, nothing else running                469 s
#   of which `netlab-validate run eth-switched-lan`      185 s  (10 seeds x 100 s, the dearest case)
#   inside a full `ctest -j4`, GCC 15,   three runs  590 s, 536 s, 452 s
#   inside a full `ctest -j4`, Clang 21, three runs  475 s, 347 s, 320 s
#
# Three runs each because this machine is shared with other agents and the figure moves with their
# load by a factor of about 1.5 - so the number to plan against is the largest seen, 590 s. The
# whole 2400 s budget is then about 4x it, and a second case of the switched LAN's size would still
# fit. The comment this replaced said "about 90 s", which was already ~5x wrong before
# eth-switched-lan was added to the suite.
set_tests_properties(netlab_validate_suite PROPERTIES TIMEOUT 2400)
