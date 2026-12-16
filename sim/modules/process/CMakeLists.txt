add_library(netlab_process
  src/types.cpp
  src/attributes.cpp
  src/fsm.cpp
  src/generate.cpp
  src/compile.cpp
  src/json.cpp
  src/subqueue.cpp
  src/process.cpp
  src/module.cpp
  src/network.cpp
  src/kp.cpp
  src/coverage.cpp
  src/models.cpp)
target_include_directories(netlab_process PUBLIC include)
target_link_libraries(netlab_process PUBLIC netlab_core netlab_kernel netlab_packet netlab_rng netlab_results netlab_warnings)
# dlopen only (${CMAKE_DL_LIBS} is empty on a glibc that has folded libdl into libc, which is this
# one). A COMPILER is a runtime requirement of the authoring path and never a build-time one: this
# library builds and its whole suite runs on a machine that has none - the tests that need one
# skip themselves. See sim/docs/model-authoring.md section 3.3.
target_link_libraries(netlab_process PUBLIC ${CMAKE_DL_LIBS})

# The flags an artefact must carry to be loadable into a binary of THIS build: the standard,
# position independence and - the part that matters - the same sanitizers. A shared object built
# without the ASan the host carries is not checked by it, and one built with a different set can
# fail to load at all. They are read off `netlab_warnings`, which the root CMakeLists configures,
# rather than restated here, so that -DNETLAB_SANITIZE=OFF or -DNETLAB_TSAN=ON cannot leave the
# two disagreeing. The warning options themselves are deliberately NOT passed on: -Werror over an
# author's own code would turn a warning in their model into a refusal to run it.
set(NETLAB_MODEL_HOST_FLAGS "-std=c++23 -fPIC -Wall")
get_target_property(_netlab_warn_opts netlab_warnings INTERFACE_COMPILE_OPTIONS)
if(_netlab_warn_opts)
  foreach(o ${_netlab_warn_opts})
    if(o MATCHES "^-fsanitize" OR o STREQUAL "-fno-omit-frame-pointer" OR o STREQUAL "-g")
      string(APPEND NETLAB_MODEL_HOST_FLAGS " ${o}")
    endif()
  endforeach()
endif()
if(CMAKE_BUILD_TYPE STREQUAL "Debug" OR CMAKE_BUILD_TYPE STREQUAL "")
  string(APPEND NETLAB_MODEL_HOST_FLAGS " -O0")
else()
  string(APPEND NETLAB_MODEL_HOST_FLAGS " -O2")
endif()
set_source_files_properties(src/compile.cpp PROPERTIES COMPILE_DEFINITIONS
  "NETLAB_MODEL_HOST_FLAGS=\"${NETLAB_MODEL_HOST_FLAGS}\"")

# Prints the KP coverage table (sim/docs/process-kp-coverage.md is this output, checked by a test).
add_executable(netlab_process_kpcov src/kpcov_main.cpp)
target_link_libraries(netlab_process_kpcov PRIVATE netlab_process)

add_executable(netlab_process_tests
  tests/test_fsm.cpp
  tests/test_generate.cpp
  tests/test_compile.cpp
  tests/test_json.cpp
  tests/test_subqueue.cpp
  tests/test_streams.cpp
  tests/test_processes.cpp
  tests/test_kp.cpp
  tests/test_mm1.cpp
  tests/test_determinism.cpp
  tests/test_series_bounds.cpp
  tests/test_coverage.cpp)
target_include_directories(netlab_process_tests PRIVATE tests)
# The include path the emitted unit is compiled against, as this source tree has it. It is given
# to the TEST and not to the library: a shipped product gets it from NETLAB_MODEL_INCLUDE_PATH or
# from its caller, so no absolute path of this machine is baked into netlab_process.
set(NETLAB_MODEL_INCLUDE_DIRS "")
foreach(m core kernel packet rng results process)
  if(NOT NETLAB_MODEL_INCLUDE_DIRS STREQUAL "")
    string(APPEND NETLAB_MODEL_INCLUDE_DIRS ":")
  endif()
  string(APPEND NETLAB_MODEL_INCLUDE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/../${m}/include")
endforeach()
target_compile_definitions(netlab_process_tests PRIVATE
  NETLAB_PROCESS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
  NETLAB_SIM_DOCS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../docs"
  NETLAB_MODEL_TEST_INCLUDE_PATH="${NETLAB_MODEL_INCLUDE_DIRS}")
target_link_libraries(netlab_process_tests PRIVATE netlab_process Catch2::Catch2WithMain)
# -rdynamic: a binary that loads an authored model must export its own symbols, because the
# artefact calls back into `Process`, `Binder` and the KP layer, which live in the binary and not
# in any shared library. Without it dlopen fails on undefined symbols at load time. Every program
# that is to load authored models needs this, which is recorded in sim/docs/model-authoring.md.
set_target_properties(netlab_process_tests PROPERTIES ENABLE_EXPORTS ON)
add_test(NAME netlab_process_tests COMMAND netlab_process_tests)
