# The interface's rules, with no Qt in them. This library is in the ordinary build and the
# ordinary ctest run, and it builds and passes with Qt absent - which is the point of it: a
# defect in what an edit DOES can then never hide behind the widget that did it.
add_library(netlab_ui_core
  src/commands.cpp
  src/document.cpp)
target_include_directories(netlab_ui_core PUBLIC include)
target_link_libraries(netlab_ui_core PUBLIC netlab_model PRIVATE netlab_warnings)

add_executable(netlab_ui_core_tests
  tests/test_commands.cpp
  tests/test_document.cpp)
target_link_libraries(netlab_ui_core_tests PRIVATE netlab_ui_core netlab_warnings Catch2::Catch2WithMain)
add_test(NAME netlab_ui_core_tests COMMAND netlab_ui_core_tests)
