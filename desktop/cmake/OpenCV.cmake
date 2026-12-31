# SPDX-License-Identifier: GPL-3.0-or-later
# Match the tested MoonNative revision and build just the EdgeDrawing contrib sources.
# Run via cmake -P from a build directory with a native compiler on PATH.
cmake_minimum_required(VERSION 3.24)
include("${CMAKE_CURRENT_LIST_DIR}/Download.cmake")
if(NOT deps)
    set(deps "${CMAKE_CURRENT_BINARY_DIR}/deps")
endif()
file(MAKE_DIRECTORY "${deps}")
include("${CMAKE_CURRENT_LIST_DIR}/OpenCVVersion.cmake")
moon_extract(opencv.tar.gz "https://codeload.github.com/opencv/opencv/tar.gz/${cv}"
    7a75663094ebd50bf212928423a24394e29d751db878044ad015ba28546a59db "opencv-${cv}")
moon_extract(opencv_contrib.tar.gz "https://codeload.github.com/opencv/opencv_contrib/tar.gz/${contrib}"
    c96663affc1e6125fc5b630539db83f5bcff19f911c2bbc40e9b7566f86508c9 "opencv_contrib-${contrib}")
set(upstream "${deps}/opencv_contrib-${contrib}/modules/ximgproc")
set(edge "${deps}/edgedrawing")
file(MAKE_DIRECTORY "${edge}/src" "${edge}/include/opencv2/ximgproc")
foreach(source edge_drawing.cpp edge_drawing_common.hpp precomp.hpp)
    configure_file("${upstream}/src/${source}" "${edge}/src/${source}" COPYONLY)
endforeach()
configure_file("${upstream}/include/opencv2/ximgproc/edge_drawing.hpp"
    "${edge}/include/opencv2/ximgproc/edge_drawing.hpp" COPYONLY)
if(NOT EXISTS "${edge}/CMakeLists.txt")
    file(WRITE "${edge}/include/opencv2/ximgproc.hpp" "#pragma once\n#include <opencv2/ximgproc/edge_drawing.hpp>\n")
    file(WRITE "${edge}/CMakeLists.txt" "set(the_description EdgeDrawing)\nocv_define_module(ximgproc opencv_core opencv_imgproc)\n")
endif()
if(APPLE)
    list(APPEND extra -DWITH_JPEG=ON -DBUILD_JPEG=ON
        "-DCMAKE_OSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}")
endif()
# Match the editor's floating point policy. An AVX/NEON-specific reduction
# can change which descriptor wins a match before RANSAC even starts.
if(moon_msvc)
    set(moon_fp /fp:strict)
    set(moon_cxx "/EHsc /GR ${moon_fp}")
    # This sub-build runs without the vcpkg toolchain. Use the parent's zlib
    # instead of linking both OpenCV's static copy and the DLL import library.
    list(APPEND extra -DBUILD_ZLIB=OFF -DCMAKE_REQUIRE_FIND_PACKAGE_ZLIB=ON
         "-DZLIB_INCLUDE_DIR:PATH=${moon_zlib_include}"
         "-DZLIB_LIBRARY:FILEPATH=${moon_zlib_library}")
else()
    set(moon_fp -ffp-contract=off)
    set(moon_cxx "${moon_fp}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -S "${deps}/opencv-${cv}" -B opencv -G Ninja
    -C "${CMAKE_CURRENT_LIST_DIR}/../../native/minimal.cmake"
    -DBUILD_LIST=core,imgproc,flann,features2d,calib3d,ximgproc
    -DBUILD_opencv_python3=OFF -DBUILD_opencv_python_bindings_generator=OFF
    -DBUILD_opencv_python_tests=OFF -DOPENCV_PYTHON_SKIP_DETECTION=ON
    -DCPU_DISPATCH= -DCV_ENABLE_INTRINSICS=OFF -DWITH_IPP=OFF -DENABLE_FAST_MATH=OFF
    "-DOPENCV_CMAKE_HOOKS_DIR=${CMAKE_CURRENT_LIST_DIR}/opencv"
    "-DCMAKE_CXX_FLAGS=${moon_cxx}" "-DCMAKE_C_FLAGS=${moon_fp}"
    -DBUILD_WITH_STATIC_CRT=OFF -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DWITH_ADE=OFF ${extra}
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON "-DOPENCV_EXTRA_MODULES_PATH=${edge}"
    COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" --build opencv COMMAND_ERROR_IS_FATAL ANY)
file(TOUCH "${CMAKE_CURRENT_BINARY_DIR}/opencv/.ready-repro-v1")
