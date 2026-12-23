# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
# The shared shading: what a surface does with light, a stage's sun and sky and the cooked section they are read from, for
# every graphics API. The shaders' half is runtime/shaders/pbr; the C++ here includes the same text. Included once, at the
# end of the root CMakeLists.txt.
set(galaxy_pbr_dir "${CMAKE_CURRENT_LIST_DIR}")

add_library(galaxy_pbr STATIC
    "${galaxy_pbr_dir}/celestial.cpp"
    "${galaxy_pbr_dir}/display_transform.cpp"
    "${galaxy_pbr_dir}/pbr_pak.cpp"
    "${galaxy_pbr_dir}/surface_closure.cpp")
# native/include: the game's frame list (nebula_frame_list.h), whose surface decals galaxy/render/pbr/surface_decal.h reads
# as the programs do. The root project puts it on every target's path; the Apple builds include this file alone.
target_include_directories(galaxy_pbr PUBLIC "${galaxy_pbr_dir}/../../../include" "${galaxy_pbr_dir}/../../../../native/include")
target_compile_features(galaxy_pbr PUBLIC cxx_std_20)
if(MSVC)
    target_compile_options(galaxy_pbr PRIVATE /W4 ${NEBULA_WARNINGS_AS_ERRORS} /permissive- /EHsc)
endif()

if(WIN32 AND TARGET galaxy_render)
    target_link_libraries(galaxy_render PRIVATE galaxy_pbr)
endif()

if(COMMAND galaxy_test)
    # The white furnace over every substance (V-14, C-15), a standard and an HDR display below mid grey (V-09), one fixed
    # sun a stage (C-14), the section the importer cooks (the golden files beside the test), the surfaces' decals, and the
    # exact hit and the relief against the geometry tier's own text.
    galaxy_test(galaxy_pbr_tests SOURCES "${galaxy_pbr_dir}/pbr_tests.cpp" "${galaxy_pbr_dir}/pbr_pak_tests.cpp"
        "${galaxy_pbr_dir}/surface_hit_tests.cpp" "${galaxy_pbr_dir}/thick_lava_tests.cpp" "${galaxy_pbr_dir}/ice_tests.cpp" "${galaxy_pbr_dir}/pbr_test_tools.cpp" "${galaxy_pbr_dir}/../rt/vis_buffer.cpp"
        LIBS galaxy_pbr ARGS "${galaxy_pbr_dir}")
    target_include_directories(galaxy_pbr_tests PRIVATE "${galaxy_pbr_dir}/../..")
endif()
