# The node model editor and the packet format editor: `netlab_ui_node`.
#
# Two editors in one library, the way `sim/ui/app/run` holds the run dialog and the results
# viewer: they are both about what is INSIDE the things the project canvas draws - the modules a
# node is made of, and the shape of the packets that travel between them - and they share the
# layout queries in `sim/ui/core` that work both of those geometries out from a model that
# carries no geometry at all (`sim/docs/ui-node.md` 3).
#
# Qt 6 Widgets only, dynamically linked against the system Qt (LGPL v3; see sim/CONTRACT.md). No
# Qt Charts, no QML, no Quick. Nothing here is depended on by sim/ui/core or by any module under
# sim/modules: the whole tree builds and passes with Qt absent, which is the default build.
#
# The headers are listed as sources so that AUTOMOC sees the Q_OBJECT classes in them: they live
# in a different directory from the sources that implement them, which is the one case AUTOMOC
# does not find by itself. Leave them out and the link fails on `vtable for ...`.
set(NETLAB_UI_NODE_HEADERS
  include/netlab/ui/node/field_stack.hpp
  include/netlab/ui/node/node_diagram.hpp
  include/netlab/ui/node/node_editor.hpp
  include/netlab/ui/node/packet_format_editor.hpp)

add_library(netlab_ui_node
  src/field_stack.cpp
  src/node_diagram.cpp
  src/node_editor.cpp
  src/packet_format_editor.cpp
  ${NETLAB_UI_NODE_HEADERS})
target_include_directories(netlab_ui_node PUBLIC include)
target_link_libraries(netlab_ui_node
  PUBLIC netlab_ui_frame netlab_ui_core netlab_model Qt6::Widgets
  PRIVATE netlab_warnings)
set_target_properties(netlab_ui_node PROPERTIES AUTOMOC ON)

# Headless, like every test under sim/ui/app: QT_QPA_PLATFORM=offscreen on the ctest test and
# defaulted in the binary, so running it by hand behaves the same way. A QApplication has to
# exist before the first widget, so the tests bring their own main() (Catch2::Catch2, not
# Catch2WithMain).
add_executable(netlab_ui_node_tests
  tests/test_main.cpp
  tests/test_node_editor.cpp
  tests/test_packet_editor.cpp
  tests/test_robustness.cpp
  tests/test_fidelity.cpp
  tests/test_cost.cpp
  tests/test_review_cost.cpp
  tests/node_fixture.hpp
  tests/qt_events.hpp)
target_include_directories(netlab_ui_node_tests PRIVATE tests)
target_link_libraries(netlab_ui_node_tests
  PRIVATE netlab_ui_node netlab_ui_frame netlab_ui_core netlab_model netlab_warnings Catch2::Catch2)
set_target_properties(netlab_ui_node_tests PROPERTIES AUTOMOC ON)
add_test(NAME netlab_ui_node_tests COMMAND netlab_ui_node_tests)
# The cost suite builds node models with a thousand modules in them and packet formats with a
# thousand fields, and `model::ModelBuilder::build()` validates each one. MEASURED by running
# the binary; the figures and the build they came from are in sim/docs/ui-node.md section 7.
set_tests_properties(netlab_ui_node_tests PROPERTIES
  ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
  TIMEOUT 300)
