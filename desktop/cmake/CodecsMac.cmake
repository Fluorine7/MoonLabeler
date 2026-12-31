# SPDX-License-Identifier: GPL-3.0-or-later
# Build against the target SDK. A local package-manager bottle can require a
# newer macOS than the app even with CMAKE_OSX_DEPLOYMENT_TARGET set.
moon_extract(cfitsio.tar.gz https://heasarc.gsfc.nasa.gov/FTP/software/fitsio/c/cfitsio-4.6.4.tar.gz
    227b637b91c9820ea96f39a65eb087f053de567d82f4338e2884f123f8183c55 cfitsio-4.6.4)
moon_extract(tiff.tar.gz https://download.osgeo.org/libtiff/tiff-4.7.2.tar.gz
    672bd7d10aee4606171afb864f3570b83340f6a33e2c186dc0512f7145ffdf6a tiff-4.7.2)
set(fits_include "${deps}/cfitsio-4.6.4")
set(fits_library cfitsio)
set(BUILD_SHARED_LIBS OFF)
set(USE_CURL OFF)
set(USE_PTHREADS ON)
set(TESTS OFF)
set(UTILS OFF)
add_subdirectory("${fits_include}" cfitsio EXCLUDE_FROM_ALL)
foreach(feature tiff-tools tiff-tests tiff-contrib tiff-docs tiff-cxx tiff-install jpeg
                libdeflate jbig lerc lzma webp zstd)
    set(${feature} OFF CACHE BOOL "Disable unused TIFF components" FORCE)
endforeach()
add_subdirectory("${deps}/tiff-4.7.2" tiff EXCLUDE_FROM_ALL)
add_library(TIFF::TIFF ALIAS tiff)
set(jpeg_root "${deps}/opencv-${cv}/3rdparty/libjpeg-turbo/src")
find_library(moon_jpeg NAMES libjpeg-turbo PATHS "${OpenCV_DIR}/3rdparty/lib" NO_DEFAULT_PATH REQUIRED)
add_library(MoonJPEG STATIC IMPORTED)
set_target_properties(MoonJPEG PROPERTIES IMPORTED_LOCATION "${moon_jpeg}"
    INTERFACE_INCLUDE_DIRECTORIES "${jpeg_root};${OpenCV_DIR}/3rdparty/libjpeg-turbo")
