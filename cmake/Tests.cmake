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

function(statwell_cli_test module name)
  add_test(NAME ${name} COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/${module}/${name}.py" "$<TARGET_FILE:statwell>" ${ARGN})
endfunction()

add_test(NAME brand_icon COMMAND "${Python3_EXECUTABLE}"
  "${CMAKE_CURRENT_SOURCE_DIR}/tests/assets/brand_icon.py"
  "${CMAKE_CURRENT_SOURCE_DIR}/assets/brand/statwell.icns")

foreach(metric battery cpu disk memory network)
  statwell_test_executable(${metric}_test core/${metric} StatWell::statwell_core)
  add_test(NAME ${metric}_contract COMMAND ${metric}_test)
  statwell_cli_test(cli sample_${metric})
endforeach()
target_include_directories(network_test PRIVATE src)

statwell_test_executable(packages_test core/packages StatWell::statwell_core)
add_test(NAME pacman_provider COMMAND packages_test pacman)
add_test(NAME homebrew_provider COMMAND packages_test homebrew)
statwell_cli_test(cli sample_packages)

statwell_internal_test(package_process_test core/package_process StatWell::statwell_core)
add_test(NAME package_process COMMAND package_process_test)
set_tests_properties(package_process PROPERTIES TIMEOUT 30)

foreach(contract resume snapshot_decode snapshot_store)
  statwell_internal_test(${contract}_test protocol/${contract} statwell_protocol)
  add_test(NAME ${contract} COMMAND ${contract}_test)
endforeach()

foreach(contract daemon_packages provider_refresh)
  statwell_internal_test(${contract}_test daemon/${contract} statwell_daemon)
  add_test(NAME ${contract} COMMAND ${contract}_test)
endforeach()
statwell_cli_test(daemon daemon_provider_cli)
statwell_cli_test(daemon refresh_cli)
set_tests_properties(daemon_packages daemon_provider_cli provider_refresh refresh_cli
  PROPERTIES TIMEOUT 30)
statwell_cli_test(daemon cadence_cli)
statwell_cli_test(daemon daemon_cli)
statwell_cli_test(protocol cached_snapshot_cli)

# Supply the clock in the executable so the native clock object stays in the static archive.
add_executable(resume_fixture tests/daemon/resume_clock.cpp $<TARGET_OBJECTS:statwell>)
statwell_configure_target(resume_fixture)
target_include_directories(resume_fixture PRIVATE src)
target_link_libraries(resume_fixture PRIVATE statwell_daemon statwell_watch Threads::Threads)

statwell_internal_test(watch_state_test watch/watch_state statwell_watch)
add_test(NAME watch_state COMMAND watch_state_test)
if(APPLE)
  statwell_internal_test(watch_mach_receiver watch/watch_mach_receiver statwell_watch)
  set(resume_receiver "$<TARGET_FILE:watch_mach_receiver>")
  statwell_cli_test(watch watch_cli "${resume_receiver}")
else()
  statwell_cli_test(watch watch_cli)
endif()
add_test(NAME resume_cli COMMAND "${Python3_EXECUTABLE}"
  "${CMAKE_CURRENT_SOURCE_DIR}/tests/watch/resume_cli.py" "$<TARGET_FILE:resume_fixture>"
  ${resume_receiver})
set_tests_properties(watch_cli resume_cli PROPERTIES TIMEOUT 45)

statwell_internal_test(snapshot_test protocol/oneshot_snapshot statwell_protocol)
add_test(NAME snapshot_contract COMMAND snapshot_test)
statwell_cli_test(protocol snapshot_cli)

statwell_internal_test(sample_test core/sample StatWell::statwell_core)
add_test(NAME sample_contract COMMAND sample_test)
statwell_cli_test(cli sample_kv)
statwell_cli_test(cli sample_selection)
statwell_cli_test(cli sample_load)
