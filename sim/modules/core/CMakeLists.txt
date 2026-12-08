add_library(netlab_core src/time.cpp)
target_include_directories(netlab_core PUBLIC include)
target_link_libraries(netlab_core PUBLIC netlab_warnings)

add_executable(netlab_core_tests tests/test_time.cpp)
target_link_libraries(netlab_core_tests PRIVATE netlab_core Catch2::Catch2WithMain)
add_test(NAME netlab_core_tests COMMAND netlab_core_tests)
