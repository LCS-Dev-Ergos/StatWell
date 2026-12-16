cmake_minimum_required(VERSION 3.25)
project(StatWellConsumer LANGUAGES CXX)

set(CMAKE_DISABLE_FIND_PACKAGE_nlohmann_json ON)
find_package(StatWell CONFIG REQUIRED)
add_executable(consumer ../../core/battery.cpp)
target_link_libraries(consumer PRIVATE StatWell::statwell_core)

enable_testing()
add_test(NAME installed_core COMMAND consumer)
add_test(NAME installed_cli COMMAND StatWell::statwell --version)
set_tests_properties(installed_cli PROPERTIES PASS_REGULAR_EXPRESSION "statwell ${StatWell_VERSION}")
