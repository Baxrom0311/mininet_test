# netlab_cli: the simulation driver and tooling ('netlab' executable).
#
# Plugin discovery
# ----------------
# A protocol module publishes its node/process/link models to the CLI without the CLI knowing
# about it: in its own CMakeLists.txt it appends one entry to a global property
#
#   set_property(GLOBAL APPEND PROPERTY NETLAB_CLI_PLUGINS "<target>:<register_function>")
#
# where <register_function> has the signature
#
#   void <register_function>(netlab::cli::Registry&);          // declared in netlab/cli/registry.hpp
#
# At the end of the top-level CMake directory (cmake_language(DEFER)) this file generates
# registrations.cpp calling every registered function in sorted order and links the named
# targets into netlab_cli. Sorting makes the registration order, and therefore every listing
# and every error message, independent of CMake's directory traversal.

# The registry alone, so a model-providing module can link it without depending on the driver
# (and without a library cycle). Plugins link netlab_cli_registry, never netlab_cli.
add_library(netlab_cli_registry src/registry.cpp src/builtins.cpp)
target_include_directories(netlab_cli_registry PUBLIC include)
target_link_libraries(netlab_cli_registry PUBLIC
  netlab_core netlab_model netlab_netmodel netlab_warnings)

add_library(netlab_cli
  src/args.cpp
  src/global_registry.cpp
  src/format.cpp
  src/json.cpp
  src/model_io.cpp
  src/run.cpp
  src/cmd_run.cpp
  src/cmd_batch.cpp
  src/cmd_stats.cpp
  src/cmd_model.cpp
  src/cmd_info.cpp
  src/commands.cpp)
target_include_directories(netlab_cli PUBLIC include)
target_link_libraries(netlab_cli PUBLIC
  netlab_cli_registry netlab_core netlab_model netlab_netmodel netlab_process netlab_results netlab_rng
  netlab_warnings
  PRIVATE netlab_model_json)

add_executable(netlab src/main.cpp)
target_link_libraries(netlab PRIVATE netlab_cli)

# ---- plugin registration list (generated at the end of configuration) ------------------------
set(NETLAB_CLI_GEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${NETLAB_CLI_GEN_DIR})
# A deferred call runs in the top-level directory scope, where this directory's variables are
# gone and its arguments are only expanded then, so the path travels as a global property.
set_property(GLOBAL PROPERTY NETLAB_CLI_GEN_DIR "${NETLAB_CLI_GEN_DIR}")

# Sugar for protocol modules; the raw set_property() form above works without the CLI module.
function(netlab_cli_plugin target fn)
  set_property(GLOBAL APPEND PROPERTY NETLAB_CLI_PLUGINS "${target}:${fn}")
endfunction()

function(netlab_cli_finalize)
  get_property(gen_dir GLOBAL PROPERTY NETLAB_CLI_GEN_DIR)
  get_property(plugins GLOBAL PROPERTY NETLAB_CLI_PLUGINS)
  if(plugins)
    list(REMOVE_DUPLICATES plugins)
    list(SORT plugins)
  endif()
  set(decls "")
  set(calls "")
  set(names "")
  foreach(p ${plugins})
    string(REPLACE ":" ";" parts "${p}")
    list(LENGTH parts n)
    if(NOT n EQUAL 2)
      message(FATAL_ERROR "NETLAB_CLI_PLUGINS entry '${p}' is not '<target>:<register_function>'")
    endif()
    list(GET parts 0 tgt)
    list(GET parts 1 fn)
    if(NOT TARGET ${tgt})
      message(FATAL_ERROR "NETLAB_CLI_PLUGINS names unknown target '${tgt}'")
    endif()
    string(APPEND decls "void ${fn}(netlab::cli::Registry&);\n")
    string(APPEND calls "    ::${fn}(r);\n")
    list(APPEND names ${tgt})
    target_link_libraries(netlab_cli PUBLIC ${tgt})
  endforeach()
  configure_file(${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/registrations.cpp.in
                 ${gen_dir}/registrations.cpp @ONLY)
  target_sources(netlab_cli PRIVATE ${gen_dir}/registrations.cpp)
  list(JOIN names " " names_txt)
  message(STATUS "netlab_cli plugins: ${names_txt}")
endfunction()

cmake_language(DEFER DIRECTORY ${CMAKE_SOURCE_DIR} CALL netlab_cli_finalize)

# A tiny in-tree plugin that exercises the discovery path end to end (see tests/plugin).
add_subdirectory(tests/plugin)

# ---- tests ------------------------------------------------------------------------------------
add_executable(netlab_cli_tests
  tests/test_args.cpp
  tests/test_format.cpp
  tests/test_json.cpp
  tests/test_registry.cpp
  tests/test_run.cpp
  tests/test_determinism.cpp
  tests/test_batch.cpp
  tests/test_stats.cpp
  tests/test_model_cmds.cpp
  tests/test_info.cpp
  tests/test_cli_e2e.cpp
  tests/test_hostile.cpp
  tests/test_docs.cpp
  tests/helpers.cpp)
# `src` as well: a few tests pin module-internal contracts (the sweep's exit code in seed
# order, the EINTR-safe child wait) that have no business in the public headers.
target_include_directories(netlab_cli_tests PRIVATE tests src)
target_compile_definitions(netlab_cli_tests PRIVATE
  NETLAB_CLI_EXE="$<TARGET_FILE:netlab>"
  NETLAB_CLI_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden"
  NETLAB_CLI_DOCS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../docs")
add_dependencies(netlab_cli_tests netlab)
target_link_libraries(netlab_cli_tests PRIVATE netlab_cli netlab_model_json netlab_cli_demo_plugin Catch2::Catch2WithMain)
add_test(NAME netlab_cli_tests COMMAND netlab_cli_tests)
