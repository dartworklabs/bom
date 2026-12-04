cmake_minimum_required(VERSION 3.16)

project(Bom VERSION 1.0 LANGUAGES CXX)

# Optional test building
option(BUILD_TESTS "Build tests" OFF)
if(BUILD_TESTS)
    enable_testing()
endif()

# Generate a compile_commands.json file for clang-tidy and other tools
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Set the application type for platform-specific executables
if(WIN32)
    set(EXECUTABLE_TYPE WIN32)
elseif(APPLE)
    set(EXECUTABLE_TYPE MACOSX_BUNDLE)
endif()

# Enable C++14
set(CMAKE_CXX_STANDARD 14)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Enable Qt's automatic tools
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

# Find required Qt components
find_package(Qt6 QUIET COMPONENTS Core Gui Network Widgets Svg)
if(Qt6_FOUND)
    set(QT_VERSION_MAJOR 6)
    set(QT_VERSION ${Qt6_VERSION})
    # Find optional tools
    find_package(Qt6 QUIET COMPONENTS LinguistTools)
else()
    set(QT5_FIND_COMPONENTS Core Gui Network Widgets Svg)
    if(UNIX AND NOT APPLE)
        list(APPEND QT5_FIND_COMPONENTS X11Extras)
    endif()
    find_package(Qt5 REQUIRED COMPONENTS ${QT5_FIND_COMPONENTS})
    set(QT_VERSION_MAJOR 5)
    set(QT_VERSION ${Qt5_VERSION})
    # Find optional tools
    find_package(Qt5 QUIET COMPONENTS LinguistTools)
endif()

# Source files
set(PROJECT_SOURCES
    src/main.cpp
    src/mainwindow.cpp
    src/openwith.cpp
    src/qvgraphicsview.cpp
    src/qvoptionsdialog.cpp
    src/bomsettingswindow.cpp
    src/bomcontrols.cpp
    src/bomeditcontrols.cpp
    src/photoresize.cpp
    src/bomresizer.cpp
    src/bomresizewindow.cpp
    src/qvapplication.cpp
    src/qvaboutdialog.cpp
    src/qvloadingindicator.cpp
    src/qvimagecore.cpp
    src/imageformats.cpp
    src/qvshortcutdialog.cpp
    src/actionmanager.cpp
    src/menusymbols.cpp
    src/settingsmanager.cpp
    src/shortcutmanager.cpp
    src/legacysettings.cpp
    src/defaultapp.cpp
    src/bomnoticerow.cpp
    src/bomdefaultappprompt.cpp
    src/bomupdatenotice.cpp
    src/bomtheme.cpp
    src/bomshadow.cpp
    src/bomglyphs.cpp
    src/bompillbutton.cpp
    src/bomemptyview.cpp
    src/bomcantopenview.cpp
    src/bomfloatingface.cpp
    src/bomcontrolbar.cpp
    src/bomtoast.cpp
    src/bomnotices.cpp
    src/bominfopanel.cpp
    src/photometadata.cpp
    src/bomrename.cpp
    src/bomrenamewindow.cpp
    src/photorotation.cpp
    src/bomrotationsaver.cpp
)

# Header files
set(PROJECT_HEADERS
    src/mainwindow.h
    src/openwith.h
    src/qvgraphicsview.h
    src/qvoptionsdialog.h
    src/bomsettingswindow.h
    src/bomcontrols.h
    src/bomeditcontrols.h
    src/photoresize.h
    src/bomresizer.h
    src/bomresizewindow.h
    src/qvapplication.h
    src/qvaboutdialog.h
    src/qvloadingindicator.h
    src/qvimagecore.h
    src/imageformats.h
    src/qvshortcutdialog.h
    src/actionmanager.h
    src/menusymbols.h
    src/settingsmanager.h
    src/shortcutmanager.h
    src/legacysettings.h
    src/defaultapp.h
    src/bomnoticerow.h
    src/bomdefaultappprompt.h
    src/bomupdatenotice.h
    src/bomtheme.h
    src/bomshadow.h
    src/bomglyphs.h
    src/bompillbutton.h
    src/bomemptyview.h
    src/bomcantopenview.h
    src/bomfloatingface.h
    src/bomcontrolbar.h
    src/bomtoast.h
    src/bomnotices.h
    src/bominfopanel.h
    src/photometadata.h
    src/bomrename.h
    src/bomrenamewindow.h
    src/photorotation.h
    src/bomrotationsaver.h
)

