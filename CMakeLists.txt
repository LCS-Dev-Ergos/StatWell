# ============================================================================ #
# ----------------------- StatWell Build Configuration ----------------------- #
# ============================================================================ #
#
# Build the C++23 probe library and command-line tool for macOS and Linux.
# Configure with cmake --preset debug and run cmake --build --preset debug.
#
# ============================================================================ #

cmake_minimum_required(VERSION 3.25)
project(StatWell VERSION 0.2.0 LANGUAGES CXX)

# ---------------------------- Build Requirements ---------------------------- #

if(NOT CMAKE_SYSTEM_NAME MATCHES "^(Darwin|Linux)$")
  message(FATAL_ERROR "StatWell requires macOS or Linux")
endif()

if(PROJECT_IS_TOP_LEVEL)
  set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
endif()
find_package(Threads REQUIRED)
include(cmake/Requirements.cmake)
include(cmake/Sanitizers.cmake)
include(cmake/Json.cmake)

function(statwell_configure_target target)
  set_target_properties(${target} PROPERTIES CXX_EXTENSIONS OFF)
  target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
  if(NOT STATWELL_SANITIZER STREQUAL "none")
    target_compile_options(${target} PRIVATE "${statwell_sanitize_flag}" -fno-omit-frame-pointer)
    # Consumers of instrumented static libraries must also link the runtime.
    target_link_options(${target} PUBLIC "${statwell_sanitize_flag}")
  endif()
endfunction()

# ------------------------------- Core Library ------------------------------- #

add_library(statwell_core STATIC
  src/core/battery.cpp
  src/core/cpu.cpp
  src/core/disk.cpp
  src/core/load.cpp
  src/core/memory.cpp
  src/core/network.cpp
  src/core/packages.cpp
  src/core/package_process.cpp
  src/core/sample.cpp)
add_library(StatWell::statwell_core ALIAS statwell_core)
statwell_configure_target(statwell_core)
target_sources(statwell_core PUBLIC FILE_SET HEADERS BASE_DIRS include FILES
  include/statwell/battery.hpp
  include/statwell/cpu.hpp
  include/statwell/disk.hpp
  include/statwell/load.hpp
  include/statwell/memory.hpp
  include/statwell/network.hpp
  include/statwell/packages.hpp
  include/statwell/result.hpp
  include/statwell/sample.hpp)
target_compile_features(statwell_core PUBLIC cxx_std_23)
target_link_libraries(statwell_core PRIVATE
  Threads::Threads
  "$<BUILD_INTERFACE:nlohmann_json::nlohmann_json>")
if(APPLE)
  target_link_libraries(statwell_core PRIVATE "-framework CoreFoundation" "-framework IOKit")
endif()

# ---------------------------- Internal Libraries ---------------------------- #

add_library(statwell_protocol STATIC
  src/protocol/resume.cpp
  src/protocol/runtime_directory.cpp
  src/protocol/snapshot.cpp
  src/protocol/snapshot_decode.cpp
  src/protocol/snapshot_store.cpp)
statwell_configure_target(statwell_protocol)
target_link_libraries(statwell_protocol
  PUBLIC StatWell::statwell_core
  PRIVATE nlohmann_json::nlohmann_json)

add_library(statwell_daemon STATIC
  src/daemon/daemon.cpp
  src/daemon/daemon_packages.cpp
  src/daemon/provider_refresh.cpp)
statwell_configure_target(statwell_daemon)
target_include_directories(statwell_daemon PRIVATE src)
target_link_libraries(statwell_daemon PUBLIC statwell_protocol PRIVATE Threads::Threads)

add_library(statwell_watch STATIC
  src/watch/sketchybar_mach.cpp
  src/watch/snapshot_wait.cpp
  src/watch/watch_state.cpp)
statwell_configure_target(statwell_watch)
target_include_directories(statwell_watch PRIVATE src)
target_link_libraries(statwell_watch PUBLIC statwell_protocol)

# -------------------------- Command-Line Interface -------------------------- #

add_executable(statwell
  src/cli/main.cpp
  src/cli/sample_cli.cpp
  src/cli/sample_output.cpp
  src/cli/watch.cpp)
statwell_configure_target(statwell)
target_include_directories(statwell PRIVATE src)
target_compile_definitions(statwell PRIVATE STATWELL_VERSION="${PROJECT_VERSION}")
target_link_libraries(statwell PRIVATE statwell_daemon statwell_watch Threads::Threads)

if(PROJECT_IS_TOP_LEVEL)
  include(cmake/Install.cmake)
endif()

# ---------------------------------- Tests ----------------------------------- #

if(PROJECT_IS_TOP_LEVEL)
  include(CTest)
else()
  option(STATWELL_BUILD_TESTS "Include StatWell tests in the parent CTest suite" OFF)
endif()

if(BUILD_TESTING AND (PROJECT_IS_TOP_LEVEL OR STATWELL_BUILD_TESTS))
  include(cmake/Tests.cmake)
endif()
