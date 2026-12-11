# The run dialog and the results viewer: `netlab_ui_run`.
#
# Qt 6 Widgets only, dynamically linked against the system Qt (LGPL v3; sim/CONTRACT.md). No Qt
# Charts: it is GPL v3 and this project may not take it, which is why the plot in here is a
# QWidget with a paintEvent.
#
# The two dependencies that are not the frame's are deliberate:
#   netlab_results  - the run-directory reader, which MAPS the vector files. No second parser of
#                     the results format exists anywhere in this tree and none is added here.
#   netlab_validate - `validate::reduce`, the reductions the validation harness uses, so that a
#                     number in this window and a number in a validation report are the same
#                     bits rather than two implementations of a mean. It brings the harness's own
#                     dependencies with it, which is the price of that guarantee.
#
# The headers are listed as sources so that AUTOMOC sees the Q_OBJECT classes in them: they live
# in a different directory from the sources that implement them, which is the one case AUTOMOC
# does not find by itself (leave them out and the link fails on `vtable for ...`).
set(NETLAB_UI_RUN_HEADERS
  include/netlab/ui/run/document_file.hpp
  include/netlab/ui/run/results_view.hpp
  include/netlab/ui/run/run_controller.hpp
  include/netlab/ui/run/run_dialog.hpp
  include/netlab/ui/run/run_editor.hpp
  include/netlab/ui/run/series.hpp
  include/netlab/ui/run/series_plot.hpp)

add_library(netlab_ui_run
  src/results_view.cpp
  src/run_controller.cpp
  src/run_dialog.cpp
  src/run_editor.cpp
  src/series.cpp
  src/series_plot.cpp
  ${NETLAB_UI_RUN_HEADERS})
target_include_directories(netlab_ui_run PUBLIC include)
target_link_libraries(netlab_ui_run
  PUBLIC netlab_ui_frame netlab_results netlab_validate
  PRIVATE netlab_warnings)
set_target_properties(netlab_ui_run PROPERTIES AUTOMOC ON)

# Headless, like every test under sim/ui/app: QT_QPA_PLATFORM=offscreen on the ctest test and
# defaulted in the binary. A QApplication has to exist before the first widget, so the tests
# bring their own main() (Catch2::Catch2, not Catch2WithMain).
add_executable(netlab_ui_run_tests
  tests/test_main.cpp
  tests/test_series.cpp
  tests/test_results_view.cpp
  tests/test_run_dialog.cpp
  tests/test_review_fidelity.cpp
  tests/test_cost.cpp
  tests/qt_events.hpp
  tests/run_fixture.hpp
  tests/cost_fixture.hpp)
target_include_directories(netlab_ui_run_tests PRIVATE tests)
target_link_libraries(netlab_ui_run_tests
  PRIVATE netlab_ui_run netlab_ui_core netlab_warnings Catch2::Catch2)
set_target_properties(netlab_ui_run_tests PROPERTIES AUTOMOC ON)
# The dialog starts a REAL simulation, exactly as the run driver's own tests do: the test needs
# the real `netlab` binary, and the library knows nothing about the CLI beyond the shape of its
# command line.
add_dependencies(netlab_ui_run_tests netlab)
target_compile_definitions(netlab_ui_run_tests PRIVATE NETLAB_UI_RUN_SIM_EXE="$<TARGET_FILE:netlab>")
add_test(NAME netlab_ui_run_tests COMMAND netlab_ui_run_tests)
set_tests_properties(netlab_ui_run_tests PROPERTIES
  ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
  # It starts the four real simulations it always did (one to the end, three cancelled) plus
  # four more for the cost suite's outlived-run and determinism cases, writes a
  # 2.5-million-sample results file, and builds about twenty campus-sized models for the cost
  # suite, the largest of them 4000 nodes. MEASURED, whole binary, by running it: 21 s in the
  # development build (unoptimised, ASan+UBSan) and 8 s at -O2 with the sanitizers off. Before
  # the cost suite was added it was 4.4 s and 0.9 s.
  #
  # The budget is far above both on purpose, and not by doubling a measurement: three of those
  # simulations are CHILD PROCESSES this test asks to stop, and each wait for one is bounded at
  # 60 s inside the test. A child that refuses to die turns into a failed assertion after a
  # minute rather than a killed test with no output, and 300 s leaves room for all of them on a
  # machine carrying other agents.
  TIMEOUT 300)
