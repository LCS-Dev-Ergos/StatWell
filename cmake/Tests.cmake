find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)

function(statwell_test_executable target source library)
  add_executable(${target} "tests/${source}.cpp")
  statwell_configure_target(${target})
  target_link_libraries(${target} PRIVATE ${library})
endfunction()

function(statwell_internal_test target source library)
  statwell_test_executable(${target} ${source} ${library})
  target_include_directories(${target} PRIVATE src)
endfunction()

function(statwell_cli_test name)
  add_test(NAME ${name} COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/${name}.py" "$<TARGET_FILE:statwell>" ${ARGN})
endfunction()

add_test(NAME brand_icon COMMAND "${Python3_EXECUTABLE}"
  "${CMAKE_CURRENT_SOURCE_DIR}/tests/brand_icon.py"
  "${CMAKE_CURRENT_SOURCE_DIR}/assets/brand/statwell.icns")

foreach(metric battery cpu disk memory network)
  statwell_test_executable(${metric}_test ${metric} StatWell::statwell_core)
  add_test(NAME ${metric}_contract COMMAND ${metric}_test)
  statwell_cli_test(sample_${metric})
endforeach()

statwell_test_executable(packages_test packages StatWell::statwell_core)
add_test(NAME pacman_provider COMMAND packages_test pacman)
add_test(NAME homebrew_provider COMMAND packages_test homebrew)
statwell_cli_test(sample_packages)

statwell_internal_test(package_process_test package_process StatWell::statwell_core)
add_test(NAME package_process COMMAND package_process_test)
set_tests_properties(package_process PROPERTIES TIMEOUT 30)

foreach(contract snapshot_decode snapshot_store)
  statwell_internal_test(${contract}_test ${contract} statwell_protocol)
  add_test(NAME ${contract} COMMAND ${contract}_test)
endforeach()

foreach(contract daemon_packages provider_refresh)
  statwell_internal_test(${contract}_test ${contract} statwell_daemon)
  add_test(NAME ${contract} COMMAND ${contract}_test)
endforeach()
statwell_cli_test(daemon_provider_cli)
statwell_cli_test(refresh_cli)
set_tests_properties(daemon_packages daemon_provider_cli provider_refresh refresh_cli
  PROPERTIES TIMEOUT 30)
statwell_cli_test(cadence_cli)
statwell_cli_test(daemon_cli)
statwell_cli_test(cached_snapshot_cli)

statwell_internal_test(watch_state_test watch_state statwell_watch)
add_test(NAME watch_state COMMAND watch_state_test)
if(APPLE)
  statwell_internal_test(watch_mach_receiver watch_mach_receiver statwell_watch)
  statwell_cli_test(watch_cli "$<TARGET_FILE:watch_mach_receiver>")
else()
  statwell_cli_test(watch_cli)
endif()
set_tests_properties(watch_cli PROPERTIES TIMEOUT 45)

statwell_internal_test(snapshot_test oneshot_snapshot statwell_protocol)
add_test(NAME snapshot_contract COMMAND snapshot_test)
statwell_cli_test(snapshot_cli)

statwell_internal_test(sample_test sample StatWell::statwell_core)
add_test(NAME sample_contract COMMAND sample_test)
statwell_cli_test(sample_kv)
statwell_cli_test(sample_selection)
statwell_cli_test(sample_load)
