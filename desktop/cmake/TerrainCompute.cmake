# SPDX-License-Identifier: GPL-3.0-or-later
option(MOON_ENABLE_GPU "Enable optional hardware terrain shading" ON)
target_sources(MoonEditor PRIVATE desktop/src/TerrainCompute.cpp)
if(MOON_ENABLE_GPU AND (APPLE OR WIN32))
    set_source_files_properties(desktop/src/TerrainCompute.cpp PROPERTIES
        COMPILE_DEFINITIONS MOON_TERRAIN_GPU)
    if(APPLE)
        enable_language(OBJCXX)
        set_target_properties(MoonEditor PROPERTIES OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED ON)
        target_sources(MoonEditor PRIVATE desktop/src/TerrainComputeMetal.mm)
        set_source_files_properties(desktop/src/TerrainComputeMetal.mm PROPERTIES
            COMPILE_OPTIONS "-fobjc-arc" COMPILE_DEFINITIONS MOON_TERRAIN_METAL)
        target_link_libraries(MoonEditor PRIVATE "-framework Metal" "-framework Foundation")
    else()
        target_sources(MoonEditor PRIVATE desktop/src/TerrainComputeD3D.cpp)
        target_link_libraries(MoonEditor PRIVATE d3d11)
    endif()
endif()
