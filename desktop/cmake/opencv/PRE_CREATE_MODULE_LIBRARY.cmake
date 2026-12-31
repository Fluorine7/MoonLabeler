# SPDX-License-Identifier: GPL-3.0-or-later
# OpenCV's module hook runs inside the pinned source tree. Build private
# copies of just the affected translation units, leaving the dependency
# cache (also used by other clients) unchanged.
function(moon_replace input expected replacement)
    string(FIND "${${input}}" "${expected}" pos)
    if(pos LESS 0)
        message(FATAL_ERROR "Review the reproducible OpenCV build for ${moon_unit}: missing ${expected}")
    endif()
    string(REPLACE "${expected}" "${replacement}" patched "${${input}}")
    set(${input} "${patched}" PARENT_SCOPE)
endfunction()

if(the_module STREQUAL "opencv_flann")
    # cvflann::rand_int chooses a different tree axis on MSVC and Apple
    # Clang even with the same seed. Use the Windows sampling convention
    # in both FLANN translation units. Do not change the C runtime macro.
    set(moon_dir "${CMAKE_CURRENT_BINARY_DIR}/moon")
    file(MAKE_DIRECTORY "${moon_dir}")
    set(headers "${CMAKE_CURRENT_SOURCE_DIR}/include/opencv2/flann")
    file(READ "${headers}/random.h" moon_rng)
    if(NOT moon_rng MATCHES "INT_MAX == RAND_MAX")
        message(FATAL_ERROR "Review FLANN's random number scaling")
    endif()
    string(REPLACE "RAND_MAX" "32767" moon_rng "${moon_rng}")
    file(CONFIGURE OUTPUT "${moon_dir}/moon_random.h" CONTENT "${moon_rng}" @ONLY)

    # A full binary tree over n samples has 2n-1 nodes. Allocate the
    # complete preorder traversal together instead of rounding up each
    # node to a pool alignment boundary. Split decisions stay unchanged.
    file(READ "${headers}/kdtree_index.h" tree)
    # Reuse the pinned split and distance routines in the transient 5-D
    # triangle index, including the same axis tie-breaking and random draws.
    moon_replace(tree "    struct Node\n" "    friend class CompactFive;\n    struct Node\n")
    moon_replace(tree "divideTree(int* ind, int count)"
        "divideTree(int* ind, int count, NodePtr storage = NULL)")
    moon_replace(tree "NodePtr node = pool_.allocate<Node>(); // allocate memory" [=[
        // PooledAllocator uses signed int byte counts, including padding.
        if (!storage && count > 1 && size_t(count) <= size_t(INT_MAX) / (4 * sizeof(Node)))
            storage = pool_.allocate<Node>(2 * size_t(count) - 1);
        NodePtr node = storage ? storage : pool_.allocate<Node>();
        CV_Assert(node);]=])
    moon_replace(tree "divideTree(ind, idx)" "divideTree(ind, idx, storage ? storage+1 : NULL)")
    moon_replace(tree "divideTree(ind+idx, count-idx)"
        "divideTree(ind+idx, count-idx, storage ? storage+2*idx : NULL)")
    file(CONFIGURE OUTPUT "${moon_dir}/moon_kdtree.h" CONTENT "${tree}" @ONLY)
    foreach(unit flann.cpp miniflann.cpp)
        set(original "${CMAKE_CURRENT_SOURCE_DIR}/src/${unit}")
        set(private "${moon_dir}/${unit}")
        file(READ "${original}" content)
        if(unit STREQUAL "miniflann.cpp")
            file(READ "${CMAKE_CURRENT_LIST_DIR}/TriangleIndex.inl" triangle_index)
            string(APPEND content "\n${triangle_index}")
        endif()
        file(CONFIGURE OUTPUT "${private}" CONTENT
            "#include <opencv2/core.hpp>\n#include \"moon_random.h\"\n#include <opencv2/flann/dist.h>\n#include <opencv2/flann/general.h>\n#include \"moon_kdtree.h\"\n${content}" @ONLY)
        moon_replace(OPENCV_MODULE_opencv_flann_SOURCES "${original}" "${private}")
        set_source_files_properties("${private}" PROPERTIES INCLUDE_DIRECTORIES
            "${CMAKE_CURRENT_SOURCE_DIR}/src;${headers};${CMAKE_CURRENT_LIST_DIR}/../../../swift/Native")
    endforeach()
    return()
