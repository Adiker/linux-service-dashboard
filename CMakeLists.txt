cmake_minimum_required(VERSION 3.21)

project(linux-service-dashboard VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTORCC ON)

include(GNUInstallDirs)
set(LSD_SOURCE_REVISION "" CACHE STRING "Full Git commit ID for a verified source archive")
if(LSD_SOURCE_REVISION)
    string(LENGTH "${LSD_SOURCE_REVISION}" _revision_length)
    if(NOT _revision_length EQUAL 40 OR NOT LSD_SOURCE_REVISION MATCHES "^[0-9a-f]+$")
        message(FATAL_ERROR "LSD_SOURCE_REVISION must be a full lowercase Git SHA-1")
    endif()
    string(SUBSTRING "${LSD_SOURCE_REVISION}" 0 12 LSD_REVISION)
elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.git")
    execute_process(COMMAND git rev-parse --short=12 HEAD WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        OUTPUT_VARIABLE LSD_REVISION OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    execute_process(COMMAND git diff --quiet HEAD WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        RESULT_VARIABLE LSD_DIRTY ERROR_QUIET)
    if(LSD_REVISION AND LSD_DIRTY EQUAL 1)
        string(APPEND LSD_REVISION "-dirty")
    endif()
endif()
if(NOT LSD_REVISION)
    set(LSD_REVISION "unknown")
endif()
configure_file(src/BuildInfo.h.in generated/BuildInfo.h @ONLY)

find_package(CURL REQUIRED)
find_package(Qt6 REQUIRED COMPONENTS Core Widgets Test DBus Concurrent Network LinguistTools)

qt_standard_project_setup()

enable_testing()

set(SMART_HELPER_TARGET linux-service-dashboard-smart-helper)
if(IS_ABSOLUTE "${CMAKE_INSTALL_LIBEXECDIR}")
    set(SMART_HELPER_RELATIVE_PATH "${CMAKE_INSTALL_LIBEXECDIR}/${SMART_HELPER_TARGET}")
else()
    file(RELATIVE_PATH SMART_HELPER_RELATIVE_PATH
        "${CMAKE_INSTALL_FULL_BINDIR}"
        "${CMAKE_INSTALL_FULL_LIBEXECDIR}/${SMART_HELPER_TARGET}")
endif()

# Raw helper path (no surrounding quotes); the install-time set() below quotes it
# explicitly so paths with spaces survive, while the generated polkit policy still
# receives a bare filesystem path for org.freedesktop.policykit.exec.path.
if(IS_ABSOLUTE "${CMAKE_INSTALL_LIBEXECDIR}")
    set(_lsd_smart_helper_install_path "${CMAKE_INSTALL_LIBEXECDIR}/${SMART_HELPER_TARGET}")
else()
    set(_lsd_smart_helper_install_path "\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_LIBEXECDIR}/${SMART_HELPER_TARGET}")
endif()

option(LSD_INSTALL_POLKIT_POLICY_SYSTEM
    "Install the polkit policy into /usr/share/polkit-1/actions instead of under CMAKE_INSTALL_PREFIX"
    OFF)

if(LSD_INSTALL_POLKIT_POLICY_SYSTEM)
    set(LSD_POLKIT_POLICY_DIR "/usr/share/polkit-1/actions" CACHE PATH
        "Directory where polkit loads action policy files (relative paths are rooted at the install prefix)" FORCE)
else()
    set(LSD_POLKIT_POLICY_DIR "${CMAKE_INSTALL_DATADIR}/polkit-1/actions" CACHE PATH
        "Directory where polkit loads action policy files (relative paths are rooted at the install prefix)" FORCE)
endif()

add_library(sync-provider STATIC src/services/SyncRequest.cpp src/services/SyncProvider.cpp src/services/SyncEvidence.cpp)
target_link_libraries(sync-provider PUBLIC Qt6::Core PRIVATE CURL::libcurl)

add_library(dashboard-core OBJECT
    resources/resources.qrc
    src/core/CapacityHistory.cpp
    src/services/StorageIo.cpp
    src/services/StorageMounts.cpp
    src/services/StorageWorker.cpp
    src/services/StorageProvider.cpp
    src/widgets/StorageIoPanel.cpp
    src/widgets/StoragePage.cpp
    src/services/StorageScan.cpp
    src/services/SystemInventory.cpp
    src/services/IncidentReport.cpp
    src/services/IncidentReport.h
    src/services/IncidentProvider.cpp
    src/services/IncidentProvider.h
    src/services/IncidentTimeline.cpp
    src/services/IncidentTimeline.h
    src/services/ToolLauncher.cpp
    src/services/InventoryProvider.cpp
    src/services/FirewallProvider.cpp
    src/services/FirewallProvider.h
    src/utils/TableTools.cpp
    src/core/EventStore.cpp
    src/widgets/MetricChart.cpp
    src/widgets/IncidentPage.cpp
    src/widgets/IncidentPage.h
    src/core/CenterTypes.cpp
    src/core/SystemCenter.cpp
    src/core/SyncView.cpp
    src/widgets/SyncDialog.cpp
    src/widgets/CenterPage.cpp
    src/AppIcon.cpp
    src/AppIcon.h
    src/MainWindow.cpp
    src/MainWindow.h
    src/core/AlertMonitor.cpp
    src/core/AlertMonitor.h
    src/core/CommandResult.h
    src/core/CommandRunner.cpp
    src/core/CommandRunner.h
    src/core/RefreshScheduler.cpp
    src/core/RefreshScheduler.h
    src/core/SmartHistoryStore.cpp
    src/core/SmartHistoryStore.h
    src/core/SmartRefreshScheduler.cpp
    src/core/SmartRefreshScheduler.h
    src/core/MountProfileStore.cpp
    src/core/MountProfileStore.h
    src/core/ServiceGroupSettings.cpp
    src/core/ServiceGroupSettings.h
    src/core/ModuleSettings.cpp
    src/core/ModuleSettings.h
    src/models/ServiceModel.cpp
    src/models/ServiceModel.h
    src/models/DockerContainerModel.cpp
    src/models/DockerContainerModel.h
    src/models/MountModel.cpp
    src/models/MountModel.h
    src/models/SensorModel.cpp
    src/models/SensorModel.h
    src/models/DiskModel.cpp
    src/models/DiskModel.h
    src/services/SystemdServiceProvider.cpp
    src/services/SystemdServiceProvider.h
    src/services/DockerProvider.cpp
    src/services/DockerProvider.h
    src/services/NetworkProvider.cpp
    src/services/NetworkProvider.h
    src/services/MountProvider.cpp
    src/services/MountProvider.h
    src/services/SensorProvider.cpp
    src/services/SensorProvider.h
    src/services/SmartProvider.cpp
    src/services/SmartProvider.h
    src/widgets/OverviewPage.cpp
    src/widgets/OverviewPage.h
    src/widgets/SystemdPage.cpp
    src/widgets/SystemdPage.h
    src/widgets/DockerPage.cpp
    src/widgets/DockerPage.h
    src/widgets/VpnPage.cpp
    src/widgets/VpnPage.h
    src/widgets/MountsPage.cpp
    src/widgets/MountsPage.h
    src/widgets/SensorsPage.cpp
    src/widgets/SensorsPage.h
    src/widgets/DisksPage.cpp
    src/widgets/DisksPage.h
    src/widgets/SettingsPage.cpp
    src/widgets/SettingsPage.h
    src/widgets/LogViewerDialog.cpp
    src/widgets/LogViewerDialog.h
    src/widgets/SmartHistoryDialog.cpp
    src/widgets/SmartHistoryDialog.h
    src/widgets/ConfirmActionDialog.cpp
    src/widgets/ConfirmActionDialog.h
    src/ui/StatusBadgeDelegate.cpp
    src/ui/StatusBadgeDelegate.h
    src/ui/ThemeManager.cpp
    src/ui/ThemeManager.h
    src/utils/JsonUtils.cpp
    src/utils/JsonUtils.h
    src/utils/TimeUtils.cpp
    src/utils/TimeUtils.h
    src/utils/StatusUtils.cpp
    src/utils/StatusUtils.h
    src/utils/FstabParser.cpp
    src/utils/FstabParser.h
    src/utils/TableLayoutPersistence.cpp
    src/utils/TableLayoutPersistence.h
    src/parsers/ProviderParsers.cpp
    src/parsers/ProviderParsers.h
    src/services/UnitDiagnostics.cpp
)

target_include_directories(dashboard-core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_link_libraries(dashboard-core PUBLIC Qt6::Widgets Qt6::DBus Qt6::Concurrent sync-provider)
target_compile_definitions(dashboard-core PRIVATE SMART_HELPER_RELATIVE_PATH="${SMART_HELPER_RELATIVE_PATH}")
qt_add_executable(linux-service-dashboard src/main.cpp)
target_link_libraries(linux-service-dashboard PRIVATE dashboard-core)

qt_add_translations(linux-service-dashboard TS_FILES translations/dashboard_pl.ts RESOURCE_PREFIX "/i18n")

target_include_directories(linux-service-dashboard PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_link_libraries(linux-service-dashboard PRIVATE Qt6::Widgets Qt6::DBus Qt6::Concurrent)
target_compile_definitions(linux-service-dashboard PRIVATE SMART_HELPER_RELATIVE_PATH="${SMART_HELPER_RELATIVE_PATH}")

foreach(component CapacityHistory StorageIo StorageScan StorageMounts StorageProvider)
    qt_add_executable(${component}Tests tests/${component}Tests.cpp)
    target_include_directories(${component}Tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(${component}Tests PRIVATE dashboard-core Qt6::Test)
    add_test(NAME ${component}Tests COMMAND ${component}Tests)
    set_tests_properties(${component}Tests PROPERTIES TIMEOUT 30)
endforeach()

qt_add_executable(StorageUiTests tests/StorageUiTests.cpp)
target_include_directories(StorageUiTests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(StorageUiTests PRIVATE dashboard-core Qt6::Test Qt6::Network)
target_compile_definitions(StorageUiTests PRIVATE LSD_TEST_QM_PATH="${CMAKE_CURRENT_BINARY_DIR}/dashboard_pl.qm"
    LSD_APP_PATH="$<TARGET_FILE:linux-service-dashboard>")
add_dependencies(StorageUiTests linux-service-dashboard)
add_test(NAME StorageUiTests COMMAND StorageUiTests)
set_tests_properties(StorageUiTests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

qt_add_executable(provider-parser-tests
    tests/test_provider_parsers.cpp
    src/parsers/ProviderParsers.cpp
    src/core/AlertMonitor.cpp
    src/core/MountProfileStore.cpp
    src/core/ServiceGroupSettings.cpp
    src/utils/JsonUtils.cpp
    src/utils/StatusUtils.cpp
)

target_link_libraries(provider-parser-tests PRIVATE Qt6::Test Qt6::Core)
target_include_directories(provider-parser-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

add_test(NAME provider-parser-tests COMMAND provider-parser-tests)
qt_add_executable(incident-report-tests tests/test_incident_report.cpp src/services/IncidentReport.cpp)
target_include_directories(incident-report-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(incident-report-tests PRIVATE Qt6::Test Qt6::Core)
add_test(NAME incident-report-tests COMMAND incident-report-tests)

qt_add_executable(incident-timeline-tests tests/test_incident_timeline.cpp src/services/IncidentTimeline.cpp)
target_include_directories(incident-timeline-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(incident-timeline-tests PRIVATE Qt6::Test Qt6::Core)
add_test(NAME incident-timeline-tests COMMAND incident-timeline-tests)

qt_add_executable(incident-provider-tests tests/test_incident_provider.cpp
    src/services/IncidentProvider.cpp src/services/IncidentTimeline.cpp)
target_include_directories(incident-provider-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(incident-provider-tests PRIVATE Qt6::Test Qt6::Core Qt6::Concurrent)
add_test(NAME incident-provider-tests COMMAND incident-provider-tests)
add_test(NAME incident-journal-smoke COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/incident_journal_smoke.sh
    $<TARGET_FILE:incident-provider-tests>)
set_tests_properties(incident-journal-smoke PROPERTIES SKIP_RETURN_CODE 77)
set_tests_properties(incident-provider-tests incident-journal-smoke PROPERTIES TIMEOUT 30)
qt_add_executable(sync-evidence-tests tests/test_sync_evidence.cpp src/services/SyncEvidence.cpp)
target_include_directories(sync-evidence-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(sync-evidence-tests PRIVATE Qt6::Test Qt6::Core)
add_test(NAME sync-evidence-tests COMMAND sync-evidence-tests)

qt_add_executable(sync-provider-tests tests/test_sync_provider.cpp)
target_include_directories(sync-provider-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(sync-provider-tests PRIVATE sync-provider Qt6::Test Qt6::Network)
add_test(NAME sync-provider-tests COMMAND sync-provider-tests)
set_tests_properties(sync-provider-tests PROPERTIES TIMEOUT 40)

add_executable(sync-probe EXCLUDE_FROM_ALL tests/sync_probe.cpp)
target_include_directories(sync-probe PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(sync-probe PRIVATE sync-provider)

qt_add_executable(command-runner-tests tests/test_command_runner.cpp src/core/CommandRunner.cpp)
target_include_directories(command-runner-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(command-runner-tests PRIVATE Qt6::Test Qt6::Core)
add_test(NAME command-runner-tests COMMAND command-runner-tests)
qt_add_executable(center-provider-tests src/services/ToolLauncher.cpp src/core/CenterTypes.cpp src/services/SystemInventory.cpp src/services/NetworkProvider.cpp src/services/FirewallProvider.cpp tests/test_center_providers.cpp src/services/InventoryProvider.cpp
    src/services/SystemdServiceProvider.cpp src/core/CommandRunner.cpp src/parsers/ProviderParsers.cpp
    src/services/UnitDiagnostics.cpp
    src/utils/JsonUtils.cpp src/utils/StatusUtils.cpp src/utils/TimeUtils.cpp)
target_include_directories(center-provider-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(center-provider-tests PRIVATE Qt6::Test Qt6::Core Qt6::DBus Qt6::Concurrent)
add_test(NAME center-provider-tests COMMAND center-provider-tests)
qt_add_executable(sync-ui-tests tests/test_sync_ui.cpp)
target_include_directories(sync-ui-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(sync-ui-tests PRIVATE dashboard-core Qt6::Test Qt6::Network)
target_compile_definitions(sync-ui-tests PRIVATE LSD_TEST_QM_PATH="${CMAKE_CURRENT_BINARY_DIR}/dashboard_pl.qm")
add_test(NAME sync-ui-tests COMMAND sync-ui-tests)
set_tests_properties(sync-ui-tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

find_program(DBUS_RUN_SESSION dbus-run-session)
if(DBUS_RUN_SESSION)
    qt_add_executable(unit-diagnostics-tests tests/test_unit_diagnostics.cpp)
    if(TARGET linux-service-dashboard_lrelease)
        add_dependencies(unit-diagnostics-tests linux-service-dashboard_lrelease)
    endif()
    target_link_libraries(unit-diagnostics-tests PRIVATE dashboard-core Qt6::Test Qt6::Network)
    target_compile_definitions(unit-diagnostics-tests PRIVATE LSD_TEST_QM_PATH="${CMAKE_CURRENT_BINARY_DIR}/dashboard_pl.qm")
    add_test(NAME unit-diagnostics-tests COMMAND ${DBUS_RUN_SESSION} -- $<TARGET_FILE:unit-diagnostics-tests>)
    set_tests_properties(unit-diagnostics-tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;LSD_PRIVATE_TEST_BUS=1" TIMEOUT 30)
endif()

qt_add_executable(center-ui-tests tests/test_center_ui.cpp)
target_include_directories(center-ui-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(center-ui-tests PRIVATE dashboard-core Qt6::Test)
target_compile_definitions(center-ui-tests PRIVATE LSD_TEST_QM_PATH="${CMAKE_CURRENT_BINARY_DIR}/dashboard_pl.qm")
add_test(NAME center-ui-tests COMMAND center-ui-tests)
set_tests_properties(center-ui-tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 90)

qt_add_executable(incident-ui-tests tests/test_incident_ui.cpp)
target_include_directories(incident-ui-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(incident-ui-tests PRIVATE dashboard-core Qt6::Test)
target_compile_definitions(incident-ui-tests PRIVATE LSD_TEST_QM_PATH="${CMAKE_CURRENT_BINARY_DIR}/dashboard_pl.qm")
add_test(NAME incident-ui-tests COMMAND incident-ui-tests)
set_tests_properties(incident-ui-tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)

qt_add_executable(${SMART_HELPER_TARGET}
    src/helpers/SmartHelper.cpp
)

target_link_libraries(${SMART_HELPER_TARGET} PRIVATE Qt6::Core)

install(TARGETS linux-service-dashboard
    BUNDLE DESTINATION .
    RUNTIME DESTINATION bin
)

install(TARGETS ${SMART_HELPER_TARGET}
    RUNTIME DESTINATION ${CMAKE_INSTALL_LIBEXECDIR}
)

install(CODE "
  set(SMART_HELPER_INSTALL_PATH \"${_lsd_smart_helper_install_path}\")
  configure_file(
    \"${CMAKE_CURRENT_SOURCE_DIR}/resources/io.github.Adiker.LinuxServiceDashboard.smart-helper.policy.in\"
    \"${CMAKE_CURRENT_BINARY_DIR}/io.github.Adiker.LinuxServiceDashboard.smart-helper.policy\"
    @ONLY
  )
  if(IS_ABSOLUTE \"${LSD_POLKIT_POLICY_DIR}\")
    set(_lsd_polkit_policy_dest \"${LSD_POLKIT_POLICY_DIR}\")
  else()
    set(_lsd_polkit_policy_dest \"\${CMAKE_INSTALL_PREFIX}/${LSD_POLKIT_POLICY_DIR}\")
  endif()
  file(INSTALL
    \"${CMAKE_CURRENT_BINARY_DIR}/io.github.Adiker.LinuxServiceDashboard.smart-helper.policy\"
    DESTINATION \"\${_lsd_polkit_policy_dest}\"
  )
")

install(FILES resources/io.github.Adiker.LinuxServiceDashboard.desktop
    DESTINATION share/applications
)

install(FILES resources/linux-service-dashboard.svg
    DESTINATION share/icons/hicolor/scalable/apps
    RENAME io.github.Adiker.LinuxServiceDashboard.svg
)

foreach(icon_size 16 22 24 32 48 64 128 256)
    install(FILES resources/icons/linux-service-dashboard-${icon_size}.png
        DESTINATION share/icons/hicolor/${icon_size}x${icon_size}/apps
        RENAME io.github.Adiker.LinuxServiceDashboard.png
    )
endforeach()

qt_add_executable(firewall-provider-tests tests/test_firewall_provider.cpp src/services/FirewallProvider.cpp)
target_include_directories(firewall-provider-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(firewall-provider-tests PRIVATE Qt6::Test Qt6::DBus)
add_test(NAME firewall-provider-tests COMMAND firewall-provider-tests)
set_tests_properties(firewall-provider-tests PROPERTIES TIMEOUT 30)

qt_add_executable(smart-provider-tests tests/test_smart_provider.cpp src/services/SmartProvider.cpp
    src/models/DiskModel.cpp src/core/CommandRunner.cpp src/utils/JsonUtils.cpp src/utils/TimeUtils.cpp)
target_include_directories(smart-provider-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(smart-provider-tests PRIVATE Qt6::Test Qt6::Widgets)
add_test(NAME smart-provider-tests COMMAND smart-provider-tests)
set_tests_properties(smart-provider-tests PROPERTIES TIMEOUT 30)

set(CPACK_PACKAGE_NAME linux-service-dashboard)
set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
set(CPACK_PACKAGE_CONTACT "Adiker")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Local Qt6 dashboard for Linux services and system health")
set(CPACK_PACKAGING_INSTALL_PREFIX "/usr")
set(CPACK_DEBIAN_PACKAGE_HOMEPAGE "https://github.com/Adiker/linux-service-dashboard")
set(CPACK_GENERATOR "DEB;RPM")
# Qt shared libraries come from dpkg-shlibdeps so the package names match the
# distro (libqt6widgets6 vs libqt6widgets6t64). CLI tools are not linked, so
# they stay explicit. policykit-1 is a transitional dummy that Debian 13
# removed; polkitd and pkexec are the installable runtime packages.
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_PACKAGE_DEPENDS "smartmontools, polkitd, pkexec, util-linux, lm-sensors, network-manager")
# qt6-qtbase does not ship Qt Widgets. qt6-qtbase-gui does, and it depends on qt6-qtbase.
set(CPACK_RPM_PACKAGE_URL "https://github.com/Adiker/linux-service-dashboard")
set(CPACK_RPM_PACKAGE_LICENSE "Unknown")
set(CPACK_RPM_PACKAGE_REQUIRES "smartmontools, polkit, util-linux, lm_sensors, NetworkManager, qt6-qtbase-gui")
if(EXISTS "/etc/debian_version")
    find_program(LSD_DPKG_SHLIBDEPS dpkg-shlibdeps)
    find_program(LSD_FILE_EXECUTABLE file)
    if(NOT LSD_DPKG_SHLIBDEPS OR NOT LSD_FILE_EXECUTABLE)
        message(WARNING
            "cpack -G DEB needs both 'dpkg-shlibdeps' (Debian package dpkg-dev) and 'file'. "
            "CPACK_DEBIAN_PACKAGE_SHLIBDEPS is ON, so those tools must be installed before packaging.")
    endif()
endif()
include(CPack)
