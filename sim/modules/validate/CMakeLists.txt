# netlab_validate: the OPNET comparison harness (validation cases, statistics, reports).
add_library(netlab_validate
  src/reduction.cpp
  src/stats.cpp
  src/reference.cpp
  src/opnet_export.cpp
  src/case.cpp
  src/cases.cpp
  src/case_eth_coax_collisions.cpp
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
  tests/test_case_eth_coax_collisions.cpp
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
#   ptp-link-throughput-delay 2 + mm1-queue 4 + aloha-bus-collisions 2 + eth-coax-bus-csmacd 4 = 12.
# Adding a ready case (or a statistic to one) means raising it, which is the point.
# The four cases that agree with their reference. `eth-coax-collisions` is NOT in this list and is
# named explicitly below, because it does not agree and must not: see the comment on its own test.
# Naming the cases rather than running the whole catalogue also means a new case cannot join this
# gate by accident, without a reviewer deciding what its expected outcome is.
add_test(NAME netlab_validate_suite
  COMMAND netlab-validate run
          ptp-link-throughput-delay mm1-queue aloha-bus-collisions eth-coax-bus-csmacd
          ip-forward-chain tcp-transfer
          --reference-root "${NETLAB_VALIDATE_REFERENCE_DIR}"
          --work-dir "${CMAKE_CURRENT_BINARY_DIR}/suite-work"
          --json "${CMAKE_CURRENT_BINARY_DIR}/validation-report.json"
          --ci "${CMAKE_CURRENT_BINARY_DIR}/validation-report.ci"
          --require-pass 12)

# `eth-coax-collisions` has its own gate, and it is a gate on a DISAGREEMENT. The loaded coaxial
# case compares ten numbers against twenty runs of the reference simulator: four of them pass, one
# is inconclusive and five fail, because our stations collide 6.5 times less often than the
# reference's at the same offered load (issue E-V6 in sim/docs/ethernet.md). That is the finding,
# not a regression, and it is deliberately not fixed - fixing a model so that a comparison looks
# better is what this harness exists to prevent.
#
# So this test does not demand success; it demands THAT EXACT OUTCOME, through the report's own
# summary line, which is byte-stable for a given result. Any movement - a fix that makes the five
# failures pass, a regression that breaks one of the four passes, a band quietly widened - changes
# that line and fails the test, which is exactly what a gate on a known disagreement has to do.
# The expected line is updated by hand, with the case notes, by whoever changes the behaviour.
#
# PASS_REGULAR_EXPRESSION is what makes the exit status (1, because comparisons failed) irrelevant
# here: ctest judges the output instead.
add_test(NAME netlab_validate_case_eth_coax_collisions
  COMMAND netlab-validate run eth-coax-collisions
          --reference-root "${NETLAB_VALIDATE_REFERENCE_DIR}"
          --work-dir "${CMAKE_CURRENT_BINARY_DIR}/collisions-work"
          --json "${CMAKE_CURRENT_BINARY_DIR}/collisions-report.json")
set_tests_properties(netlab_validate_case_eth_coax_collisions PROPERTIES
  PASS_REGULAR_EXPRESSION "summary: 4 pass, 5 fail, 1 inconclusive, 0 without reference, 0 error"
  TIMEOUT 2400)

# The server is shared by many agents, so the wall-clock budget is generous: the suite itself runs
# in about 90 s on an idle machine.
set_tests_properties(netlab_validate_suite PROPERTIES TIMEOUT 2400)