elseif(the_module STREQUAL "opencv_ximgproc")
    # Do not let a last-bit difference in the system atan change a crater
    # center and then propagate into the terrain fit. Only change the
    # center/axes routine, leaving the perimeter and edge tests untouched.
    set(moon_unit edge_drawing)
    set(moon_dir "${CMAKE_CURRENT_BINARY_DIR}/moon")
    file(MAKE_DIRECTORY "${moon_dir}")
    set(original "${CMAKE_CURRENT_SOURCE_DIR}/src/edge_drawing.cpp")
    set(private "${moon_dir}/edge_drawing.cpp")
    file(READ "${original}" edge)
    string(FIND "${edge}" "double EdgeDrawingImpl::ComputeEllipseCenterAndAxisLengths(" start)
    string(FIND "${edge}" "    *pxc = cX;" stop REVERSE)
    if(start LESS 0 OR stop LESS_EQUAL start)
        message(FATAL_ERROR "Review EdgeDrawing ellipse center computation")
    endif()
    math(EXPR length "${stop} - ${start}")
    string(SUBSTRING "${edge}" 0 ${start} prefix)
    string(SUBSTRING "${edge}" ${start} ${length} conic)
    string(SUBSTRING "${edge}" ${stop} -1 suffix)
    foreach(fn atan cos sin)
        moon_replace(conic "${fn}(" "mn::stable::${fn}(")
    endforeach()
    file(CONFIGURE OUTPUT "${private}" CONTENT
        "#include \"StableNumerics.hpp\"\n${prefix}${conic}${suffix}" @ONLY)
    moon_replace(OPENCV_MODULE_opencv_ximgproc_SOURCES "${original}" "${private}")
    set_source_files_properties("${private}" PROPERTIES INCLUDE_DIRECTORIES
        "${CMAKE_CURRENT_SOURCE_DIR}/src;${CMAKE_CURRENT_LIST_DIR}/../../../swift/Native/include")
    return()
elseif(the_module STREQUAL "opencv_features2d")
    set(moon_unit sift)
elseif(the_module STREQUAL "opencv_core")
    set(moon_unit mathfuncs_core)
elseif(the_module STREQUAL "opencv_calib3d" AND MINGW)
    # This revision uses std::back_inserter without including <iterator>.
    set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/stereo_geom.cpp"
        APPEND PROPERTY COMPILE_OPTIONS -include iterator)
    return()
else()
    return()
endif()

