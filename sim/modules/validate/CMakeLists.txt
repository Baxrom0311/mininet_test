# netlab_validate: the OPNET comparison harness (validation cases, statistics, reports).
add_library(netlab_validate
  src/reduction.cpp
  src/stats.cpp
  src/reference.cpp
  src/opnet_export.cpp
  src/opnet_rtable.cpp
  src/case.cpp
  src/cases.cpp
  src/case_tcp_transfer.cpp
  src/case_eth_coax_collisions.cpp
  src/case_eth_switched_lan.cpp
  src/case_ip_forward_chain.cpp
  src/case_udp_app_throughput.cpp
  src/udp_app_bridge.cpp
  src/case_rip_convergence.cpp
  src/case_ospf_convergence.cpp
  src/run_support.cpp
  src/runner.cpp
  src/report.cpp
  src/vm.cpp)
target_include_directories(netlab_validate PUBLIC include)
target_link_libraries(netlab_validate PUBLIC
  netlab_core netlab_kernel netlab_rng netlab_results netlab_model netlab_packet netlab_netmodel netlab_process
  netlab_ethernet netlab_ip netlab_tcp netlab_udp netlab_apps netlab_rip netlab_ospf netlab_netaddr
  netlab_warnings)
# The case files sit next to the sources and are included by name (case_ospf_convergence.hpp).
target_include_directories(netlab_validate PRIVATE src)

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
  tests/test_case_eth_coax_collisions.cpp
  tests/test_case_ip_forward_chain.cpp
  tests/test_udp_app_case.cpp
  tests/test_case_ospf_convergence.cpp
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
#   + tcp-transfer 8 + eth-switched-lan 6 + ip-forward-chain 7 + udp-app-throughput 9
#   + rip-convergence 72 + ospf-convergence 8 = 122.
# ospf-convergence contributes all 8 since its reference simulator capture of 2026-12-10: its
# three control-traffic numbers have no closed form (StatTarget::no_closed_form) and were
# no-reference - 5 of 8 - until opnet.ref existed.
# Adding a ready case (or a statistic to one) means raising it, which is the point.
# tcp-transfer contributes all 8 of its statistics since 2026-12-10: three of them have a closed
# form and five do not, and the five that do not are compared against the reference simulator's
# own captured numbers (`opnet.ref`), which is also why the case went from 3 to 8 rather than to 4.
#
# This number counts COMPARISONS, not independent evidence, and for tcp-transfer the two differ:
# `client.tcp|TCP.Traffic Received (bytes/sec)|sum-per-time` is reduced from the same samples as
# `client.tcp|TCP.Traffic Received (bytes)|sum` on both sides (both models write the byte count
# and then a 0.0 into the rate statistic), so it is identically the byte sum divided by the
# window length and cannot disagree unless the byte sum already does. Its eight comparisons are
# therefore six independent quantities: the 584008-byte stream (counted at both ends, which is
# the case's losslessness statement), the 405-segment count, the highest sequence number of that
# same series, the peak congestion window, the TCP-level duration and the response time. Raise
# the number when a statistic is added; do not read it as a count of independent agreements.
#
# THE CASES ARE NAMED on the command line rather than left implicit (which would run the whole
# catalogue): the cases listed there are the ones that AGREE with their reference. The list and
# the number are checked against each other by the gate itself - during the 2026-12-10 integration
# a case was raised in the number and left out of the list twice, and both times the run came back
# with the arithmetic short by exactly that case's statistics.
# `eth-coax-collisions` is deliberately not among them, because it does not agree and must not -
# it has a gate of its own below, on its exact disagreement. Naming the cases also means no case
# can join or leave this gate silently: adding one is a reviewer deciding what its expected
# outcome is, and raising the number by the statistics it contributes.
add_test(NAME netlab_validate_suite
  COMMAND netlab-validate run
          ptp-link-throughput-delay mm1-queue aloha-bus-collisions eth-coax-bus-csmacd
          eth-switched-lan ip-forward-chain tcp-transfer udp-app-throughput rip-convergence
          ospf-convergence
          --reference-root "${NETLAB_VALIDATE_REFERENCE_DIR}"
          --work-dir "${CMAKE_CURRENT_BINARY_DIR}/suite-work"
          --json "${CMAKE_CURRENT_BINARY_DIR}/validation-report.json"
          --ci "${CMAKE_CURRENT_BINARY_DIR}/validation-report.ci"
          # Of the 122, rip-convergence contributes 72 - the first case compared against the
          # reference simulator through two channels (probes and the OT routing-table report),
          # and 60 of its 72 are metrics in a forwarding table, read at three instants:
          # converged, mid-break with the poisoned routes still held, and final.
          --require-pass 122)

