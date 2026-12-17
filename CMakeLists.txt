cmake_minimum_required(VERSION 3.24)
project(cachyos-setup VERSION 0.1.4 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(CS_STATIC_RUNTIME "Link libstdc++/libgcc statically" ON)

include(FetchContent)

# Always the header-only toml++: Arch's package is a shared library the
# binary would then need at runtime on machines that don't have it.
FetchContent_Declare(tomlplusplus
  URL https://github.com/marzer/tomlplusplus/archive/refs/tags/v3.4.0.tar.gz)
FetchContent_Declare(CLI11
  URL https://github.com/CLIUtils/CLI11/archive/refs/tags/v2.5.0.tar.gz
  FIND_PACKAGE_ARGS)

# FTXUI is always built statically so the binary has no runtime deps.
set(FTXUI_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(FTXUI_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(FTXUI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(FTXUI_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(ftxui
  URL https://github.com/ArthurSonzogni/FTXUI/archive/refs/tags/v6.1.9.tar.gz)

FetchContent_MakeAvailable(tomlplusplus CLI11 ftxui)

# Everything but main() lives in a static library shared by the binary and the tests.
add_library(cachyos-setup-core STATIC
  src/util.cpp
  src/config.cpp
  src/system.cpp
  src/firewall.cpp
  src/ui.cpp
  src/apply.cpp
  src/commands.cpp)
target_include_directories(cachyos-setup-core PUBLIC src)
target_compile_options(cachyos-setup-core PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(cachyos-setup-core PUBLIC
  tomlplusplus::tomlplusplus
  ftxui::component ftxui::dom ftxui::screen)

add_executable(cachyos-setup src/main.cpp)
target_compile_definitions(cachyos-setup PRIVATE CS_VERSION="${PROJECT_VERSION}")
target_compile_options(cachyos-setup PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(cachyos-setup PRIVATE cachyos-setup-core CLI11::CLI11)

if(CS_STATIC_RUNTIME)
  target_link_options(cachyos-setup PRIVATE -static-libstdc++ -static-libgcc)
endif()

option(CS_BUILD_TESTS "Build the unit and integration tests" ON)
if(CS_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

install(TARGETS cachyos-setup RUNTIME DESTINATION bin)
