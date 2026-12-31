# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.24)
if(CMAKE_HOST_APPLE)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "14.4" CACHE STRING "Minimum supported macOS")
endif()
project(MoonLabelerDesktop VERSION 0.13.0 LANGUAGES C CXX)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/vcpkg.json")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/vcpkg.json" moon_manifest)
string(JSON moon_manifest_version GET "${moon_manifest}" version-string)
if(NOT moon_manifest_version STREQUAL PROJECT_VERSION)
    message(FATAL_ERROR "vcpkg.json and the desktop version ${PROJECT_VERSION} must agree.")
endif()
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(MSVC)
    # ERFA is the C target. MSVC rejects its static arithmetic initializers
    # under /fp:strict (C2099). Keep strict mode for all of our C++ code.
    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/utf-8> $<$<COMPILE_LANGUAGE:C,CXX>:/bigobj>
                        $<$<COMPILE_LANGUAGE:C>:/fp:precise> $<$<COMPILE_LANGUAGE:CXX>:/fp:strict>)
    add_compile_definitions(NOMINMAX _USE_MATH_DEFINES _CRT_SECURE_NO_WARNINGS)
else()
    # Fit and projection thresholds must see the same rounding on ARM and x64.
    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX,OBJCXX>:-ffp-contract=off>)
endif()
include(CTest)
find_package(Qt6 6.8 REQUIRED COMPONENTS Widgets Concurrent Network)
find_package(ZLIB REQUIRED)
include(desktop/cmake/Native.cmake)
include(desktop/cmake/Resources.cmake)

add_library(MoonEditor STATIC
    desktop/src/Catalog.cpp desktop/src/CatalogUpdate.cpp desktop/src/References.cpp
    desktop/src/Project.cpp desktop/src/Registration.cpp desktop/src/Map.cpp desktop/src/Png.cpp
    desktop/src/Scene.cpp desktop/src/Canvas.cpp desktop/src/Window.cpp
    desktop/src/Toolbar.cpp desktop/src/EditorHelp.cpp
    desktop/src/CalibrationPanel.cpp desktop/src/AnnotationPanel.cpp desktop/src/ReferencePanel.cpp)
set_target_properties(MoonEditor PROPERTIES AUTOMOC ON)
target_compile_definitions(MoonEditor PUBLIC MOONLABELER_DESKTOP_VERSION="${PROJECT_VERSION}")
target_include_directories(MoonEditor PUBLIC desktop/src)
target_link_libraries(MoonEditor PUBLIC MoonNative Qt6::Widgets Qt6::Concurrent Qt6::Network TIFF::TIFF)
target_include_directories(MoonEditor SYSTEM PRIVATE ${OpenCV_INCLUDE_DIRS})
target_link_libraries(MoonEditor PRIVATE opencv_imgproc ZLIB::ZLIB)
include(desktop/cmake/TerrainCompute.cmake)
if(NOT MSVC)
    target_compile_options(MoonEditor PRIVATE -Wall -Wextra)
endif()