# UI form files
set(PROJECT_FORMS
    src/mainwindow.ui
    src/qvopenwithdialog.ui
    src/qvoptionsdialog.ui
    src/qvshortcutdialog.ui
)

# To disables both manual and automatic checking for updates
option(QV_DISABLE_ONLINE_VERSION_CHECK "Disable online version check" OFF)

# For builds you run by hand while developing: they keep their own settings and macOS bundle
# identifier (com.dartworklabs-test.Bom) and don't import qView's, so the installed Bom's settings
# and Dock recents stay as they are
option(QV_TEST_IDENTITY "Use a separate settings domain for manual test runs" OFF)

# The GitHub repository ("owner/repo") the app links to and checks for new releases
set(QV_GITHUB_REPO "dartworklabs/bom" CACHE STRING "GitHub repository for links and update checks")
if(NOT QV_DISABLE_ONLINE_VERSION_CHECK)
    list(APPEND PROJECT_SOURCES src/updatechecker.cpp)
    list(APPEND PROJECT_HEADERS src/updatechecker.h)
endif()

# Platform-specific sources
# Add source files required for each operating system.
if(WIN32)
    # For Windows, add Win32-specific functions and headers.
    option(NO_WIN32 "Build without Win32 API" OFF)
    if(NOT NO_WIN32)
        list(APPEND PROJECT_SOURCES src/qvwin32functions.cpp)
        list(APPEND PROJECT_HEADERS src/qvwin32functions.h)
    endif()
elseif(APPLE)
    # For macOS, add Cocoa-specific functions and headers.
    option(NO_COCOA "Build without Cocoa framework" OFF)
    if(NOT NO_COCOA)
        list(APPEND PROJECT_SOURCES src/qvcocoafunctions.mm src/defaultappmac.mm
             src/qvcocoaphotoinfo.mm src/qvcocoaorientation.mm)
        list(APPEND PROJECT_HEADERS src/qvcocoafunctions.h)
    endif()
elseif(UNIX AND NOT APPLE)
    # For Linux, add X11-specific functions and headers.
    option(NO_X11 "Build without X11" OFF)
    if(NOT NO_X11)
        list(APPEND PROJECT_SOURCES src/qvlinuxx11functions.cpp)
        list(APPEND PROJECT_HEADERS src/qvlinuxx11functions.h)
    endif()
endif()
# Resize…'s ImageIO writer, with the Cocoa functions
if(APPLE AND NOT NO_COCOA)
    list(APPEND PROJECT_SOURCES src/qvcocoaresize.mm)
endif()

# Add the executable and link Qt libraries
set(PROJECT_RESOURCES resources/resources.qrc)
if(WIN32)
    set(ICON_PATH_RAW "${CMAKE_CURRENT_SOURCE_DIR}/dist/win/Bom.ico")
    string(REPLACE "\\" "\\\\" ICON_PATH "${ICON_PATH_RAW}")
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/dist/win/Bom.rc.in"
        "${CMAKE_CURRENT_BINARY_DIR}/Bom.rc"
    )
    list(APPEND PROJECT_RESOURCES "${CMAKE_CURRENT_BINARY_DIR}/Bom.rc")
endif()
add_executable(${PROJECT_NAME} ${EXECUTABLE_TYPE} ${PROJECT_SOURCES} ${PROJECT_HEADERS} ${PROJECT_FORMS} ${PROJECT_RESOURCES})
# Forms with Bom's own controls include their headers from src
target_include_directories(${PROJECT_NAME} PRIVATE src)

