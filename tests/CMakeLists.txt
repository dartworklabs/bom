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
    ../src/bomeditcontrols.cpp
    ../src/photoresize.cpp
    ../src/bomresizer.cpp
    ../src/bomresizewindow.cpp
    ../src/qvapplication.cpp
    ../src/qvaboutdialog.cpp
    ../src/qvloadingindicator.cpp
    ../src/qvimagecore.cpp
    ../src/imageformats.cpp
    ../src/qvshortcutdialog.cpp
    ../src/actionmanager.cpp
    ../src/menusymbols.cpp
    ../src/settingsmanager.cpp
    ../src/shortcutmanager.cpp
    ../src/legacysettings.cpp
    ../src/defaultapp.cpp
    ../src/bomnoticerow.cpp
    ../src/bomdefaultappprompt.cpp
    ../src/bomupdatenotice.cpp
    ../src/bomtheme.cpp
    ../src/bomshadow.cpp
    ../src/bomglyphs.cpp
    ../src/bompillbutton.cpp
    ../src/bomemptyview.cpp
    ../src/bomcantopenview.cpp
    ../src/bomfloatingface.cpp
    ../src/bomcontrolbar.cpp
    ../src/bomtoast.cpp
    ../src/bomnotices.cpp
    ../src/bominfopanel.cpp
    ../src/photometadata.cpp
    ../src/bomrename.cpp
    ../src/bomrenamewindow.cpp
    ../src/photorotation.cpp
    ../src/bomrotationsaver.cpp
)

# Add platform-specific sources (qvcocoaphotoinfo.mm and qvcocoaorientation.mm need no window, so
# HEADLESS tests keep them)
if(WIN32)
    if(NOT NO_WIN32)
        list(APPEND TEST_SOURCES ../src/qvwin32functions.cpp)
    endif()
elseif(APPLE)
    if(NOT NO_COCOA)
        list(APPEND TEST_SOURCES ../src/qvcocoafunctions.mm ../src/defaultappmac.mm
             ../src/qvcocoaphotoinfo.mm ../src/qvcocoaorientation.mm)
    endif()
elseif(UNIX AND NOT APPLE)
    if(NOT NO_X11)
        list(APPEND TEST_SOURCES ../src/qvlinuxx11functions.cpp)
    endif()
endif()
# Resize…'s ImageIO writer needs no window either
if(APPLE AND NOT NO_COCOA)
    list(APPEND TEST_SOURCES ../src/qvcocoaresize.mm)
endif()

# Add updatechecker if enabled
if(NOT QV_DISABLE_ONLINE_VERSION_CHECK)
    list(APPEND TEST_SOURCES ../src/updatechecker.cpp)
endif()

