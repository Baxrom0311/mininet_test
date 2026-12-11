# The desktop interface. `core` holds the rules and never sees Qt; `app` is the Qt 6 Widgets
# layer and is built only when asked for, so the tree configures and passes on a machine with no
# Qt development packages installed.
add_subdirectory(core)

option(NETLAB_BUILD_UI "Build the Qt 6 desktop application (needs Qt 6 Widgets development files)" OFF)
if(NETLAB_BUILD_UI)
  if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/app/CMakeLists.txt)
    add_subdirectory(app)
  else()
    message(WARNING "NETLAB_BUILD_UI=ON but sim/ui/app is not written yet; building core only.")
  endif()
endif()