qt_add_executable(MoonLabeler WIN32 MACOSX_BUNDLE desktop/src/main.cpp)
if(APPLE)
    set(icon "${CMAKE_SOURCE_DIR}/desktop/icons/moonlabeler.icns")
    target_sources(MoonLabeler PRIVATE "${icon}")
    set_source_files_properties("${icon}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    set_property(TARGET MoonLabeler PROPERTY MACOSX_BUNDLE_ICON_FILE moonlabeler.icns)
endif()
set_target_properties(MoonLabeler PROPERTIES
    MACOSX_BUNDLE_GUI_IDENTIFIER org.fluorine.MoonLabelerDesktop
    MACOSX_BUNDLE_BUNDLE_NAME MoonLabeler
    MACOSX_BUNDLE_COPYRIGHT "Copyright © 2026 Fluorine Zhu"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}")
target_link_libraries(MoonLabeler PRIVATE MoonEditor)
moon_add_resources(MoonLabeler)
# The Windows cross-build also consumes this resource from the host build.
configure_file(desktop/icons/version.rc.in version.rc @ONLY)
if(WIN32)
    set_target_properties(MoonLabeler PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
    target_sources(MoonLabeler PRIVATE desktop/utf8.manifest desktop/icons/windows.rc "${CMAKE_CURRENT_BINARY_DIR}/version.rc")
    target_include_directories(MoonLabeler PRIVATE desktop/icons)
endif()
if(BUILD_TESTING)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    qt_add_executable(MoonTests desktop/tests/Tests.cpp)
    if(WIN32)
        set_target_properties(MoonTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test-bin")
        target_sources(MoonTests PRIVATE desktop/utf8.manifest)
    endif()
    set_target_properties(MoonTests PROPERTIES AUTOMOC ON MACOSX_BUNDLE OFF WIN32_EXECUTABLE OFF)
    target_link_libraries(MoonTests PRIVATE MoonEditor Qt6::Test)
    target_include_directories(MoonTests SYSTEM PRIVATE ${OpenCV_INCLUDE_DIRS})
    target_compile_definitions(MoonTests PRIVATE MOON_FIXTURES="${CMAKE_SOURCE_DIR}/swift/Tests/MoonCoreTests/Fixtures")
    add_dependencies(MoonTests MoonLabeler)
    if(WIN32)
        # QtTest may route its console logger to the Windows debugger. Keep a
        # separate, flushed log in the build tree for unattended MSVC runs.
        add_test(NAME desktop COMMAND MoonTests -v1 -o -,txt -o desktop-tests.txt,txt)
    else()
        add_test(NAME desktop COMMAND MoonTests)
    endif()
    add_test(NAME launch COMMAND MoonLabeler --check)
    set(test_env "QT_QPA_PLATFORM=offscreen;MOONLABELER_DATA=${moon_runtime_data}")
    if(MOON_QT_IMAGE_PLUGINS)
        list(APPEND test_env "QT_PLUGIN_PATH=${MOON_QT_IMAGE_PLUGINS}")
    endif()
    set_tests_properties(desktop launch PROPERTIES ENVIRONMENT "${test_env}" TIMEOUT 180)
    if(TARGET Qt6::QOffscreenIntegrationPlugin)
        set_tests_properties(desktop launch PROPERTIES ENVIRONMENT_MODIFICATION
            "QT_PLUGIN_PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::QOffscreenIntegrationPlugin>/..")
    endif()
endif()

foreach(executable MoonLabeler MoonTests)
    if(TARGET ${executable})
        qt_add_resources(${executable} controls PREFIX "/ui"
            BASE "${CMAKE_SOURCE_DIR}/desktop/icons"
            FILES desktop/icons/check_dark.png)
        qt_add_resources(${executable} arrows PREFIX "/ui"
            BASE "${CMAKE_SOURCE_DIR}/desktop/icons"
            FILES desktop/icons/up.xpm desktop/icons/down.xpm)
    endif()
endforeach()

install(TARGETS MoonLabeler BUNDLE DESTINATION . RUNTIME DESTINATION bin)
if(WIN32)
    install(DIRECTORY "${moon_runtime_data}/" DESTINATION bin/data)
    # vcpkg copies the non-Qt runtime, including the scientific libraries, next to the executable.
    install(DIRECTORY "$<TARGET_FILE_DIR:MoonLabeler>/" DESTINATION bin FILES_MATCHING
        PATTERN "*.dll" PATTERN "Qt6Test*.dll" EXCLUDE)
    if(VCPKG_INSTALLED_DIR)
        set(ports "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
        # Extra codecs are loaded via plugins and may not appear in the executable's imports.
        install(DIRECTORY "${ports}/bin/" DESTINATION bin FILES_MATCHING
            PATTERN "*.dll" PATTERN "Qt6*.dll" EXCLUDE)
        install(DIRECTORY "${ports}/share/" DESTINATION bin/licenses FILES_MATCHING PATTERN "copyright")
    endif()
    qt_generate_deploy_app_script(TARGET MoonLabeler OUTPUT_SCRIPT deploy_script NO_TRANSLATIONS
        DEPLOY_TOOL_OPTIONS --include-plugins qoffscreen,qjpeg,qtiff,qwebp)
elseif(APPLE)
    include(desktop/cmake/DeployMac.cmake)
endif()
install(SCRIPT "${deploy_script}")
