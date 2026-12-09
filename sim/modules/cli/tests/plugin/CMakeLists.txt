# A stand-in protocol module: it registers models with the CLI exactly the way a real protocol
# module does (link netlab_cli_registry, append one entry to NETLAB_CLI_PLUGINS), and nothing in
# the CLI mentions it. If the discovery mechanism in sim/modules/cli/CMakeLists.txt breaks,
# netlab_cli_tests notices (test_registry.cpp).
add_library(netlab_cli_demo_plugin demo_plugin.cpp)
target_link_libraries(netlab_cli_demo_plugin PUBLIC netlab_cli_registry)

set_property(GLOBAL APPEND PROPERTY NETLAB_CLI_PLUGINS
             "netlab_cli_demo_plugin:netlab_register_cli_demo")
