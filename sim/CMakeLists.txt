cmake_minimum_required(VERSION 3.25)
project(netlab_sim VERSION 0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(NETLAB_SANITIZE "ASan+UBSan" ON)
option(NETLAB_TSAN "ThreadSanitizer (use with NETLAB_SANITIZE=OFF)" OFF)

add_library(netlab_warnings INTERFACE)
target_compile_options(netlab_warnings INTERFACE -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror)
if(NETLAB_TSAN)
  target_compile_options(netlab_warnings INTERFACE -fsanitize=thread -g)
  target_link_options(netlab_warnings INTERFACE -fsanitize=thread)
elseif(NETLAB_SANITIZE)
  target_compile_options(netlab_warnings INTERFACE -fsanitize=address,undefined -fno-omit-frame-pointer -g)
  target_link_options(netlab_warnings INTERFACE -fsanitize=address,undefined)
endif()

include(FetchContent)
FetchContent_Declare(Catch2 GIT_REPOSITORY https://github.com/catchorg/Catch2.git GIT_TAG v3.7.1)
FetchContent_MakeAvailable(Catch2)
enable_testing()

# Every directory modules/<name>/ with a CMakeLists.txt is auto-added (alphabetical).
# Convention: each module defines library `netlab_<name>` and test exe `netlab_<name>_tests`.
file(GLOB NETLAB_MODULES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}/modules ${CMAKE_CURRENT_SOURCE_DIR}/modules/*)
list(SORT NETLAB_MODULES)
foreach(m ${NETLAB_MODULES})
  if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/modules/${m}/CMakeLists.txt)
    add_subdirectory(modules/${m})
  endif()
endforeach()

# The desktop interface is a layer above the modules, not one of them, so it is added by name
# rather than swept up by the glob above: nothing under modules/ may depend on it, and it is the
# only part of the tree allowed to depend on anything outside the standard library.
add_subdirectory(ui)
