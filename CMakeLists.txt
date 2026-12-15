cmake_minimum_required(VERSION 3.25)
project(StatWell VERSION 0.1.0 LANGUAGES CXX)

if(NOT CMAKE_SYSTEM_NAME MATCHES "^(Darwin|Linux)$")
  message(FATAL_ERROR "StatWell requires macOS or Linux")
endif()

set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
find_package(Threads REQUIRED)
try_compile(STATWELL_HAS_REQUIRED_LIBRARY
  SOURCE_FROM_CONTENT requirements.cpp [[
    #include <expected>
    #include <stop_token>
    #include <thread>

    int main() {
      std::jthread worker([](std::stop_token) {});
      worker.request_stop();
      auto result = std::expected<int, int>{0}
          .and_then([](int n) { return std::expected<int, int>{n}; })
          .transform([](int n) { return n; });
      return *result;
    }
  ]]
  NO_CACHE
  CXX_STANDARD 23
  CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF
  LINK_LIBRARIES Threads::Threads
  OUTPUT_VARIABLE STATWELL_LIBRARY_LOG)
if(NOT STATWELL_HAS_REQUIRED_LIBRARY)
  message(FATAL_ERROR
    "StatWell requires C++23 with std::expected::and_then, std::expected::transform, "
    "std::jthread and std::stop_token. Check the compiler and standard library.\n"
    "${STATWELL_LIBRARY_LOG}")
endif()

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
target_link_libraries(statwell_core PRIVATE Threads::Threads)
add_library(StatWell::statwell_core ALIAS statwell_core)
target_include_directories(statwell_core PUBLIC include)
target_compile_features(statwell_core PUBLIC cxx_std_23)
if(APPLE)
  target_link_libraries(statwell_core PRIVATE "-framework CoreFoundation" "-framework IOKit")
endif()
include(cmake/Json.cmake)
target_link_libraries(statwell_core PRIVATE "$<BUILD_INTERFACE:nlohmann_json::nlohmann_json>")
add_library(statwell_protocol STATIC
  src/protocol/runtime_directory.cpp
  src/protocol/snapshot.cpp
  src/protocol/snapshot_decode.cpp
  src/protocol/snapshot_store.cpp)
target_link_libraries(statwell_protocol PUBLIC StatWell::statwell_core PRIVATE nlohmann_json::nlohmann_json)
add_library(statwell_daemon STATIC src/daemon/daemon.cpp src/daemon/daemon_packages.cpp src/daemon/provider_refresh.cpp)
target_include_directories(statwell_daemon PRIVATE src)
target_link_libraries(statwell_daemon PUBLIC statwell_protocol PRIVATE Threads::Threads)
add_library(statwell_watch STATIC src/watch/sketchybar_mach.cpp src/watch/watch_state.cpp)
target_include_directories(statwell_watch PRIVATE src)
target_link_libraries(statwell_watch PUBLIC statwell_protocol)
add_executable(statwell src/cli/main.cpp src/cli/sample_cli.cpp src/cli/sample_output.cpp src/cli/watch.cpp)
target_include_directories(statwell PRIVATE src)
target_compile_definitions(statwell PRIVATE STATWELL_VERSION="${PROJECT_VERSION}")
target_link_libraries(statwell PRIVATE statwell_daemon statwell_watch Threads::Threads)
foreach(target statwell_core statwell_protocol statwell_daemon statwell_watch statwell)
  target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
endforeach()

