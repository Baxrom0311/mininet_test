add_library(netlab_rng src/generator.cpp src/distributions.cpp src/pdf_spec.cpp)
target_include_directories(netlab_rng PUBLIC include)
target_link_libraries(netlab_rng PUBLIC netlab_core netlab_warnings)

add_executable(netlab_rng_tests tests/test_generator.cpp tests/test_distributions.cpp tests/test_pdf_spec.cpp tests/test_adversarial.cpp)
target_link_libraries(netlab_rng_tests PRIVATE netlab_rng Catch2::Catch2WithMain)
add_test(NAME netlab_rng_tests COMMAND netlab_rng_tests)
