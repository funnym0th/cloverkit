cmake_minimum_required(VERSION 3.21)
project(cloverkit VERSION 0.1.5 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Network DBus Test)
find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBUSB REQUIRED IMPORTED_TARGET libusb-1.0)
pkg_check_modules(LIBSSH REQUIRED IMPORTED_TARGET libssh)
find_package(ZLIB REQUIRED)

# Core library (non-GUI, testable without display server)
add_library(hakchi_core STATIC
    src/core/ConsoleTypes.h
    src/core/ConsoleTypes.cpp
    src/core/TargetConsole.h
    src/core/TargetConsole.cpp
    src/core/NandInfo.h
    src/core/NandInfo.cpp
    src/core/HakchiAssets.h
    src/core/HakchiAssets.cpp
    src/core/HakchiManager.h
    src/core/HakchiManager.cpp
    src/core/TaskRunner.h
    src/core/TaskRunner.cpp
    src/default_covers.qrc
    src/games/DefaultCover.h
    src/games/DefaultCover.cpp
    src/games/DesktopFile.h
    src/games/DesktopFile.cpp
    src/games/DeletionState.h
    src/games/DeletionState.cpp
    src/games/CartDatabase.h
    src/games/CartDatabase.cpp
    src/games/CoreRegistry.h
    src/games/CoreRegistry.cpp
    src/games/FolderStructure.h
    src/games/FolderStructure.cpp
    src/games/GameGenie.h
    src/games/GameGenie.cpp
    src/games/RomPatcher.h
    src/games/RomPatcher.cpp
    src/games/SfromHeader.h
    src/games/SfromHeader.cpp
    src/games/TarBuilder.h
    src/games/TarBuilder.cpp
    src/games/RomArchive.h
    src/games/RomArchive.cpp
    src/games/GameLibrary.h
    src/games/GameLibrary.cpp
    src/tasks/BackupTasks.h
    src/tasks/BackupTasks.cpp
    src/tasks/ConsoleToolsTasks.h
    src/tasks/ConsoleToolsTasks.cpp
    src/tasks/ControllerBridge.h
    src/tasks/ControllerBridge.cpp
    src/tasks/KernelTasks.h
    src/tasks/KernelTasks.cpp
    src/tasks/ModTasks.h
    src/tasks/ModTasks.cpp
    src/tasks/SaveTasks.h
    src/tasks/SaveTasks.cpp
    src/tasks/UsbVolume.cpp
    src/tasks/UsbVolume.h
    src/tasks/UsbImport.cpp
    src/tasks/UsbImport.h
    src/tasks/UsbLayout.cpp
    src/tasks/UsbLayout.h
    src/tasks/UsbExport.cpp
    src/tasks/UsbExport.h
    src/tasks/UsbExportError_p.h
    src/tasks/SyncTasks.h
    src/tasks/SyncTasks.cpp
    src/fel/FelProtocol.h
    src/fel/FelDevice.h
    src/fel/FelDevice.cpp
    src/shell/ISystemShell.h
    src/shell/MdnsDiscovery.h
    src/shell/MdnsDiscovery.cpp
    src/shell/SshShell.h
    src/shell/SshShell.cpp
)

