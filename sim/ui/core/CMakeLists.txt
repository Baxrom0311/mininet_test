# The interface's rules, with no Qt in them. This library is in the ordinary build and the
# ordinary ctest run, and it builds and passes with Qt absent - which is the point of it: a
# defect in what an edit DOES can then never hide behind the widget that did it.
add_library(netlab_ui_core
  src/commands.cpp
  src/definition_commands.cpp
  src/document.cpp
  src/fsm_codec.cpp
  src/fsm_commands.cpp
  src/fsm_layout.cpp
  src/node_layout.cpp
  src/node_model_commands.cpp
  src/packet_commands.cpp
  src/palette.cpp
  src/run_driver.cpp
  src/scenario_commands.cpp
  src/selection.cpp)
target_include_directories(netlab_ui_core PUBLIC include)
# `netlab_process` is public because the FSM commands and the state-table codec speak in
# `process::FsmDef`: the editor edits the engine's own table, not a copy of it with a different
# shape. Nothing here links the kernel or a protocol module.
target_link_libraries(netlab_ui_core PUBLIC netlab_model netlab_process PRIVATE netlab_warnings)

add_executable(netlab_ui_core_tests
  tests/test_commands.cpp
  tests/test_definition_commands.cpp
  tests/test_document.cpp
  tests/test_fsm_codec.cpp
  tests/test_fsm_commands.cpp
  tests/test_fsm_layout.cpp
  tests/test_hostile.cpp
  tests/test_lifetime.cpp
  tests/test_node_layout.cpp
  tests/test_node_model_commands.cpp
  tests/test_packet_commands.cpp
  tests/test_palette.cpp
  tests/test_review_fidelity.cpp
  tests/test_run_driver.cpp
  tests/test_scale.cpp
  tests/test_scenario_commands.cpp
  tests/test_selection.cpp)
target_link_libraries(netlab_ui_core_tests PRIVATE netlab_ui_core netlab_warnings Catch2::Catch2WithMain)
# The run driver starts a REAL simulation, so the test needs the real binary and the model
# format's writer. This is a test-only dependency on another part of the tree: the library
# itself knows nothing about the CLI beyond the shape of its command line.
add_dependencies(netlab_ui_core_tests netlab)
target_compile_definitions(netlab_ui_core_tests PRIVATE NETLAB_UI_SIM_EXE="$<TARGET_FILE:netlab>")
add_test(NAME netlab_ui_core_tests COMMAND netlab_ui_core_tests)
