# The project canvas: the network as icons and wires on a scrollable, zoomable sheet.
#
# Qt 6 Widgets only, dynamically linked against the system Qt (LGPL v3; see sim/CONTRACT.md). No
# Qt Charts, no QML, no Quick. Nothing here is depended on by sim/ui/core or by any module under
# sim/modules: the whole tree builds and passes with Qt absent, which is the default build.
#
# The headers are listed as sources so that AUTOMOC sees the Q_OBJECT classes in them: they live
# in a different directory from the sources that implement them, which is the one case AUTOMOC
# does not find by itself. Leave them out and the link fails on `vtable for ...`.
set(NETLAB_UI_CANVAS_HEADERS
  include/netlab/ui/canvas/canvas_editor.hpp
  include/netlab/ui/canvas/canvas_view.hpp)

add_library(netlab_ui_canvas
  src/canvas_editor.cpp
  src/canvas_view.cpp
  ${NETLAB_UI_CANVAS_HEADERS})
target_include_directories(netlab_ui_canvas PUBLIC include)
target_link_libraries(netlab_ui_canvas
  PUBLIC netlab_ui_frame netlab_ui_core netlab_model Qt6::Widgets
  PRIVATE netlab_warnings)
set_target_properties(netlab_ui_canvas PROPERTIES AUTOMOC ON)

# The tests need a QApplication before any widget exists, so they bring their own main() rather
# than Catch2's. They run with no display: QT_QPA_PLATFORM=offscreen is set on the test below and
# defaulted in the binary, so running it by hand behaves the same way.
add_executable(netlab_ui_canvas_tests
  tests/test_main.cpp
  tests/test_canvas.cpp
  tests/test_canvas_gestures.cpp
  tests/test_canvas_robustness.cpp
  tests/test_canvas_review_fidelity.cpp
  tests/test_canvas_cost.cpp
  tests/canvas_fixture.hpp)
target_link_libraries(netlab_ui_canvas_tests
  PRIVATE netlab_ui_canvas netlab_ui_frame netlab_ui_core netlab_warnings Catch2::Catch2)
set_target_properties(netlab_ui_canvas_tests PROPERTIES AUTOMOC ON)
add_test(NAME netlab_ui_canvas_tests COMMAND netlab_ui_canvas_tests)
set_tests_properties(netlab_ui_canvas_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