target_include_directories(hakchi_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(hakchi_core PUBLIC
    Qt6::Core
    Qt6::Gui
    Qt6::Network
    PkgConfig::LIBUSB
    PkgConfig::LIBSSH
    ZLIB::ZLIB
)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(hakchi_core PRIVATE -Wall -Wextra)
endif()

# Use the same files for native packages and the portable troubleshooting dialog.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    packaging/90-cloverkit.conf udev/70-cloverkit-console-net.rules udev/70-cloverkit-fel.rules)
file(READ packaging/90-cloverkit.conf NETWORK_CONFIG)
file(READ udev/70-cloverkit-console-net.rules NETWORK_RULE)
file(READ udev/70-cloverkit-fel.rules USB_RULE)
configure_file(packaging/fel-setup.sh.in fel-setup.sh @ONLY)
file(READ "${CMAKE_CURRENT_BINARY_DIR}/fel-setup.sh" FEL_SETUP)
configure_file(packaging/network-setup.sh.in network-setup.sh @ONLY)
file(READ "${CMAKE_CURRENT_BINARY_DIR}/network-setup.sh" NETWORK_SETUP)
configure_file(src/ui/LinuxRules.h.in LinuxRules.h @ONLY)

# Native Linux Qt6 GUI application
add_library(cloverkit_ui STATIC
    src/ui/MainWindow.h
    src/ui/MainWindow.cpp
    src/ui/AboutDialog.h
    src/ui/AboutDialog.cpp
    src/ui/DesktopNotify.h
    src/ui/DesktopNotify.cpp
    src/ui/GamesPage.h
    src/ui/GamesPage.cpp
    src/ui/ControllerBridgeDialog.h
    src/ui/ControllerBridgeDialog.cpp
    src/ui/CoverSearchDialog.h
    src/ui/CoverSearchDialog.cpp
    src/ui/FolderManagerDialog.h
    src/ui/FolderManagerDialog.cpp
    src/ui/GameGenieDialog.h
    src/ui/GameGenieDialog.cpp
    src/ui/ModHubDialog.h
    src/ui/ModHubDialog.cpp
    src/ui/SaveStateDialog.h
    src/ui/SaveStateDialog.cpp
    src/ui/ScreenshotDialog.h
    src/ui/ScreenshotDialog.cpp
    src/ui/SfromEditorDialog.h
    src/ui/SfromEditorDialog.cpp
    src/ui/SettingsDialog.h
    src/ui/SettingsDialog.cpp
    src/ui/ConsoleNetwork.h
    src/ui/ConsoleNetwork.cpp
    src/ui/LinuxSetupDialog.h
    src/ui/LinuxSetupDialog.cpp
    src/ui/WaitingConsoleDialog.h
    src/ui/WaitingConsoleDialog.cpp
)

target_link_libraries(cloverkit_ui PUBLIC
    hakchi_core
    Qt6::Widgets
    Qt6::Gui
    Qt6::DBus
)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(cloverkit_ui PRIVATE -Wall -Wextra)
endif()

add_executable(cloverkit src/main.cpp src/resources.qrc)
target_link_libraries(cloverkit PRIVATE cloverkit_ui)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(cloverkit PRIVATE -Wall -Wextra)
endif()

# Unit tests
enable_testing()

add_executable(test_fel_protocol
    tests/test_fel_protocol.cpp
)
target_link_libraries(test_fel_protocol PRIVATE hakchi_core Qt6::Test)
add_test(NAME test_fel_protocol COMMAND test_fel_protocol)

add_executable(test_core_parsers
    tests/test_core_parsers.cpp
)
target_link_libraries(test_core_parsers PRIVATE hakchi_core Qt6::Test)
add_test(NAME test_core_parsers COMMAND test_core_parsers)

add_executable(test_games_sync
    tests/test_games_sync.cpp
)
target_link_libraries(test_games_sync PRIVATE hakchi_core Qt6::Test)
add_test(NAME test_games_sync COMMAND test_games_sync)

add_executable(test_usb_import tests/test_usb_import.cpp)
target_link_libraries(test_usb_import PRIVATE hakchi_core Qt6::Test)
add_test(NAME test_usb_import COMMAND test_usb_import)

add_executable(test_usb_export tests/test_usb_export.cpp)
target_link_libraries(test_usb_export PRIVATE hakchi_core Qt6::Test)
add_test(NAME test_usb_export COMMAND test_usb_export)

add_executable(test_rom_archives tests/test_rom_archives.cpp)
target_link_libraries(test_rom_archives PRIVATE hakchi_core Qt6::Test)
add_test(NAME test_rom_archives COMMAND test_rom_archives)
set_tests_properties(test_rom_archives PROPERTIES TIMEOUT 30)

target_include_directories(cloverkit_ui PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME test_fel_rules COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_fel_rules.sh"
    "${CMAKE_CURRENT_BINARY_DIR}/fel-setup.sh" "${CMAKE_CURRENT_SOURCE_DIR}")

add_test(NAME test_network_rules COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_network_rules.sh"
    "${CMAKE_CURRENT_BINARY_DIR}/network-setup.sh" "${CMAKE_CURRENT_SOURCE_DIR}")

add_executable(test_console_network tests/test_console_network.cpp)
target_include_directories(test_console_network PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(test_console_network PRIVATE cloverkit_ui Qt6::Test)
add_test(NAME test_console_network COMMAND test_console_network)
set_tests_properties(test_console_network PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 45)

add_executable(test_target_console tests/test_target_console.cpp)
target_link_libraries(test_target_console PRIVATE cloverkit_ui Qt6::Test)
add_test(NAME test_target_console COMMAND test_target_console)
set_tests_properties(test_target_console PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(test_offline_workspace tests/test_offline_workspace.cpp src/resources.qrc)
target_link_libraries(test_offline_workspace PRIVATE cloverkit_ui Qt6::Test)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_offline_workspace PRIVATE -Wall -Wextra)
endif()
add_test(NAME test_offline_workspace COMMAND test_offline_workspace)
set_tests_properties(test_offline_workspace PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Linux Desktop Integration (cmake --install build --prefix /usr/local)
include(GNUInstallDirs)
install(TARGETS cloverkit RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES data/cloverkit.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES data/cloverkit.metainfo.xml DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)
install(FILES data/icons/cloverkit.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES udev/70-cloverkit-fel.rules DESTINATION ${CMAKE_INSTALL_DATADIR}/cloverkit/udev)
option(CLOVERKIT_INSTALL_UDEV_RULES "Install udev rules to <prefix>/lib/udev/rules.d" ON)
if(CLOVERKIT_INSTALL_UDEV_RULES)
    install(FILES udev/70-cloverkit-fel.rules DESTINATION lib/udev/rules.d)
    # Only /usr is a shared vendor search prefix for both services.
    string(CONFIGURE [[
        if(CMAKE_INSTALL_PREFIX STREQUAL "/usr")
            file(INSTALL DESTINATION "${CMAKE_INSTALL_PREFIX}/lib/udev/rules.d" TYPE FILE
                FILES "@CMAKE_CURRENT_SOURCE_DIR@/udev/70-cloverkit-console-net.rules")
            file(INSTALL DESTINATION "${CMAKE_INSTALL_PREFIX}/lib/NetworkManager/conf.d" TYPE FILE
                FILES "@CMAKE_CURRENT_SOURCE_DIR@/packaging/90-cloverkit.conf")
        endif()
    ]] network_install @ONLY)
    install(CODE "${network_install}")
endif()
install(FILES
    data/fes1.bin
    data/splash.gz
    data/snescarts.xml
    data/nescarts.xml
    data/GameGenieDB.xml
    DESTINATION ${CMAKE_INSTALL_DATADIR}/cloverkit/data)
install(DIRECTORY data/desktop_entries DESTINATION ${CMAKE_INSTALL_DATADIR}/cloverkit/data)
install(DIRECTORY data/folder_images DESTINATION ${CMAKE_INSTALL_DATADIR}/cloverkit/data)
install(DIRECTORY data/patches DESTINATION ${CMAKE_INSTALL_DATADIR}/cloverkit/data)
install(DIRECTORY data/mods DESTINATION ${CMAKE_INSTALL_DATADIR}/cloverkit/data)
install(DIRECTORY data/tools DESTINATION ${CMAKE_INSTALL_DATADIR}/cloverkit/data)
install(FILES LICENSE NOTICE.md DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/cloverkit)

# CPack packaging (.rpm / .deb)
set(CPACK_PACKAGE_NAME "cloverkit")
set(CPACK_PACKAGE_VENDOR "CloverKit")
set(CPACK_PACKAGE_CONTACT "https://github.com/funnym0th/cloverkit")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/funnym0th/cloverkit")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Linux desktop manager for NES and SNES Classic Mini consoles")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGING_INSTALL_PREFIX "/usr")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")

# RPM (Fedora / RHEL)
set(CPACK_RPM_FILE_NAME "RPM-DEFAULT")
set(CPACK_RPM_PACKAGE_RELEASE "1")
set(CPACK_RPM_PACKAGE_LICENSE "GPL-3.0-only")
set(CPACK_RPM_PACKAGE_GROUP "Amusements/Games")
set(CPACK_RPM_PACKAGE_URL "https://github.com/funnym0th/cloverkit")
set(CPACK_RPM_PACKAGE_DESCRIPTION "CloverKit is a native Linux desktop manager for NES Classic, Famicom Mini, Famicom Mini Shonen Jump, SNES Classic, and Super Famicom Mini consoles running hakchi.")
set(CPACK_RPM_PACKAGE_RECOMMENDS "p7zip-plugins")
set(CPACK_RPM_POST_INSTALL_SCRIPT_FILE "${CMAKE_CURRENT_SOURCE_DIR}/packaging/postinst")
set(CPACK_RPM_POST_UNINSTALL_SCRIPT_FILE "${CMAKE_CURRENT_SOURCE_DIR}/packaging/postrm")
set(CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION
    /usr/lib/NetworkManager
    /usr/lib/NetworkManager/conf.d
    /usr/lib/udev
    /usr/lib/udev/rules.d
    /usr/share/applications
    /usr/share/metainfo
    /usr/share/icons
    /usr/share/icons/hicolor
    /usr/share/icons/hicolor/scalable
    /usr/share/icons/hicolor/scalable/apps
    /usr/share/licenses)

# DEB (Debian / Ubuntu)
set(CPACK_DEBIAN_FILE_NAME "DEB-DEFAULT")
set(CPACK_DEBIAN_PACKAGE_SECTION "games")
set(CPACK_DEBIAN_PACKAGE_HOMEPAGE "https://github.com/funnym0th/cloverkit")
set(CPACK_DEBIAN_PACKAGE_DESCRIPTION "Linux desktop manager for NES and SNES Classic Mini consoles\n CloverKit manages NES Classic, Famicom Mini, Famicom Mini Shonen Jump,\n SNES Classic, and Super Famicom Mini consoles running hakchi over USB FEL and SSH.")
# Explicit deps instead of dpkg-shlibdeps, which fails on bundled ARM binaries in data/
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS OFF)
set(CPACK_DEBIAN_PACKAGE_DEPENDS "libqt6core6, libqt6gui6, libqt6network6, libqt6widgets6, libqt6dbus6, libssh-4, libusb-1.0-0, zlib1g")
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "p7zip-full")
set(CPACK_DEBIAN_PACKAGE_CONTROL_EXTRA
    "${CMAKE_CURRENT_SOURCE_DIR}/packaging/postinst;${CMAKE_CURRENT_SOURCE_DIR}/packaging/postrm")

include(CPack)
