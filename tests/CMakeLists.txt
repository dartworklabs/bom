# Tests for qView
# This CMakeLists.txt should be included by the parent project

# Find Qt Test component and other dependencies
find_package(Qt${QT_VERSION_MAJOR} COMPONENTS Core Gui Network Widgets Svg Test REQUIRED)

# Get the same source files as the main project
set(TEST_SOURCES
    ../src/mainwindow.cpp
    ../src/openwith.cpp
    ../src/qvgraphicsview.cpp
    ../src/qvoptionsdialog.cpp
    ../src/bomsettingswindow.cpp
    ../src/bomcontrols.cpp
    ../src/bomlineicons.cpp
    ../src/qvapplication.cpp
    ../src/qvaboutdialog.cpp
    ../src/qvrenamedialog.cpp
    ../src/qvwelcomedialog.cpp
    ../src/qvinfodialog.cpp
    ../src/qvloadingindicator.cpp
    ../src/qvimagecore.cpp
    ../src/qvshortcutdialog.cpp
    ../src/actionmanager.cpp
    ../src/settingsmanager.cpp
    ../src/shortcutmanager.cpp
    ../src/legacysettings.cpp
    ../src/bomtheme.cpp
)

# Add platform-specific sources
if(WIN32)
    if(NOT NO_WIN32)
        list(APPEND TEST_SOURCES ../src/qvwin32functions.cpp)
    endif()
elseif(APPLE)
    if(NOT NO_COCOA)
        list(APPEND TEST_SOURCES ../src/qvcocoafunctions.mm)
    endif()
elseif(UNIX AND NOT APPLE)
    if(NOT NO_X11)
        list(APPEND TEST_SOURCES ../src/qvlinuxx11functions.cpp)
    endif()
endif()

# Add updatechecker if enabled
if(NOT QV_DISABLE_ONLINE_VERSION_CHECK)
    list(APPEND TEST_SOURCES ../src/updatechecker.cpp)
endif()

# One test executable: the test file plus the app's sources
function(qview_add_test target test_name test_source)
    add_executable(${target} ${test_source} ${TEST_SOURCES})

    # Add include directory for source headers
    target_include_directories(${target} PRIVATE ../src)

    # Add Qt resources
    set(TEST_RESOURCES ../resources/resources.qrc)
    target_sources(${target} PRIVATE ${TEST_RESOURCES})

    # Link to Qt libraries
    target_link_libraries(${target} PRIVATE
        Qt${QT_VERSION_MAJOR}::Core
        Qt${QT_VERSION_MAJOR}::Gui
        Qt${QT_VERSION_MAJOR}::Network
        Qt${QT_VERSION_MAJOR}::Widgets
        Qt${QT_VERSION_MAJOR}::Svg
        Qt${QT_VERSION_MAJOR}::Test
    )

    # Platform-specific libraries
    if(WIN32 AND NOT NO_WIN32)
        target_compile_definitions(${target} PRIVATE WIN32_LOADED)
    elseif(APPLE AND NOT NO_COCOA)
        target_compile_definitions(${target} PRIVATE COCOA_LOADED)
    endif()

    if(PLATFORM_SPECIFIC_LIBS)
        target_link_libraries(${target} PRIVATE ${PLATFORM_SPECIFIC_LIBS})
    endif()

    # Add compile definitions
    target_compile_definitions(${target} PRIVATE
        "VERSION=${PROJECT_VERSION}"
        "QV_VERSION_STRING=\"${PROJECT_VERSION}\""
        "QV_GITHUB_REPO=\"${QV_GITHUB_REPO}\""
        QT_DEPRECATED_WARNINGS
        QT_NO_FOREACH
    )

    if(QV_DISABLE_ONLINE_VERSION_CHECK)
        target_compile_definitions(${target} PRIVATE QV_DISABLE_ONLINE_VERSION_CHECK)
    endif()

    # Add the test
    add_test(NAME ${test_name} COMMAND ${target})
endfunction()

qview_add_test(actionmanagertests ActionManagerTests tst_actionmanagertests.cpp)

