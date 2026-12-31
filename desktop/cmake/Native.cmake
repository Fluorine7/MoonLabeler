# SPDX-License-Identifier: GPL-3.0-or-later
include("${CMAKE_CURRENT_LIST_DIR}/Download.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/OpenCVVersion.cmake")
set(deps "${CMAKE_BINARY_DIR}/deps" CACHE PATH "Native source and data cache")
file(MAKE_DIRECTORY "${deps}")
set(OpenCV_DIR "${CMAKE_BINARY_DIR}/opencv")
set(moon_cv_inputs OpenCV.cmake OpenCVVersion.cmake ../../native/minimal.cmake opencv/PRE_CREATE_MODULE_LIBRARY.cmake
    opencv/POST_CMAKE_BUILD_OPTIONS.cmake
    opencv/SiftOctaves.inl opencv/SiftGaussian.inl opencv/SiftDifference.inl
    opencv/SiftWorkspace.inl opencv/SiftCandidates.inl opencv/TriangleIndex.inl
    ../../swift/Native/TriangleIndex.hpp
    ../../swift/Native/include/StableNumerics.hpp)
list(TRANSFORM moon_cv_inputs PREPEND "${CMAKE_CURRENT_LIST_DIR}/")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${moon_cv_inputs})
set(moon_cv_stamp "${OpenCV_DIR}/.ready-repro-v1")
set(moon_cv_rebuild OFF)
foreach(input IN LISTS moon_cv_inputs)
    if("${input}" IS_NEWER_THAN "${moon_cv_stamp}")
        set(moon_cv_rebuild ON)
    endif()
endforeach()
if(moon_cv_rebuild)
    set(moon_zlib_library "${ZLIB_LIBRARY_RELEASE}")
    if(NOT moon_zlib_library)
        set(moon_zlib_library "${ZLIB_LIBRARY}")
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" "-Ddeps=${deps}"
        "-Dmoon_msvc=${MSVC}"
        "-Dmoon_zlib_include=${ZLIB_INCLUDE_DIR}" "-Dmoon_zlib_library=${moon_zlib_library}"
        "-DCMAKE_OSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}" -P "${CMAKE_CURRENT_LIST_DIR}/OpenCV.cmake"
        WORKING_DIRECTORY "${CMAKE_BINARY_DIR}" COMMAND_ERROR_IS_FATAL ANY)
endif()
find_package(OpenCV CONFIG REQUIRED COMPONENTS core imgproc flann features2d calib3d ximgproc
    PATHS "${CMAKE_BINARY_DIR}/opencv" NO_DEFAULT_PATH)
if(APPLE)
    include("${CMAKE_CURRENT_LIST_DIR}/CodecsMac.cmake")
else()
    find_package(TIFF 4.7.2 REQUIRED)
    find_package(JPEG REQUIRED)
    add_library(MoonJPEG INTERFACE)
    target_link_libraries(MoonJPEG INTERFACE JPEG::JPEG)
    find_path(fits_include fitsio.h PATH_SUFFIXES cfitsio REQUIRED)
    find_library(fits_library NAMES cfitsio REQUIRED)
endif()

moon_extract(erfa.tar.gz https://codeload.github.com/liberfa/erfa/tar.gz/refs/tags/v2.0.1
    d5469fbd0b212b3c7270c1da15c9bd82f37da9218fc89627f98283d27b416cbf erfa-2.0.1)
file(GLOB erfa_sources "${deps}/erfa-2.0.1/src/*.c")
list(FILTER erfa_sources EXCLUDE REGEX "/(t_erfa.*|erfaversion)\\.c$")
add_library(moon_erfa STATIC ${erfa_sources})
target_include_directories(moon_erfa PUBLIC "${deps}/erfa-2.0.1/src")

set(native "${CMAKE_SOURCE_DIR}/swift/Native")
add_library(MoonNative STATIC "${native}/MoonNative.cpp" "${native}/Recognition.cpp" "${native}/EyepieceEdges.cpp")
target_include_directories(MoonNative PUBLIC "${native}/include" PRIVATE "${fits_include}" ${OpenCV_INCLUDE_DIRS})
target_link_libraries(MoonNative PRIVATE moon_erfa ${OpenCV_LIBS} MoonJPEG "${fits_library}")
if(APPLE)
    if(NOT CMAKE_SYSTEM_PROCESSOR STREQUAL "arm64")
        message(FATAL_ERROR "This CSPICE package requires an Apple Silicon build.")
    endif()
    moon_extract(cspice.tar.Z https://naif.jpl.nasa.gov/pub/naif/toolkit/C/MacM1_OSX_clang_64bit/packages/cspice.tar.Z
        0deae048443e11ca4d093cac651d9785d4f2594631a183d85a3d58949f4d0aa9 cspice)
    target_include_directories(MoonNative PRIVATE "${deps}/cspice/include" "${native}/vendor/libarchive")
    target_link_libraries(MoonNative PRIVATE "${deps}/cspice/lib/cspice.a" archive)
else()
    find_path(spice_include SpiceUsr.h PATH_SUFFIXES cspice REQUIRED)
    find_library(spice_library NAMES cspice REQUIRED)
    find_package(LibArchive REQUIRED)
    target_include_directories(MoonNative PRIVATE "${spice_include}")
    target_link_libraries(MoonNative PRIVATE "${spice_library}" LibArchive::LibArchive)
endif()
