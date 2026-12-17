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
    "${galaxy_pbr_dir}/pbr_shaders.cpp"
    "${galaxy_pbr_dir}/sky_cube.cpp"
    "${galaxy_pbr_dir}/sky_post_gpu.cpp"
    "${galaxy_pbr_dir}/surface_closure.cpp")
# native/include: the game's frame list (nebula_frame_list.h), whose surface decals galaxy/render/pbr/surface_decal.h reads
# as the programs do. The root project puts it on every target's path; the Apple builds include this file alone.
target_include_directories(galaxy_pbr PUBLIC "${galaxy_pbr_dir}/../../../include" "${galaxy_pbr_dir}/../../../../native/include")
target_compile_features(galaxy_pbr PUBLIC cxx_std_20)
if(MSVC)
    target_compile_options(galaxy_pbr PRIVATE /W4 ${NEBULA_WARNINGS_AS_ERRORS} /permissive- /EHsc)
endif()

# The programs of the GPU's list: a build that has them (runtime/shaders/pbr/compile_pbr_shaders.py) sets
# GALAXY_PBR_SHADER_DIR_DXIL, GALAXY_PBR_SHADER_DIR_SPIRV and/or GALAXY_PBR_SHADER_DIR_MSL to the folder of
# pbr_shaders_dxil.h, pbr_shaders_spirv.h or pbr_shaders_msl.h (platform/apple/metal.cmake makes the last); without them
# pbr_shaders.cpp holds no programs and a back end says so when it starts.
foreach(form DXIL SPIRV MSL)
    if(GALAXY_PBR_SHADER_DIR_${form})
        target_include_directories(galaxy_pbr PRIVATE "${GALAXY_PBR_SHADER_DIR_${form}}")
        target_compile_definitions(galaxy_pbr PRIVATE GALAXY_PBR_${form}=1)
    endif()
endforeach()

if(WIN32)
    # The list's back end for Direct3D 12, and its place in the renderer.
    target_sources(galaxy_pbr PRIVATE "${galaxy_pbr_dir}/sky_post_d3d12.cpp")
    if(TARGET galaxy_render)
        target_sources(galaxy_render PRIVATE "${galaxy_pbr_dir}/sky_post_seat_d3d12.cpp")
        target_link_libraries(galaxy_render PRIVATE galaxy_pbr)
    endif()
endif()

if(TARGET galaxy_render_vk)
    # The list's back end for Vulkan and its place in the renderer: in the renderer's library, for its volk and its headers.
    target_sources(galaxy_render_vk PRIVATE "${galaxy_pbr_dir}/sky_post_vk.cpp" "${galaxy_pbr_dir}/sky_post_seat_vk.cpp")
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
    # The list walked by the back end with the game's own programs, on a device in software: the picture against looks
    # from its pixels.
    if(WIN32 AND GALAXY_PBR_SHADER_DIR_DXIL)
        galaxy_test(galaxy_sky_post_d3d12_tests SOURCES "${galaxy_pbr_dir}/sky_post_d3d12_tests.cpp" "${galaxy_pbr_dir}/gpu_scene.cpp"
            "${galaxy_pbr_dir}/pbr_test_tools.cpp" LIBS galaxy_pbr d3d12 dxgi dxguid ARGS "${galaxy_pbr_dir}")
        if(TARGET galaxy_render)
            galaxy_test(galaxy_sky_post_seat_d3d12_tests SOURCES "${galaxy_pbr_dir}/sky_post_d3d12_tests.cpp" "${galaxy_pbr_dir}/gpu_scene.cpp"
                "${galaxy_pbr_dir}/pbr_test_tools.cpp" LIBS galaxy_render galaxy_pbr d3d12 dxgi dxguid ARGS "${galaxy_pbr_dir}")
            target_compile_definitions(galaxy_sky_post_seat_d3d12_tests PRIVATE GALAXY_PBR_SEAT=1)
        endif()
    endif()
    if(TARGET nebula_vulkan_deps AND GALAXY_PBR_SHADER_DIR_SPIRV AND NOT ANDROID)
        galaxy_test(galaxy_sky_post_vk_tests SOURCES "${galaxy_pbr_dir}/sky_post_vk_tests.cpp" "${galaxy_pbr_dir}/sky_post_vk.cpp"
            "${galaxy_pbr_dir}/gpu_scene.cpp" "${galaxy_pbr_dir}/pbr_test_tools.cpp" LIBS galaxy_pbr nebula_vulkan_deps ${CMAKE_DL_LIBS} ARGS "${galaxy_pbr_dir}")
        if(TARGET galaxy_render_vk)
            galaxy_test(galaxy_sky_post_seat_vk_tests SOURCES "${galaxy_pbr_dir}/sky_post_vk_tests.cpp" "${galaxy_pbr_dir}/gpu_scene.cpp"
                "${galaxy_pbr_dir}/pbr_test_tools.cpp" LIBS galaxy_render_vk galaxy_pbr ARGS "${galaxy_pbr_dir}")
            target_compile_definitions(galaxy_sky_post_seat_vk_tests PRIVATE GALAXY_PBR_SEAT=1)
        endif()
    endif()
    # No device for the passes: exit 77, skipped, never passed.
    foreach(galaxy_pbr_device_test galaxy_sky_post_d3d12_tests galaxy_sky_post_seat_d3d12_tests galaxy_sky_post_vk_tests galaxy_sky_post_seat_vk_tests)
        if(TEST ${galaxy_pbr_device_test})
            set_tests_properties(${galaxy_pbr_device_test} PROPERTIES SKIP_RETURN_CODE 77)
        endif()
    endforeach()
endif()
