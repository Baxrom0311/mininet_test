# netlab_model: model/scenario file format (.nlm, FlatBuffers), builder, validator, loader, writer.
include(FetchContent)
option(NETLAB_USE_SYSTEM_FLATBUFFERS "Use find_package(Flatbuffers)+flatc from PATH instead of FetchContent" OFF)

if(NETLAB_USE_SYSTEM_FLATBUFFERS)
  find_package(Flatbuffers REQUIRED)
  find_program(NETLAB_FLATC flatc REQUIRED)
  set(NLM_FLATC ${NETLAB_FLATC})
  set(NLM_FLATC_DEP "")
  set(NLM_FB_INCLUDE ${Flatbuffers_INCLUDE_DIR})
  set(NLM_FB_LIB flatbuffers::flatbuffers)
else()
  set(FLATBUFFERS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(FLATBUFFERS_BUILD_FLATC ON CACHE BOOL "" FORCE)
  set(FLATBUFFERS_BUILD_FLATLIB ON CACHE BOOL "" FORCE)
  set(FLATBUFFERS_BUILD_FLATHASH OFF CACHE BOOL "" FORCE)
  set(FLATBUFFERS_BUILD_SHAREDLIB OFF CACHE BOOL "" FORCE)
  set(FLATBUFFERS_INSTALL OFF CACHE BOOL "" FORCE)
  set(FLATBUFFERS_STRICT_MODE OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(flatbuffers
    GIT_REPOSITORY https://github.com/google/flatbuffers.git
    GIT_TAG v24.3.25
    GIT_SHALLOW ON)
  FetchContent_MakeAvailable(flatbuffers)
  set(NLM_FLATC $<TARGET_FILE:flatc>)
  set(NLM_FLATC_DEP flatc)
  set(NLM_FB_INCLUDE ${flatbuffers_SOURCE_DIR}/include)
  set(NLM_FB_LIB flatbuffers)
endif()

set(NLM_GEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${NLM_GEN_DIR})
add_custom_command(
  OUTPUT ${NLM_GEN_DIR}/nlm_generated.h
  COMMAND ${NLM_FLATC} --cpp --scoped-enums --filename-suffix _generated -o ${NLM_GEN_DIR}
          ${CMAKE_CURRENT_SOURCE_DIR}/schema/nlm.fbs
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/schema/nlm.fbs ${NLM_FLATC_DEP}
  COMMENT "flatc: nlm.fbs")
add_custom_target(netlab_model_schema DEPENDS ${NLM_GEN_DIR}/nlm_generated.h)

add_library(netlab_model
  src/model.cpp src/validate.cpp src/loader.cpp src/writer.cpp src/builder.cpp)
add_dependencies(netlab_model netlab_model_schema)
target_include_directories(netlab_model PUBLIC include)
target_include_directories(netlab_model SYSTEM PRIVATE ${NLM_GEN_DIR} ${NLM_FB_INCLUDE})
# The loader is on the critical path for large topologies: keep it optimised even in the default
# (no CMAKE_BUILD_TYPE, sanitizers on) configuration so load-time budgets are meaningful.
target_compile_options(netlab_model PRIVATE $<$<NOT:$<CONFIG:Debug>>:-O2>)
target_link_libraries(netlab_model PUBLIC netlab_core netlab_warnings PRIVATE ${NLM_FB_LIB})

# --- CLI tools: the only place nlohmann/json is used (never linked into netlab_model) ----
set(JSON_BuildTests OFF CACHE INTERNAL "")
set(JSON_Install OFF CACHE INTERNAL "")
FetchContent_Declare(nlohmann_json
  GIT_REPOSITORY https://github.com/nlohmann/json.git
  GIT_TAG v3.11.3
  GIT_SHALLOW ON)
FetchContent_MakeAvailable(nlohmann_json)

add_library(netlab_model_json STATIC tools/json_codec.cpp)
target_include_directories(netlab_model_json PUBLIC tools)
target_link_libraries(netlab_model_json PUBLIC netlab_model PRIVATE nlohmann_json::nlohmann_json)
add_executable(nlmdump tools/nlmdump.cpp)
target_link_libraries(nlmdump PRIVATE netlab_model_json)
add_executable(nlmpack tools/nlmpack.cpp)
target_link_libraries(nlmpack PRIVATE netlab_model_json)

# --- tests ---------------------------------------------------------------------------------
add_executable(netlab_model_tests
  tests/test_helpers.cpp tests/test_roundtrip.cpp tests/test_validate.cpp
  tests/test_hostile.cpp tests/test_scale.cpp tests/test_json.cpp tests/test_adversarial.cpp)
target_include_directories(netlab_model_tests PRIVATE tests)
target_compile_definitions(netlab_model_tests PRIVATE NLM_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
target_include_directories(netlab_model_tests SYSTEM PRIVATE ${NLM_GEN_DIR} ${NLM_FB_INCLUDE})  # hostile tests craft buffers
target_link_libraries(netlab_model_tests PRIVATE netlab_model_json Catch2::Catch2WithMain)
add_test(NAME netlab_model_tests COMMAND netlab_model_tests)

add_test(NAME netlab_model_cli_roundtrip
  COMMAND ${CMAKE_COMMAND}
    -DNLMPACK=$<TARGET_FILE:nlmpack> -DNLMDUMP=$<TARGET_FILE:nlmdump>
    -DSAMPLE=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/sample.json
    -DWORK=${CMAKE_CURRENT_BINARY_DIR}/cli_rt
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/cli_roundtrip.cmake)
