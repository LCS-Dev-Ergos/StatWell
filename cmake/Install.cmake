include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

install(TARGETS statwell statwell_core EXPORT StatWellTargets
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
  ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  FILE_SET HEADERS DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
install(FILES LICENSE Third-Party-Notices.txt
  DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/StatWell")

set(statwell_package_dir "${CMAKE_INSTALL_LIBDIR}/cmake/StatWell")
install(EXPORT StatWellTargets NAMESPACE StatWell:: DESTINATION "${statwell_package_dir}")
configure_package_config_file(cmake/StatWellConfig.cmake.in
  "${CMAKE_CURRENT_BINARY_DIR}/StatWellConfig.cmake"
  INSTALL_DESTINATION "${statwell_package_dir}")
write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/StatWellConfigVersion.cmake"
  COMPATIBILITY SameMajorVersion)
install(FILES
  "${CMAKE_CURRENT_BINARY_DIR}/StatWellConfig.cmake"
  "${CMAKE_CURRENT_BINARY_DIR}/StatWellConfigVersion.cmake"
  DESTINATION "${statwell_package_dir}")

if(APPLE)
  set(statwell_service dev.lcs.statwell.plist)
  install(FILES assets/brand/statwell.icns DESTINATION "${CMAKE_INSTALL_DATADIR}/statwell")
else()
  set(statwell_service statwell.service)
endif()
configure_file(cmake/InstallService.cmake.in InstallService.cmake @ONLY)
install(SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/InstallService.cmake")