target_link_libraries(${PROJECT_NAME} PRIVATE Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::Widgets Qt${QT_VERSION_MAJOR}::Svg)

# Set the executable name to lowercase on Linux
if(UNIX AND NOT APPLE)
    set_target_properties(${PROJECT_NAME} PROPERTIES OUTPUT_NAME "bom")
endif()

# Add compile definitions based on options
if(QV_DISABLE_ONLINE_VERSION_CHECK)
    target_compile_definitions(${PROJECT_NAME} PRIVATE QV_DISABLE_ONLINE_VERSION_CHECK)
endif()
if(QV_TEST_IDENTITY)
    target_compile_definitions(${PROJECT_NAME} PRIVATE QV_TEST_IDENTITY)
endif()

# Platform-specific configurations
# Apply settings, link libraries, and define properties for each platform.
if(WIN32)
    # Windows specific: link to Win32 libraries, set icon, and define as a Windows executable.
    if(NOT NO_WIN32)
        target_compile_definitions(${PROJECT_NAME} PRIVATE WIN32_LOADED)
        set(PLATFORM_SPECIFIC_LIBS shell32 user32 ole32 shlwapi gdi32)
        target_link_libraries(${PROJECT_NAME} PRIVATE ${PLATFORM_SPECIFIC_LIBS})
    endif()
elseif(APPLE)
    # macOS specific: link to Cocoa framework and configure the app bundle.
    if(NOT NO_COCOA)
        target_compile_definitions(${PROJECT_NAME} PRIVATE COCOA_LOADED)
        # UTType (macOS 11) for the default app: weak, so the legacy build still starts on 10.13.
        # ImageIO reads photo metadata (Core Location and MapKit load only when used).
        set(PLATFORM_SPECIFIC_LIBS "-framework Cocoa" "-weak_framework UniformTypeIdentifiers"
            "-framework ImageIO")
        target_link_libraries(${PROJECT_NAME} PRIVATE ${PLATFORM_SPECIFIC_LIBS})
    endif()

    set(MACOSX_BUNDLE_ICON_FILE "Bom.icns")
    # The bundle identifier is also the macOS settings domain QSettings uses (organization
    # "dartworklabs" + application name). A test build gets its own, so what AppKit stores for the
    # app (user defaults, Dock recents) stays apart from the installed Bom's too.
    if(QV_TEST_IDENTITY)
        set(QV_BUNDLE_IDENTIFIER "com.dartworklabs-test.Bom")
    else()
        set(QV_BUNDLE_IDENTIFIER "com.dartworklabs.Bom")
    endif()

    set(app_icon_macos "${CMAKE_CURRENT_SOURCE_DIR}/dist/mac/${MACOSX_BUNDLE_ICON_FILE}")
    set_source_files_properties(${app_icon_macos} PROPERTIES
        MACOSX_PACKAGE_LOCATION "Resources"
    )
    target_sources(${PROJECT_NAME} PRIVATE ${app_icon_macos})

    # The Info.plist.in file contains placeholders that will be replaced by
    # CMake. We set MACOSX_ICON_FILENAME here so that configure_file can
    # substitute it in the plist.
    set(MACOSX_ICON_FILENAME ${MACOSX_BUNDLE_ICON_FILE})
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/dist/mac/Info.plist.in"
        "${CMAKE_CURRENT_BINARY_DIR}/Info.plist"
        @ONLY
    )

    # Set bundle properties. MACOSX_BUNDLE_INFO_PLIST tells CMake to use our
    # generated Info.plist instead of the default one.
    set_target_properties(${PROJECT_NAME} PROPERTIES
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/Info.plist"
    )