# The brand SVGs compiled into the app
qview_add_test(brandtests BrandTests tst_brandtests.cpp)

# The simple Settings window and the advanced dialog behind it, also in Korean when lrelease can
# compile the catalog
qview_add_test(settingswindowtests SettingsWindowTests tst_settingswindowtests.cpp)
if(TARGET Qt${QT_VERSION_MAJOR}::lrelease)
    set(KO_CATALOG_QM "${CMAKE_CURRENT_BINARY_DIR}/catalogs/qview_ko.qm")
    add_custom_command(OUTPUT "${KO_CATALOG_QM}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/catalogs"
        COMMAND Qt${QT_VERSION_MAJOR}::lrelease -silent "${CMAKE_CURRENT_SOURCE_DIR}/../i18n/qview_ko.ts"
            -qm "${KO_CATALOG_QM}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../i18n/qview_ko.ts"
        VERBATIM)
    target_sources(settingswindowtests PRIVATE "${KO_CATALOG_QM}")
    target_compile_definitions(settingswindowtests PRIVATE "KO_CATALOG_QM=\"${KO_CATALOG_QM}\"")
endif()

# Bom's palette, type and the appearance setting
qview_add_test(themetests ThemeTests tst_themetests.cpp)

# First-run import of qView's settings
add_executable(legacysettingstests tst_legacysettingstests.cpp ../src/legacysettings.cpp)
target_include_directories(legacysettingstests PRIVATE ../src)
target_link_libraries(legacysettingstests PRIVATE Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Test)
add_test(NAME LegacySettingsTests COMMAND legacysettingstests)

# Which of Qt's own catalogs the app loads, against small stand-ins of them built with lrelease
add_executable(translationtests tst_translationtests.cpp ../src/settingsmanager.cpp)
target_include_directories(translationtests PRIVATE ../src)
target_link_libraries(translationtests PRIVATE Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Test)
add_test(NAME TranslationTests COMMAND translationtests)
if(TARGET Qt${QT_VERSION_MAJOR}::lrelease)
    set(QT_CATALOGS_DIR "${CMAKE_CURRENT_BINARY_DIR}/qtcatalogs")
    set(QT_CATALOGS "")
    foreach(QT_CATALOG qtbase/qtbase_ko aggregate/qt_ko single/qt_ko)
        set(QT_CATALOG_TS "${CMAKE_CURRENT_SOURCE_DIR}/data/qtcatalogs/${QT_CATALOG}.ts")
        set(QT_CATALOG_QM "${QT_CATALOGS_DIR}/${QT_CATALOG}.qm")
        get_filename_component(QT_CATALOG_QM_DIR "${QT_CATALOG_QM}" DIRECTORY)
        add_custom_command(OUTPUT "${QT_CATALOG_QM}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${QT_CATALOG_QM_DIR}"
            COMMAND Qt${QT_VERSION_MAJOR}::lrelease -silent "${QT_CATALOG_TS}" -qm "${QT_CATALOG_QM}"
            DEPENDS "${QT_CATALOG_TS}"
            VERBATIM)
        list(APPEND QT_CATALOGS "${QT_CATALOG_QM}")
    endforeach()
    target_sources(translationtests PRIVATE ${QT_CATALOGS})
    target_compile_definitions(translationtests PRIVATE "QT_CATALOGS_DIR=\"${QT_CATALOGS_DIR}\"")
endif()

# How release tags read as versions for the update check, and how a reply to it is handled
if(NOT QV_DISABLE_ONLINE_VERSION_CHECK)
    qview_add_test(updatecheckertests UpdateCheckerTests tst_updatecheckertests.cpp)
endif()

# macOS trackpad input as Qt 6 delivers it: swipes are handled on macOS only, and the native
# gesture event constructor the tests use arrived in Qt 6.2
if(APPLE AND QT_VERSION_MAJOR GREATER_EQUAL 6 AND Qt6_VERSION VERSION_GREATER_EQUAL 6.2)
    qview_add_test(graphicsviewtests GraphicsViewTests tst_graphicsviewtests.cpp)
endif()
