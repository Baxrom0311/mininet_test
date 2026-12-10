# netlab_validate: the OPNET comparison harness (validation cases, statistics, reports).
add_library(netlab_validate
  src/reduction.cpp
  src/stats.cpp
  src/reference.cpp
  src/opnet_export.cpp
  src/opnet_rtable.cpp
  src/case.cpp
  src/cases.cpp
  src/case_rip_convergence.cpp
  src/runner.cpp
  src/report.cpp
  src/vm.cpp)
target_include_directories(netlab_validate PUBLIC include)
target_link_libraries(netlab_validate PUBLIC
  netlab_core netlab_kernel netlab_rng netlab_results netlab_model netlab_packet netlab_netmodel netlab_process
  netlab_ethernet
  netlab_ip netlab_udp netlab_rip netlab_netaddr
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
  tests/test_opnet_rtable.cpp
  tests/test_cases.cpp
  tests/test_report.cpp
  tests/test_endtoend.cpp
  tests/test_vm.cpp)
target_include_directories(netlab_validate_tests PRIVATE tests src)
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
#   + rip-convergence 72 = 84.
# Adding a ready case (or a statistic to one) means raising it, which is the point.
add_test(NAME netlab_validate_suite
  COMMAND netlab-validate run
          --reference-root "${NETLAB_VALIDATE_REFERENCE_DIR}"
          --work-dir "${CMAKE_CURRENT_BINARY_DIR}/suite-work"
          --json "${CMAKE_CURRENT_BINARY_DIR}/validation-report.json"
          --ci "${CMAKE_CURRENT_BINARY_DIR}/validation-report.ci"
          # 84 = ptp-link-throughput-delay 2 + mm1-queue 4 + aloha-bus-collisions 2 +
          # eth-coax-bus-csmacd 4 + rip-convergence 72. The last is the first case compared
          # against the reference simulator through two channels (probes and the OT routing-table
          # report), and 60 of its 72 are metrics in a forwarding table, read at three instants:
          # converged, mid-break with the poisoned routes still held, and final.
          --require-pass 84)
# The server is shared by many agents, so the wall-clock budget is generous: the suite itself runs
# in about 90 s on an idle machine.
set_tests_properties(netlab_validate_suite PROPERTIES TIMEOUT 2400)

# A runner may publish a DERIVED value that its case deliberately does not compare -
# rip-convergence publishes the install time of the poisoned snapshot, which is the evidence for
# issue R-V2 in sim/docs/rip.md. For six weeks the case's own comment said that value could be
# read with `run-stats` and no CLI path printed it: cmd_run_stats walked the results directory,
# where a derived value by definition is not. This test is that claim, as a test.
add_test(NAME netlab_validate_run_stats_derived
  COMMAND netlab-validate run-stats rip-convergence --seed 1415
          --work-dir "${CMAKE_CURRENT_BINARY_DIR}/run-stats-work")
set_tests_properties(netlab_validate_run_stats_derived PROPERTIES
  # One line of the output, so no newline has to be matched: the key, its value and the marker
  # that says the case does not compare it all sit on the same line.
  PASS_REGULAR_EXPRESSION "RIP convergence time \\(poisoned\\).*not compared by this case"
  TIMEOUT 300)
