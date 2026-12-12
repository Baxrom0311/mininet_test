# The application frame: the window every editor plugs into, the editor interface they are
# written against, and the shared attribute inspector.
#
# Qt 6 Widgets only, dynamically linked against the system Qt (LGPL v3; see sim/CONTRACT.md).
# Nothing here is depended on by sim/ui/core or by any module under sim/modules: the arrow points
# one way, which is what lets the whole tree build and pass with Qt absent.
#
# The headers are listed as sources so that AUTOMOC sees the Q_OBJECT classes in them; they live
# in a different directory from the sources that implement them, which is the one case AUTOMOC
# does not find by itself.
set(NETLAB_UI_FRAME_HEADERS
  include/netlab/ui/frame/editor.hpp
  include/netlab/ui/frame/host.hpp
  include/netlab/ui/frame/inspector.hpp
  include/netlab/ui/frame/main_window.hpp
  include/netlab/ui/frame/outline.hpp
  include/netlab/ui/frame/selection.hpp)

add_library(netlab_ui_frame
  src/editor.cpp
  src/host.cpp
  src/inspector.cpp
  src/main_window.cpp
  src/outline.cpp
  src/selection.cpp
  ${NETLAB_UI_FRAME_HEADERS})
target_include_directories(netlab_ui_frame PUBLIC include)
target_link_libraries(netlab_ui_frame
  PUBLIC netlab_ui_core netlab_model Qt6::Widgets
  PRIVATE netlab_warnings)
set_target_properties(netlab_ui_frame PROPERTIES AUTOMOC ON)

# Something to run. The executable has no logic of its own: everything it does is reachable from
# the test suite without it.
# The editors it shows are named here and nowhere else: an editor is one directory's work, and
# the only shared lines it needs are this one and its `add_editor` in main.cpp. The arrow still
# points one way - `netlab_ui_frame` does not depend on any editor, and nothing in this directory
# includes one - so adding an editor to the application costs two lines and touches no editor but
# its own. `netlab_ui_canvas`, `netlab_ui_run`, `netlab_ui_node` and `netlab_ui_process` are
# defined in sibling
# directories that `sim/ui/app/CMakeLists.txt` adds beside this one; CMake resolves a target
# named before it is defined, so the directories stay independent of each other's order.
add_executable(netlab_studio src/main.cpp)
target_link_libraries(netlab_studio
  PRIVATE netlab_ui_frame netlab_ui_canvas netlab_ui_run netlab_ui_node netlab_ui_process
          netlab_warnings)
set_target_properties(netlab_studio PROPERTIES OUTPUT_NAME netlab-studio AUTOMOC ON)

# The tests need a QApplication before any widget exists, so they bring their own main() rather
# than Catch2's. They run with no display: QT_QPA_PLATFORM=offscreen is set on the test below.
add_executable(netlab_ui_frame_tests
  tests/test_main.cpp
  tests/test_frame.cpp
  tests/test_inspector.cpp
  tests/test_editor_contract.cpp
  tests/test_robustness.cpp
  tests/qt_strings.hpp)
target_link_libraries(netlab_ui_frame_tests
  PRIVATE netlab_ui_frame netlab_ui_core netlab_warnings Catch2::Catch2)
set_target_properties(netlab_ui_frame_tests PROPERTIES AUTOMOC ON)
add_test(NAME netlab_ui_frame_tests COMMAND netlab_ui_frame_tests)
set_tests_properties(netlab_ui_frame_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
