# SPDX-License-Identifier: GPL-3.0-only
# The shared shading of the enhanced raster picture and the traced one: what a surface does with light, a stage's sun and
# sky, the cooked section they are read from, and the picture's last steps, for every graphics API. The shaders' half is
# runtime/shaders/pbr; the C++ here includes the same text. Included once, at the end of the root CMakeLists.txt.
set(galaxy_pbr_dir "${CMAKE_CURRENT_LIST_DIR}")

add_library(galaxy_pbr STATIC
    "${galaxy_pbr_dir}/bloom.cpp"
    "${galaxy_pbr_dir}/celestial.cpp"
    "${galaxy_pbr_dir}/display_transform.cpp"
    "${galaxy_pbr_dir}/enhanced_pbr.cpp"
    "${galaxy_pbr_dir}/hdr_post.cpp"
    "${galaxy_pbr_dir}/irradiance_probes.cpp"
    "${galaxy_pbr_dir}/pbr_pak.cpp"
    "${galaxy_pbr_dir}/sky_cube.cpp"
    "${galaxy_pbr_dir}/sky_post_gpu.cpp"
    "${galaxy_pbr_dir}/surface_closure.cpp")
target_include_directories(galaxy_pbr PUBLIC "${galaxy_pbr_dir}/../../../include")
target_compile_features(galaxy_pbr PUBLIC cxx_std_20)
if(MSVC)
    target_compile_options(galaxy_pbr PRIVATE /W4 ${NEBULA_WARNINGS_AS_ERRORS} /permissive- /EHsc)
endif()

if(COMMAND galaxy_test)
    # The white furnace over every substance (V-14, C-15), a standard and an HDR display below mid grey (V-09), the
    # bloom's light (V-10), one fixed sun a stage (C-14), the last steps of the picture, and the section the importer
    # cooks (the golden files beside the test).
    galaxy_test(galaxy_pbr_tests SOURCES "${galaxy_pbr_dir}/pbr_tests.cpp" "${galaxy_pbr_dir}/pbr_pak_tests.cpp"
        "${galaxy_pbr_dir}/hdr_post_tests.cpp" "${galaxy_pbr_dir}/pbr_test_tools.cpp" LIBS galaxy_pbr ARGS "${galaxy_pbr_dir}")
    # The enhanced picture: where the sun's and the lamps' shadow maps lie, what its passes do with light, their order on
    # the GPU, the baked light against the importer's answers (the golden files beside the test), and the exact hit and
    # the relief against the geometry tier's own text.
    galaxy_test(galaxy_enhanced_pbr_tests SOURCES "${galaxy_pbr_dir}/enhanced_pbr_tests.cpp" "${galaxy_pbr_dir}/irradiance_probe_tests.cpp"
        "${galaxy_pbr_dir}/surface_hit_tests.cpp" "${galaxy_pbr_dir}/pbr_test_tools.cpp" "${galaxy_pbr_dir}/../rt/vis_buffer.cpp"
        LIBS galaxy_pbr ARGS "${galaxy_pbr_dir}")
    target_include_directories(galaxy_enhanced_pbr_tests PRIVATE "${galaxy_pbr_dir}/../..")
endif()