# `eth-coax-collisions` has its own gate, and it is still not a gate on success. The loaded coaxial
# case compares ten numbers against twenty runs of the reference simulator. Until 2026-12-10 four
# passed, one was inconclusive and five failed, because our stations collided 6.5 times less often
# than the reference's at the same offered load; that disagreement was the finding, it was
# independently audited (section 10 of sim/validation/cases/eth-coax-collisions.md), and it was
# then traced to a rule our deference process got wrong and FIXED in the ethernet module against
# IEEE 802.3 clause 4.2.3.2.1 rather than against the numbers below (issue E-V6 in
# sim/docs/ethernet.md). Six of the ten now pass and four are inconclusive: no comparison fails,
# and the four that remain are differences the case cannot resolve either way at twenty seeds -
# the two collision counts (-2.1 % and -1.9 %, both inside their bands), the loaded attempts per
# frame (-1.0 %) and the loaded frame delay (-10.3 %, the one real residual). They are written up
# in section 11 of the case notes as a narrowed open item.
#
# So this test does not demand success; it demands THAT EXACT OUTCOME, through the report's own
# summary line, which is byte-stable for a given result. Any movement - a fix that makes the four
# inconclusives pass, a regression that breaks one of the six passes, a band quietly widened -
# changes that line and fails the test, which is exactly what a gate on a known difference has to
# do. The case stays OUT of the suite gate above while any of its comparisons is unresolved: `run`
# exits 2 on an inconclusive verdict, so it could not join that gate even if someone wanted it to.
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
  PASS_REGULAR_EXPRESSION "summary: 6 pass, 0 fail, 4 inconclusive, 0 without reference, 0 error"
  # Raised from 2400 s on 2026-12-11, because the E-V6 fix made this case INTRINSICALLY more
  # expensive: our stations now collide at the reference's rate, and every collision adds a jam, a
  # backoff and a retransmission to simulate. MEASURED the same day, 20 seeds x 30 s, on a machine
  # carrying six other agents (load average 16 to 50) - this test, run on its own through ctest:
  #
  #   GCC 15 + ASan/UBSan    2364 s        Clang 21 + ASan/UBSan    1706 s
  #
  # and 3200 s for one standalone run at the top of that load range, against the 768 s this case
  # measured ALONE before the fix. It timed out at 2400 s under both compilers on the day of the
  # fix, which is what this figure replaces. 7200 s is about 3x the measured loaded figure; if it
  # is ever raised again, measure it rather than doubling it.
  TIMEOUT 7200)

# The server is shared by many agents, so the wall-clock budget is generous - but the figure has to
# be the measured one, because the next person adding a case needs to know how much of it is left.
# MEASURED 2026-12-10 after the ten cases were integrated, GCC 15 + ASan/UBSan, each run alone:
#
#   netlab_validate_suite, the ten agreeing cases over their full seed lists   572 s
#   netlab_validate_case_eth_coax_collisions, 20 seeds x 30 s of contention    768 s
#
# The figure moves with the other agents' load by a factor of about 1.5, so the number to plan
# against is about 1.5x those.
#
# MEASURED AGAIN 2026-12-11, with the E-V6 fix in and six other agents on the machine (load
# average 16 to 50), which is a worse case than the 1.5x above and the reason both figures below
# are so much larger: the suite took 2285 s under GCC and 1674 s under Clang on the worst run and
# 1456 s under GCC later the same night as the load fell - 2.5x to 4x the 572 s measured alone, so
# its own 2400 s budget has little left under a load like that - and the collisions case took
# 2364 s under GCC, 1706 s under Clang and 3200 s standalone, which is both the load and the fix
# (see its own TIMEOUT below). The suite's budget is left alone because nothing in the fix makes IT
# slower; if it starts timing out, that is the shared machine and not a regression. The earlier comment here recorded 469 s for a suite of five cases,
# of which `netlab-validate run eth-switched-lan` alone was 185 s - which is the rate to estimate
# a new ten-seed, 100 s case by. The 2400 s budget leaves the suite about 4x of headroom and the
# collisions gate about 3x; the comment this replaced said "about 90 s", which was ~5x wrong even
# before any of these cases existed.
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
