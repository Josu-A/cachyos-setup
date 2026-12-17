FetchContent_Declare(doctest
  URL https://github.com/doctest/doctest/archive/refs/tags/v2.4.12.tar.gz)
FetchContent_MakeAvailable(doctest)
include(${doctest_SOURCE_DIR}/scripts/cmake/doctest.cmake)

# Unit tests: the pure logic, linked against the same library as the binary.
add_executable(unit-tests
  main.cpp
  test_util.cpp
  test_config.cpp
  test_toml_edit.cpp
  test_firewall.cpp
  test_hardware.cpp
  test_extras.cpp)
target_link_libraries(unit-tests PRIVATE cachyos-setup-core doctest::doctest)
target_compile_options(unit-tests PRIVATE -Wall -Wextra)
target_compile_definitions(unit-tests PRIVATE CS_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
doctest_discover_tests(unit-tests TEST_PREFIX "unit: ")

# Integration tests: run the real binary against throwaway repos and a throwaway HOME.
add_executable(integration-tests
  main.cpp
  test_cli.cpp)
target_link_libraries(integration-tests PRIVATE cachyos-setup-core doctest::doctest)
target_compile_options(integration-tests PRIVATE -Wall -Wextra)
target_compile_definitions(integration-tests PRIVATE
  CS_BINARY="$<TARGET_FILE:cachyos-setup>"
  CS_VERSION="${PROJECT_VERSION}")
add_dependencies(integration-tests cachyos-setup)
doctest_discover_tests(integration-tests TEST_PREFIX "cli: ")
