# The Qt 6 Widgets layer. Built only with -DNETLAB_BUILD_UI=ON.
#
# Every directory here with a CMakeLists.txt is added automatically, the same convention the
# modules use, and for the same reason: an editor is one agent's work in one directory, and
# adding it must not mean editing a file someone else is editing.
#
# Each editor defines a library `netlab_ui_<name>` and, where it has tests, an executable
# `netlab_ui_<name>_tests` registered with add_test. Tests run headless - the project server has
# no display - by setting QT_QPA_PLATFORM=offscreen in the test's environment, which is verified
# to work with the Qt 6.10.2 installed here.
find_package(Qt6 REQUIRED COMPONENTS Widgets)
qt_standard_project_setup()

file(GLOB NETLAB_UI_PARTS RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/*)
list(SORT NETLAB_UI_PARTS)
foreach(p ${NETLAB_UI_PARTS})
  if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${p}/CMakeLists.txt)
    add_subdirectory(${p})
  endif()
endforeach()
