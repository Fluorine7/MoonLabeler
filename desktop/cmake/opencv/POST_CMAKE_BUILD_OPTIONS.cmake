# SPDX-License-Identifier: GPL-3.0-or-later
# The pinned OpenCV adds ELF-only -z flags to its linker probes on MinGW.
# Check pthreads before those flags are installed. An earlier failed link
# can leave an empty HAVE_PTHREAD in an otherwise usable build directory.
if(MINGW AND WITH_PTHREADS_PF AND NOT OPENCV_DISABLE_THREAD_SUPPORT AND NOT HAVE_PTHREAD)
    unset(HAVE_PTHREAD CACHE)
    include(CheckIncludeFile)
    check_include_file(pthread.h HAVE_PTHREAD)
endif()