elseif(UNIX AND NOT APPLE)
    if(NOT NO_X11)
        find_package(X11 REQUIRED)
        set(PLATFORM_SPECIFIC_LIBS ${X11_LIBRARIES})
        if(NOT Qt6_FOUND)
            list(APPEND PLATFORM_SPECIFIC_LIBS Qt5::X11Extras)
        endif()
        target_link_libraries(${PROJECT_NAME} PRIVATE ${PLATFORM_SPECIFIC_LIBS})
    endif()
endif()

# Compile definitions
target_compile_definitions(${PROJECT_NAME} PRIVATE
    "VERSION=${PROJECT_VERSION}"
    "QV_VERSION_STRING=\"${PROJECT_VERSION}\""
    "QV_GITHUB_REPO=\"${QV_GITHUB_REPO}\""
    QT_DEPRECATED_WARNINGS
    QT_NO_FOREACH
)

# Check for nightly builds, which are identified by the NIGHTLY preprocessor definition.
if(DEFINED NIGHTLY)
    message(STATUS "This is nightly ${NIGHTLY}")
    target_compile_definitions(${PROJECT_NAME} PRIVATE "NIGHTLY=\"${NIGHTLY}\"")
endif()

# Handle translations
if(Qt${QT_VERSION_MAJOR}LinguistTools_FOUND)
    message(STATUS "LinguistTools found, building translations.")
    file(GLOB TRANSLATIONS "i18n/qview_*.ts")
    if(QT_VERSION_MAJOR EQUAL 5)
        # Qt 5 has no qt_add_translations: compile the catalogs and embed them where Qt 6 puts
        # them, :/i18n/qview_<language>.qm, which is where the app loads them and finds the
        # languages it offers
        qt5_add_translation(QM_FILES ${TRANSLATIONS})
        # Paths relative to the qrc, which sits beside the .qm files: an absolute path would put the
        # build directory's name into the XML, where an "&" in it breaks the file
        set(TRANSLATIONS_QRC "${CMAKE_CURRENT_BINARY_DIR}/${PROJECT_NAME}_translations.qrc")
        set(TRANSLATIONS_QRC_CONTENT "<RCC>\n  <qresource prefix=\"/i18n\">\n")
        foreach(QM_FILE ${QM_FILES})
            get_filename_component(QM_NAME "${QM_FILE}" NAME)
            file(RELATIVE_PATH QM_PATH "${CMAKE_CURRENT_BINARY_DIR}" "${QM_FILE}")
            string(APPEND TRANSLATIONS_QRC_CONTENT "    <file alias=\"${QM_NAME}\">${QM_PATH}</file>\n")
        endforeach()
        string(APPEND TRANSLATIONS_QRC_CONTENT "  </qresource>\n</RCC>\n")
        # Rewritten only when the list changes, so a configure run doesn't rebuild the resource
        file(WRITE "${TRANSLATIONS_QRC}.in" "${TRANSLATIONS_QRC_CONTENT}")
        configure_file("${TRANSLATIONS_QRC}.in" "${TRANSLATIONS_QRC}" COPYONLY)
        # Not through AUTORCC: qt5_add_resources makes the resource depend on the .qm files it lists,
        # so lrelease runs first
        qt5_add_resources(TRANSLATIONS_RESOURCE "${TRANSLATIONS_QRC}")
        target_sources(${PROJECT_NAME} PRIVATE ${QM_FILES} ${TRANSLATIONS_RESOURCE})
    else()
        # For Qt6, use qt_add_translations
        qt_add_translations(${PROJECT_NAME} TS_FILES ${TRANSLATIONS})
    endif()
else()
    message(STATUS "LinguistTools not found, skipping translations.")
endif()

# Installation rules
include(GNUInstallDirs)
install(TARGETS ${PROJECT_NAME}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    BUNDLE DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
)

install(FILES dist/linux/com.dartworklabs.Bom.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(DIRECTORY dist/linux/hicolor/ DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/bom)
install(FILES dist/linux/com.dartworklabs.Bom.appdata.xml DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)

# Include tests if requested
if(BUILD_TESTS)
    add_subdirectory(tests)
endif()