# One test executable: the test file plus the app's sources. HEADLESS leaves out the Cocoa
# functions, for tests that make windows offscreen: they need a native window, and they write the
# app's macOS defaults.
function(qview_add_test target test_name test_source)
    cmake_parse_arguments(PARSE_ARGV 3 ARG "HEADLESS" "" "")
    set(sources ${TEST_SOURCES})
    if(ARG_HEADLESS)
        list(REMOVE_ITEM sources ../src/qvcocoafunctions.mm ../src/defaultappmac.mm)
    endif()
    add_executable(${target} ${test_source} ${sources})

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
    elseif(APPLE AND NOT NO_COCOA AND NOT ARG_HEADLESS)
        target_compile_definitions(${target} PRIVATE COCOA_LOADED)
    endif()

    if(PLATFORM_SPECIFIC_LIBS)
        target_link_libraries(${target} PRIVATE ${PLATFORM_SPECIFIC_LIBS})
    endif()

    # Add compile definitions; QV_BUILDING_TESTS turns on what the sources record only for tests
    target_compile_definitions(${target} PRIVATE
        QV_BUILDING_TESTS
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

# The image formats listed at startup, from plugin metadata without loading the plugins
qview_add_test(imageformatstests ImageFormatsTests tst_imageformatstests.cpp)
# A plugin with kimageformats HEIF's keys, whose metadata the test reads from the file
add_library(fakeheifplugin MODULE fakeheifplugin.cpp)
target_link_libraries(fakeheifplugin PRIVATE Qt${QT_VERSION_MAJOR}::Gui)
add_dependencies(imageformatstests fakeheifplugin)
target_compile_definitions(imageformatstests PRIVATE
    "FAKE_HEIF_PLUGIN=\"$<TARGET_FILE:fakeheifplugin>\"")

# How decoded images are prepared for the cache and the window's pixmap, and which images are
# preloaded; needs no screen. It starts the app, whose Cocoa functions would write its macOS
# defaults.
qview_add_test(imagecoretests ImageCoreTests tst_imagecoretests.cpp HEADLESS)
set_tests_properties(ImageCoreTests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# Starting the app and opening its first window load no image format plugin on macOS; needs no
# screen
qview_add_test(startuptests StartupTests tst_startuptests.cpp HEADLESS)
set_tests_properties(StartupTests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# The brand SVGs compiled into the app
qview_add_test(brandtests BrandTests tst_brandtests.cpp)

# The simple Settings window and the advanced dialog behind it
qview_add_test(settingswindowtests SettingsWindowTests tst_settingswindowtests.cpp)

# The menus' icons, order and wording
qview_add_test(menutests MenuTests tst_menutests.cpp)

# The info panel beside the photo, with stand-ins for the metadata reader and the place lookup. It
# shows windows, so it runs offscreen without the Cocoa functions.
qview_add_test(infopaneltests InfoPanelTests tst_infopaneltests.cpp HEADLESS)
set_tests_properties(InfoPanelTests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)
# Quitting while a metadata read is stuck: the process must end at once, well inside the timeout,
# not when the read gives up (30 s)
add_test(NAME InfoPanelQuitTests COMMAND infopaneltests)
set_tests_properties(InfoPanelQuitTests PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;BOM_INFOPANEL_QUIT_PROBE=1" TIMEOUT 20)

# Reading photo metadata with ImageIO and writing dates with NSDateFormatter, on photos the test
# writes itself; macOS only, no windows
if(APPLE AND NOT NO_COCOA)
    qview_add_test(photometadatatests PhotoMetadataTests tst_photometadatatests.cpp HEADLESS)
    target_link_libraries(photometadatatests PRIVATE "-framework CoreGraphics")
endif()

# The default shortcuts, their move from older versions' and the right-click menus. It shows
# windows and menus, so it runs offscreen without the Cocoa functions.
qview_add_test(shortcutmenutests ShortcutMenuTests tst_shortcutmenutests.cpp HEADLESS)
set_tests_properties(ShortcutMenuTests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# These also look at Bom's Korean, when lrelease can compile the catalog
if(TARGET Qt${QT_VERSION_MAJOR}::lrelease)
    set(KO_CATALOG_QM "${CMAKE_CURRENT_BINARY_DIR}/catalogs/qview_ko.qm")
    add_custom_command(OUTPUT "${KO_CATALOG_QM}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/catalogs"
        COMMAND Qt${QT_VERSION_MAJOR}::lrelease -silent "${CMAKE_CURRENT_SOURCE_DIR}/../i18n/qview_ko.ts"
            -qm "${KO_CATALOG_QM}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../i18n/qview_ko.ts"
        VERBATIM)
    add_custom_target(kocatalog DEPENDS "${KO_CATALOG_QM}")
    foreach(KO_TEST settingswindowtests menutests shortcutmenutests infopaneltests)
        add_dependencies(${KO_TEST} kocatalog)
        target_compile_definitions(${KO_TEST} PRIVATE "KO_CATALOG_QM=\"${KO_CATALOG_QM}\"")
    endforeach()
endif()

# Bom's palette, type and the appearance setting
qview_add_test(themetests ThemeTests tst_themetests.cpp)

# The bar over the photo, its notes, the photo's insets and the loading pill. It shows windows,
# so it runs offscreen without the Cocoa functions (the share menu falls back to Open With).
qview_add_test(controlbartests ControlBarTests tst_controlbartests.cpp HEADLESS)
set_tests_properties(ControlBarTests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# The photo window posed for screenshots from environment variables, which only builds for manual
# testing have: built as one (QV_TEST_IDENTITY), offscreen like the bar's tests
qview_add_test(testposetests TestPoseTests tst_testposetests.cpp HEADLESS)
target_compile_definitions(testposetests PRIVATE QV_TEST_IDENTITY)
set_tests_properties(TestPoseTests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)
# The poses are read once per run: a second run with BOM_TEST_BAR=pinned alone
add_test(NAME TestPoseTestsPinned COMMAND testposetests)
set_tests_properties(TestPoseTestsPinned PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;BOM_TESTPOSE_CASE=pinned")
# and BOM_TEST_CONTEXT_MENU, once on a photo and once on the empty window
add_test(NAME TestPoseTestsContextPhoto COMMAND testposetests)
set_tests_properties(TestPoseTestsContextPhoto PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;BOM_TESTPOSE_CASE=contextphoto")
add_test(NAME TestPoseTestsContextEmpty COMMAND testposetests)
set_tests_properties(TestPoseTestsContextEmpty PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;BOM_TESTPOSE_CASE=contextempty")
# and Rename… (BOM_TEST_OPEN=rename): opened on the photo, set and pressed, renaming copies of its
# own; and showing a made-up rename that couldn't put every photo back
add_test(NAME TestPoseTestsRename COMMAND testposetests)
set_tests_properties(TestPoseTestsRename PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;BOM_TESTPOSE_CASE=rename")
add_test(NAME TestPoseTestsRenameRecovery COMMAND testposetests)
set_tests_properties(TestPoseTestsRenameRecovery PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;BOM_TESTPOSE_CASE=renamerecovery")
# and BOM_TEST_ROTATE_NOTE, the notes after rotating a photo
foreach(ROTATE_CASE rotatesaved rotateunsaved)
    add_test(NAME TestPoseTests-${ROTATE_CASE} COMMAND testposetests)
    set_tests_properties(TestPoseTests-${ROTATE_CASE} PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;BOM_TESTPOSE_CASE=${ROTATE_CASE}")
endforeach()
# and Resize…: the sheet as chosen and its main button pressed, and the message after an Undo that
# couldn't put everything back
add_test(NAME TestPoseTestsResizeSheet COMMAND testposetests)
set_tests_properties(TestPoseTestsResizeSheet PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;BOM_TESTPOSE_CASE=resizesheet")
add_test(NAME TestPoseTestsResizeRecovery COMMAND testposetests)
set_tests_properties(TestPoseTestsResizeRecovery PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;BOM_TESTPOSE_CASE=resizerecovery")

# The empty window's guide, the shared glyphs and shadows, and no welcome dialog
qview_add_test(emptyviewtests EmptyViewTests tst_emptyviewtests.cpp)

# What a window shows for a file it can't open, and why. It shows windows, so it runs offscreen
# without the Cocoa functions, like the bar's tests.
qview_add_test(cantopentests CantOpenTests tst_cantopentests.cpp HEADLESS)
set_tests_properties(CantOpenTests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)
# In Bom's Korean too, when lrelease can compile the catalog
if(TARGET kocatalog)
    add_dependencies(cantopentests kocatalog)
    target_compile_definitions(cantopentests PRIVATE "KO_CATALOG_QM=\"${KO_CATALOG_QM}\"")
endif()

# The About window, its update states and the open source notices; it makes windows offscreen.
# Its main() makes points pixels, as on macOS; a second run checks every catalog at 96 DPI, and a
# nightly build of it checks the build number in the version line. The catalogs are the app's.
qview_add_test(abouttests AboutTests tst_abouttests.cpp HEADLESS)
qview_add_test(aboutnightlytests AboutNightlyTests tst_abouttests.cpp HEADLESS)
target_compile_definitions(aboutnightlytests PRIVATE "NIGHTLY=\"2026-12-03.1\"")
add_test(NAME AboutTests96 COMMAND abouttests)
set_tests_properties(AboutTests AboutNightlyTests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)
set_tests_properties(AboutTests96 PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_FONT_DPI=96")
foreach(target abouttests aboutnightlytests)
    target_compile_definitions(${target} PRIVATE
        "QV_TRANSLATIONS_DIR=\"${CMAKE_BINARY_DIR}\""
        "QV_TESTS_DATA_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/data\"")
    if(TARGET ${PROJECT_NAME}_lrelease)
        add_dependencies(${target} ${PROJECT_NAME}_lrelease)
    endif()
endforeach()

# The packaging gate for the open source notices (dist/scripts/check-notices.py), on stub apps
# from the bundle lists in data/ and on notices wrong in one way each
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME CheckNoticesTests
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_check_notices.py)
endif()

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

# "Open Photos with Bom": the controller against a stand-in for LaunchServices, the Settings row
# and the empty window's prompt. It shows windows, so it runs offscreen without the Cocoa
# functions, built as a build for manual testing (QV_TEST_IDENTITY) to check what those may do.
qview_add_test(defaultapptests DefaultAppTests tst_defaultapptests.cpp HEADLESS)
target_compile_definitions(defaultapptests PRIVATE QV_TEST_IDENTITY)
set_tests_properties(DefaultAppTests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)
# Again where points are pixels, as on macOS: the Settings window's height and the prompt's room
add_test(NAME DefaultAppTests72 COMMAND defaultapptests)
set_tests_properties(DefaultAppTests72 PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_FONT_DPI=72")
if(TARGET kocatalog)
    add_dependencies(defaultapptests kocatalog)
    target_compile_definitions(defaultapptests PRIVATE "KO_CATALOG_QM=\"${KO_CATALOG_QM}\"")
endif()

# Deleting: to the Trash without asking, then "Moved to Trash · Undo"; a folder without a Trash
# still asks to delete at once. Against a stand-in Trash, offscreen without the Cocoa functions.
qview_add_test(deletetests DeleteTests tst_deletetests.cpp HEADLESS)
set_tests_properties(DeleteTests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# Resize… (spec §6.15): sizes, copy names, the work against a stand-in Trash (Undo, stopping, a
# folder without a Trash) and the window, in English and Bom's Korean. It shows windows, so it runs
# offscreen without the Cocoa functions (photos go through Qt's writer).
qview_add_test(resizetests ResizeTests tst_resizetests.cpp HEADLESS)
set_tests_properties(ResizeTests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)
# Again where points are pixels, as on macOS: the window as captured, 460 wide
add_test(NAME ResizeTests72 COMMAND resizetests)
set_tests_properties(ResizeTests72 PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_FONT_DPI=72")
if(TARGET kocatalog)
    add_dependencies(resizetests kocatalog)
    target_compile_definitions(resizetests PRIVATE "KO_CATALOG_QM=\"${KO_CATALOG_QM}\"")
endif()
# ImageIO's smaller photos keep what the photo says (date taken, camera, place) and come out upright
# at exactly their size; on photos the test writes, no windows
if(APPLE AND NOT NO_COCOA)
    qview_add_test(resizefiletests ResizeFileTests tst_resizefiletests.cpp HEADLESS)
    target_link_libraries(resizefiletests PRIVATE "-framework CoreGraphics")
endif()

# Word of a newer version: no dialog, About as it was, and the empty window's notice after the
# default app offer. Built as a build for manual testing (QV_TEST_IDENTITY), whose BOM_TEST_UPDATE
# answers update checks without going online; offscreen without the Cocoa functions.
if(NOT QV_DISABLE_ONLINE_VERSION_CHECK)
    qview_add_test(updatenoticetests UpdateNoticeTests tst_updatenoticetests.cpp HEADLESS)
    target_compile_definitions(updatenoticetests PRIVATE QV_TEST_IDENTITY)
    set_tests_properties(UpdateNoticeTests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)
endif()

# Rename… by a rule: the names, clashes, renaming all or nothing and Undo, and the window over a
# photo window. Only on files it writes itself, with a stand-in for the dates photos say they were
# taken; offscreen without the Cocoa functions.
qview_add_test(renametests RenameTests tst_renametests.cpp HEADLESS)
set_tests_properties(RenameTests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)
# On a 1440×900 screen (Qt 6's offscreen screens can be set from a file), where the list shows six
# lines; the default offscreen screen is shorter than a laptop's
if(QT_VERSION_MAJOR GREATER_EQUAL 6)
    add_test(NAME RenameTestsTallScreen COMMAND renametests windowGeometry windowReadsThumbnails)
    set_tests_properties(RenameTestsTallScreen PROPERTIES ENVIRONMENT
        "QT_QPA_PLATFORM=offscreen:configfile=${CMAKE_CURRENT_SOURCE_DIR}/data/offscreen-1440x900.json;BOM_RENAME_TALL_SCREEN=1")
endif()

# Rotating: the turn is the photo's, saved to its file on macOS ("Rotated · Undo"), or on screen
# only, with a note where the file can't keep it. Against a stand-in writer (and ImageIO itself
# where the Cocoa functions are built), offscreen without the Cocoa window functions.
qview_add_test(rotatesavetests RotateSaveTests tst_rotatesavetests.cpp HEADLESS)
set_tests_properties(RotateSaveTests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)
if(APPLE AND NOT NO_COCOA)
    target_compile_definitions(rotatesavetests PRIVATE BOM_TEST_IMAGEIO)
    target_link_libraries(rotatesavetests PRIVATE "-framework CoreGraphics")
    # Turning photos in their files with ImageIO, on photos the test writes; no windows
    qview_add_test(rotationfiletests RotationFileTests tst_rotationfiletests.cpp HEADLESS)
    target_link_libraries(rotationfiletests PRIVATE "-framework CoreGraphics")
endif()

if(TARGET kocatalog)
    foreach(KO_TEST deletetests updatenoticetests rotatesavetests renametests)
        if(TARGET ${KO_TEST})
            add_dependencies(${KO_TEST} kocatalog)
            target_compile_definitions(${KO_TEST} PRIVATE "KO_CATALOG_QM=\"${KO_CATALOG_QM}\"")
        endif()
    endforeach()
endif()

# The Info.plist macOS reads: the document types Bom is a viewer of. The build's own on macOS;
# elsewhere the same template filled in here.
if(APPLE)
    set(INFO_PLIST "${CMAKE_BINARY_DIR}/Info.plist")
else()
    set(INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/Info.plist")
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/../dist/mac/Info.plist.in" "${INFO_PLIST}" @ONLY)
endif()
add_executable(infoplisttests tst_infoplisttests.cpp ../src/defaultapp.cpp)
target_include_directories(infoplisttests PRIVATE ../src)
target_link_libraries(infoplisttests PRIVATE
    Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Test)
target_compile_definitions(infoplisttests PRIVATE "INFO_PLIST=\"${INFO_PLIST}\""
    "I18N_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/../i18n\"")
add_test(NAME InfoPlistTests COMMAND infoplisttests)
find_program(PLUTIL plutil)
if(PLUTIL)
    add_test(NAME InfoPlistLint COMMAND ${PLUTIL} -lint "${INFO_PLIST}")
endif()