include(CTest)
if(BUILD_TESTING)
  find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
  add_test(NAME brand_icon COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/brand_icon.py" "${CMAKE_CURRENT_SOURCE_DIR}/assets/brand/statwell.icns")
  foreach(metric battery cpu disk memory network)
    add_executable(${metric}_test tests/${metric}.cpp)
    target_link_libraries(${metric}_test PRIVATE StatWell::statwell_core)
    target_compile_options(${metric}_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
    add_test(NAME ${metric}_contract COMMAND ${metric}_test)
    add_test(NAME sample_${metric} COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/sample_${metric}.py" "$<TARGET_FILE:statwell>")
  endforeach()
  add_executable(packages_test tests/packages.cpp)
  target_link_libraries(packages_test PRIVATE StatWell::statwell_core)
  target_compile_options(packages_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME pacman_provider COMMAND packages_test pacman)
  add_test(NAME homebrew_provider COMMAND packages_test homebrew)
  add_test(NAME sample_packages COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/sample_packages.py" "$<TARGET_FILE:statwell>")
  add_executable(package_process_test tests/package_process.cpp)
  target_include_directories(package_process_test PRIVATE src)
  target_link_libraries(package_process_test PRIVATE StatWell::statwell_core)
  target_compile_options(package_process_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME package_process COMMAND package_process_test)
  set_tests_properties(package_process PROPERTIES TIMEOUT 30)
  foreach(contract snapshot_decode snapshot_store)
    add_executable(${contract}_test tests/${contract}.cpp)
    target_include_directories(${contract}_test PRIVATE src)
    target_link_libraries(${contract}_test PRIVATE statwell_protocol)
    target_compile_options(${contract}_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
    add_test(NAME ${contract} COMMAND ${contract}_test)
  endforeach()
  foreach(contract daemon_packages provider_refresh)
    add_executable(${contract}_test tests/${contract}.cpp)
    target_include_directories(${contract}_test PRIVATE src)
    target_link_libraries(${contract}_test PRIVATE statwell_daemon)
    target_compile_options(${contract}_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
    add_test(NAME ${contract} COMMAND ${contract}_test)
  endforeach()
  add_test(NAME daemon_provider_cli COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/daemon_provider_cli.py" "$<TARGET_FILE:statwell>")
  add_test(NAME refresh_cli COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/refresh_cli.py" "$<TARGET_FILE:statwell>")
  set_tests_properties(daemon_packages daemon_provider_cli provider_refresh refresh_cli PROPERTIES TIMEOUT 30)
  add_test(NAME cadence_cli COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/cadence_cli.py" "$<TARGET_FILE:statwell>")
  add_test(NAME daemon_cli COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/daemon_cli.py" "$<TARGET_FILE:statwell>")
  add_test(NAME cached_snapshot_cli COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/cached_snapshot_cli.py" "$<TARGET_FILE:statwell>")
  add_executable(watch_state_test tests/watch_state.cpp)
  target_include_directories(watch_state_test PRIVATE src)
  target_link_libraries(watch_state_test PRIVATE statwell_watch)
  target_compile_options(watch_state_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME watch_state COMMAND watch_state_test)
  if(APPLE)
    add_executable(watch_mach_receiver tests/watch_mach_receiver.cpp)
    target_include_directories(watch_mach_receiver PRIVATE src)
    target_link_libraries(watch_mach_receiver PRIVATE statwell_watch)
    target_compile_options(watch_mach_receiver PRIVATE -Wall -Wextra -Wpedantic -Werror)
    add_test(NAME watch_cli COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/watch_cli.py" "$<TARGET_FILE:statwell>" "$<TARGET_FILE:watch_mach_receiver>")
  else()
    add_test(NAME watch_cli COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/watch_cli.py" "$<TARGET_FILE:statwell>")
  endif()
  set_tests_properties(watch_cli PROPERTIES TIMEOUT 45)
  add_executable(snapshot_test tests/oneshot_snapshot.cpp)
  target_include_directories(snapshot_test PRIVATE src)
  target_link_libraries(snapshot_test PRIVATE statwell_protocol)
  target_compile_options(snapshot_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME snapshot_contract COMMAND snapshot_test)
  add_test(NAME snapshot_cli COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/snapshot_cli.py" "$<TARGET_FILE:statwell>")
  add_executable(sample_test tests/sample.cpp)
  target_include_directories(sample_test PRIVATE src)
  target_compile_options(sample_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  target_link_libraries(sample_test PRIVATE StatWell::statwell_core)
  add_test(NAME sample_contract COMMAND sample_test)
  add_test(NAME sample_kv COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/sample_kv.py" "$<TARGET_FILE:statwell>")
  add_test(NAME sample_selection COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/sample_selection.py" "$<TARGET_FILE:statwell>")
  add_test(NAME sample_load COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/sample_load.py" "$<TARGET_FILE:statwell>")
endif()
