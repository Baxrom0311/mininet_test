add_library(netlab_apps
  src/common.cpp
  src/dist.cpp
  src/config.cpp
  src/tpal.cpp
  src/clsvr.cpp
  src/profile.cpp
  src/std_apps.cpp
  src/http.cpp
  src/media.cpp
  src/traf_gen.cpp
  src/custom.cpp
  src/register.cpp)
target_include_directories(netlab_apps PUBLIC include)
target_link_libraries(netlab_apps PUBLIC netlab_core netlab_kernel netlab_packet netlab_rng netlab_results netlab_process netlab_warnings)

add_executable(netlab_apps_tests
  tests/test_config.cpp
  tests/test_tpal.cpp
  tests/test_profiles.cpp
  tests/test_std_apps.cpp
  tests/test_http.cpp
  tests/test_media.cpp
  tests/test_traf_gen.cpp
  tests/test_custom.cpp
  tests/test_regressions.cpp
  tests/test_determinism.cpp)
target_include_directories(netlab_apps_tests PRIVATE tests)
target_link_libraries(netlab_apps_tests PRIVATE netlab_apps Catch2::Catch2WithMain)
add_test(NAME netlab_apps_tests COMMAND netlab_apps_tests)