set(moon_src "${CMAKE_CURRENT_SOURCE_DIR}/src")
set(moon_dir "${CMAKE_CURRENT_BINARY_DIR}/moon")
set(moon_cpp "${moon_unit}.dispatch.cpp")
set(moon_header "${moon_unit}.simd.hpp")
file(READ "${moon_src}/${moon_cpp}" dispatch)
file(READ "${moon_src}/${moon_header}" simd)
if(moon_unit STREQUAL "sift")
    file(READ "${CMAKE_CURRENT_LIST_DIR}/SiftWorkspace.inl" workspace)
    moon_replace(dispatch "#include \"precomp.hpp\"" [=[#include "precomp.hpp"
#ifdef __APPLE__
#include <sys/mman.h>
#endif]=])
    moon_replace(dispatch "class SIFT_Impl : public SIFT\n{"
        "${workspace}\nclass SIFT_Impl : public SIFT\n{\n    MoonSiftWorkspace workspace;")
    moon_replace(dispatch "float sigma, bool enable_precise_upscale )"
        "float sigma, bool enable_precise_upscale, Mat gray_fpt, Mat dbl, Mat result )")
    moon_replace(dispatch "Mat gray, gray_fpt;" "Mat gray;")
    moon_replace(dispatch "        Mat dbl;" "")
    moon_replace(dispatch "        Mat result;" "")
    moon_replace(dispatch "Mat base = createInitialImage(image, firstOctave < 0, (float)sigma, enable_precise_upscale);" [=[
    AutoLock guard(workspace.gate);
    const size_t total = 4 * image.total();
    const bool splitLast = sigma == 1.6 && image.rows >= 128 && image.cols >= 128;
    const bool useWorkspace = !useProvidedKeypoints && nOctaveLayers == 3 &&
        image.total() > 16384 && image.cols <= INT_MAX/2 && image.rows <= INT_MAX/2 &&
        workspace.reserve(total, splitLast);
    auto plane = [&](Size shape, size_t offset) {
        return useWorkspace ? workspace.plane(shape, offset) : Mat();
    };
    const Size doubled = useWorkspace ? Size(image.cols*2, image.rows*2) : Size();
    Mat base = createInitialImage(image, firstOctave < 0, (float)sigma, enable_precise_upscale,
                                  plane(image.size(), total), plane(doubled, 0), plane(doubled, total*3));]=])
    file(READ "${CMAKE_CURRENT_LIST_DIR}/SiftGaussian.inl" gaussian)
    # Scan one octave of Gaussians directly. The OpenCV SIMD path is disabled
    # by our reproducible build. It would require contiguous DoG vectors.
    file(READ "${CMAKE_CURRENT_LIST_DIR}/SiftDifference.inl" difference)
    file(READ "${CMAKE_CURRENT_LIST_DIR}/SiftCandidates.inl" candidates)
    moon_replace(simd "#include \"precomp.hpp\"" [=[#include "precomp.hpp"
#if defined(__aarch64__)
#include <arm_neon.h>
#elif defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#ifdef _MSC_VER
#include <intrin.h>
#endif
#endif]=])
    moon_replace(simd "static\nbool adjustLocalExtrema("
        "${difference}\n${candidates}\nstatic\nbool adjustLocalExtrema(")
    moon_replace(simd "for( ; c < cols-SIFT_IMG_BORDER; c++)"
        "for (MoonSiftCandidates row(currptr,prevptr,nextptr,c,cols-SIFT_IMG_BORDER,step,threshold); row.advance(c); )")
    moon_replace(simd "const Mat& img = dog_pyr[idx];" "const MoonDifference img(dog_pyr,idx);")
    moon_replace(simd "const Mat& prev = dog_pyr[idx-1];" "const MoonDifference prev(dog_pyr,idx-1);")
    moon_replace(simd "const Mat& next = dog_pyr[idx+1];" "const MoonUpperDifference next(dog_pyr,idx+1);")
    foreach(ptr currptr prevptr nextptr)
        moon_replace(simd "const sift_wt* ${ptr} =" "const auto ${ptr} =")
    endforeach()
    # In the scalar candidate loop, a non-extremum along a row cannot be
    # an extremum in its complete 3x3x3 neighborhood. Preserve equal values.
    moon_replace(simd "if (std::abs(val) <= threshold)" [=[if (std::abs(val) <= threshold ||
                        (val > 0 ? val < currptr[c-1] || val < currptr[c+1]
                                 : val > currptr[c-1] || val > currptr[c+1]))]=])
    moon_replace(simd "                bool calculate = false;" [=[                // This exact plateau has dxx=dyy=dxy=0. The 3x3
                // interpolation system is singular, so OpenCV returns
                // zero displacement and rejects the zero spatial determinant.
                if (val==_10 && val==_12 && val==_01 && val==_21 && _22==_20 && _02==_00)
                    continue;
                bool calculate = false;]=])
    moon_replace(dispatch "GaussianBlur(dbl, result, Size(), sig_diff, sig_diff);"
        "moonSiftGaussian(dbl, result, sig_diff);")
    moon_replace(dispatch "GaussianBlur(gray_fpt, result, Size(), sig_diff, sig_diff);"
        "moonSiftGaussian(gray_fpt, result, sig_diff);")
    moon_replace(dispatch "GaussianBlur(src, dst, Size(), sig[i], sig[i]);" [=[
                // A half-height last layer is generated just before each scan.
                if (dst.rows && dst.rows != src.rows)
                {
                    CV_Assert(i == 5 && nOctaves == 1 && (cvRound(sig[i]*8+1)|1) == 27);
                    pyr.push_back(getGaussianKernel(27, sig[i], CV_32F));
                }
                else moonSiftGaussian(src, dst, sig[i]);]=])
    moon_replace(dispatch "static Mat createInitialImage(" "${gaussian}\nstatic Mat createInitialImage(")
    # Keep the original path for compute() with user-provided keypoints.
    # Detection can discard each octave's differences immediately.
    file(READ "${CMAKE_CURRENT_LIST_DIR}/SiftOctaves.inl" octave_body)
    moon_replace(dispatch "buildGaussianPyramid(base, gpyr, nOctaves);"
        "if (useProvidedKeypoints) buildGaussianPyramid(base, gpyr, nOctaves);")
    moon_replace(dispatch [=[std::vector<Mat> dogpyr;
        buildDoGPyramid(gpyr, dogpyr);
        //t = (double)getTickCount();
        findScaleSpaceExtrema(gpyr, dogpyr, keypoints);]=] "${octave_body}")
    # System powf, sinf and cosf can differ by one float ULP. The effect
    # becomes discrete when a gradient enters the adjacent descriptor bin.
    moon_replace(dispatch "#include \"sift.simd.hpp\""
        "#include <opencv2/core/softfloat.hpp>\n#include \"sift.simd.hpp\"")
    moon_replace(dispatch "std::pow( 2, 1. / nOctaveLayers )"
        "double(cv::pow(cv::softdouble(2.),cv::softdouble(1. / nOctaveLayers)))")
    moon_replace(dispatch "std::pow(k, i-1)"
        "double(cv::pow(cv::softdouble(k),cv::softdouble(double(i-1))))")
    moon_replace(simd "powf(2.f, (layer + xi) / nOctaveLayers)"
        "float(double(cv::pow(cv::softdouble(2.),cv::softdouble(double((layer + xi) / nOctaveLayers)))))")
    foreach(fn cos sin)
        moon_replace(simd "${fn}f(ori*(float)(CV_PI/180))"
            "float(double(cv::${fn}(cv::softdouble(double(ori*(float)(CV_PI/180))))))")
    endforeach()
else()
    # Use OpenCV's own common exp/log implementation on MSVC too.
    moon_replace(simd
        "#if (defined _MSC_VER && _MSC_VER >= 1900 && (defined(_M_IX86) || defined(_M_X64))) || defined(__EMSCRIPTEN__)"
        "#if defined(__EMSCRIPTEN__)")
endif()
file(MAKE_DIRECTORY "${moon_dir}")
file(CONFIGURE OUTPUT "${moon_dir}/${moon_cpp}" CONTENT "${dispatch}" @ONLY)
file(CONFIGURE OUTPUT "${moon_dir}/${moon_header}" CONTENT "${simd}" @ONLY)
moon_replace(OPENCV_MODULE_${the_module}_SOURCES "${moon_src}/${moon_cpp}" "${moon_dir}/${moon_cpp}")
set_source_files_properties("${moon_dir}/${moon_cpp}" PROPERTIES INCLUDE_DIRECTORIES "${moon_src}")
