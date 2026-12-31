# SPDX-License-Identifier: GPL-3.0-or-later
set(resources "${CMAKE_SOURCE_DIR}/swift/Sources/MoonCore/Resources")
set(moon_data_files "")
foreach(name catalog.json landing_sites.json feature_details.json feature_paths.json
             STCharacters.txt STPhrases.txt TWVariants.txt ui_zh_TW.json ui_en.json
             demo.moonlabel moon_albedo_2k.jpg moon_albedo_2k.provenance.json synthetic-moon.png
             delta-t.json naif0012.tls moon_080317.tf pck00008.tpc)
    list(APPEND moon_data_files "${resources}/${name}")
endforeach()
# The application and the headless exporter use the same static outlines.
# Package both licenses beside the fonts on both platforms.
foreach(family Sans Serif)
    foreach(part Regular.ttf Bold.ttf OFL.txt)
        set(face "${CMAKE_SOURCE_DIR}/desktop/fonts/MoonLabeler${family}-${part}")
        if(NOT EXISTS "${face}")
            message(FATAL_ERROR "Missing annotation font resource: ${face}. Restore desktop/fonts from the source checkout.")
        endif()
        list(APPEND moon_data_files "${face}")
    endforeach()
endforeach()
# The UI fallback shares MoonLabelerSans-OFL.txt and is independent of SVG fonts.
list(APPEND moon_data_files "${CMAKE_SOURCE_DIR}/desktop/fonts/MoonLabelerUI-Regular.ttf")
function(moon_science name folder url digest)
    foreach(root "${resources}" "${CMAKE_SOURCE_DIR}/.cache/${folder}" "${deps}/data")
        if(EXISTS "${root}/${name}")
            list(APPEND moon_data_files "${root}/${name}")
            set(moon_data_files "${moon_data_files}" PARENT_SCOPE)
            return()
        endif()
    endforeach()
    file(MAKE_DIRECTORY "${deps}/data")
    moon_download("${deps}/data/${name}" "${url}/${name}" "${digest}")
    set(moon_data_files "${moon_data_files};${deps}/data/${name}" PARENT_SCOPE)
endfunction()
moon_science(de421.bsp ephemeris https://ssd.jpl.nasa.gov/ftp/eph/planets/bsp
    a20a7139da04cbc462454634918e9a9ca69127044e2cc9d4f9c16e238d2deedc)
moon_science(moon_pa_de421_1900-2050.bpc ephemeris https://naif.jpl.nasa.gov/pub/naif/generic_kernels/pck
    656f90616403d75a75f0cd6c8830fc5b44f8cb4facb5ccb8915e752b397520cf)
moon_science(LDEM_16.IMG terrain https://imbrium.mit.edu/DATA/LOLA_GDR/CYLINDRICAL/IMG
    a511e40d7a3ea3275945b4da2a1df377133264fab0be94b7434b1cf8907254cb)
moon_science(LDEM_16.LBL terrain https://imbrium.mit.edu/DATA/LOLA_GDR/CYLINDRICAL/IMG
    9aef29463ccc6ed3a3fbe0df3ecd830a99c69e16b564f455507dee2697096579)
file(GLOB notices "${CMAKE_SOURCE_DIR}/swift/Licenses/*")
list(APPEND moon_data_files "${CMAKE_SOURCE_DIR}/LICENSE" "${CMAKE_SOURCE_DIR}/ACKNOWLEDGEMENTS.md"
     "${CMAKE_SOURCE_DIR}/desktop/THIRD_PARTY_NOTICES.md" "${CMAKE_SOURCE_DIR}/desktop/LGPL-3.0.txt"
     "${CMAKE_SOURCE_DIR}/swift/DATA_SOURCES.md" ${notices})
set(cv_root "${deps}/opencv-${cv}")
set(contrib_root "${deps}/opencv_contrib-${contrib}")
file(READ "${cv_root}/modules/core/src/softfloat.cpp" softfloat LIMIT 8192)
string(FIND "${softfloat}" "#include" pos)
string(SUBSTRING "${softfloat}" 0 ${pos} softfloat_notice)
set(licenses "${CMAKE_BINARY_DIR}/licenses")
file(MAKE_DIRECTORY "${licenses}")
file(CONFIGURE OUTPUT "${licenses}/SoftFloat.txt" CONTENT "@softfloat_notice@" @ONLY)
configure_file("${contrib_root}/LICENSE" "${licenses}/OpenCV-contrib.txt" COPYONLY)
configure_file("${contrib_root}/modules/ximgproc/src/precomp.hpp" "${licenses}/ximgproc.txt" COPYONLY)
configure_file("${cv_root}/3rdparty/zlib/zlib.h" "${licenses}/zlib.txt" COPYONLY)
foreach(suffix "" ".KAZE" ".AKAZE")
    configure_file("${cv_root}/modules/features2d/src/kaze/LICENSE${suffix}" "${licenses}/KAZE${suffix}.txt" COPYONLY)
endforeach()
file(GLOB cv_notices "${licenses}/*.txt")
list(APPEND moon_data_files ${cv_notices} "${cv_root}/modules/features2d/3rdparty/mscr/chi_table_LICENSE.txt")
function(moon_add_resources target)
    if(APPLE)
        target_sources(${target} PRIVATE ${moon_data_files})
        set_source_files_properties(${moon_data_files} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
        set(moon_runtime_data "$<TARGET_BUNDLE_CONTENT_DIR:${target}>/Resources" PARENT_SCOPE)
    else()
        set(data "$<TARGET_FILE_DIR:${target}>/data")
        # Ninja must re-run the copy step even for a resource-only edit.
        set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${moon_data_files}")
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${data}"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${moon_data_files} "${data}" VERBATIM)
        set(moon_runtime_data "${data}" PARENT_SCOPE)
    endif()
endfunction()
