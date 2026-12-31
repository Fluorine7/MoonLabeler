# SPDX-License-Identifier: GPL-3.0-or-later
# Whitelist runtime plugins. A developer's Qt installation can also contain
# PDF/QML and virtual-keyboard plugins that pull in unrelated frameworks.
if(TARGET Qt6::qtpaths)
    get_target_property(qtpaths Qt6::qtpaths IMPORTED_LOCATION)
endif()
if(NOT qtpaths)
    find_program(qtpaths NAMES qtpaths6 qtpaths REQUIRED)
endif()
execute_process(COMMAND "${qtpaths}" --plugin-dir OUTPUT_VARIABLE plugin_dir
                OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
set(MOON_QT_IMAGE_PLUGINS "" CACHE PATH "Optional Qt Image Formats plugins root")
set(extra_binaries "")
foreach(plugin platforms/qcocoa platforms/qoffscreen styles/qmacstyle
               imageformats/qjpeg imageformats/qtiff imageformats/qmacheif imageformats/qwebp
               networkinformation/qapplenetworkinformation tls/qsecuretransportbackend)
    get_filename_component(kind "${plugin}" DIRECTORY)
    get_filename_component(name "${plugin}" NAME)
    set(path "${kind}/lib${name}.dylib")
    if(MOON_QT_IMAGE_PLUGINS AND EXISTS "${MOON_QT_IMAGE_PLUGINS}/${path}")
        set(src "${MOON_QT_IMAGE_PLUGINS}/${path}")
    elseif(EXISTS "${plugin_dir}/${path}")
        set(src "${plugin_dir}/${path}")
    elseif(name MATCHES "^(qwebp|qmacheif|qmacstyle|qapplenetworkinformation)$")
        continue()
    else()
        message(FATAL_ERROR "Missing Qt plugin ${path} under ${plugin_dir}. Install Qt Image Formats for this Qt SDK.")
    endif()
    file(REAL_PATH "${src}" resolved_plugin)
    install(FILES "${resolved_plugin}" DESTINATION "MoonLabeler.app/Contents/PlugIns/${kind}" RENAME "lib${name}.dylib")
    list(APPEND extra_binaries "-executable=MoonLabeler.app/Contents/PlugIns/${path}")
endforeach()
# Cocoa anchors the prefix at Contents. A headless process without bundle
# discovery can instead start at Contents/MacOS. Keep both paths in the bundle.
file(WRITE "${CMAKE_BINARY_DIR}/deploy-config/qt.conf" "[Paths]\nPrefix = .\nPlugins = PlugIns, ../PlugIns\n")
install(FILES "${CMAKE_BINARY_DIR}/deploy-config/qt.conf" DESTINATION MoonLabeler.app/Contents/Resources)
install(FILES "${deps}/tiff-4.7.2/LICENSE.md" DESTINATION MoonLabeler.app/Contents/Resources RENAME TIFF.md)
qt_generate_deploy_app_script(TARGET MoonLabeler OUTPUT_SCRIPT deploy_script NO_TRANSLATIONS
    NO_PLUGINS DEPLOY_TOOL_OPTIONS ${extra_binaries})
