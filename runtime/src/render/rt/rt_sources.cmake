# SPDX-License-Identifier: GPL-3.0-only
# The tracer's host code and its tests, per graphics API (included once, at the end of the root CMakeLists.txt, after
# every renderer target exists). Direct3D 11 and Android get nothing from here: rt_active() is false there at compile
# time (galaxy/render/rt/rt_active.h) and no RT source is built into those renderers.
#
# The tracer's shader bytes are not made here. A build that has them (the shader lane's rule) sets
# GALAXY_RT_SHADER_DIR_DXIL and/or GALAXY_RT_SHADER_DIR_SPIRV to the folder holding rt_shaders_dxil.h / rt_shaders_spirv.h;
# without them rt_shaders.cpp holds no bytes, shaders_load() logs and returns false, and nothing else changes.

set(galaxy_rt_dir "${CMAKE_CURRENT_LIST_DIR}")
set(galaxy_rt_render_dir "${galaxy_rt_dir}/..")

# What every API's build has: the capability record, the gate, the denoiser choice, the shader table, the scene and its
# geometry. The backends (rt_backend.h) follow per API.
set(galaxy_rt_common
    "${galaxy_rt_dir}/rt_caps.cpp"
    "${galaxy_rt_dir}/rt_active.cpp"
    "${galaxy_rt_render_dir}/core/rt_stages.cpp"
    "${galaxy_rt_dir}/rt_denoiser.cpp"
    "${galaxy_rt_dir}/rt_shaders.cpp"
    "${galaxy_rt_dir}/rt_geometry.cpp"
    "${galaxy_rt_dir}/rt_omm_upload.cpp"
    "${galaxy_rt_dir}/rt_pose_pass.cpp" "${galaxy_rt_dir}/vis_buffer.cpp"
    "${galaxy_rt_dir}/rt_scene.cpp" "${galaxy_rt_dir}/rt_frame_graph.cpp" "${galaxy_rt_dir}/rt_program.cpp"
    "${galaxy_rt_dir}/rt_water_device.cpp" "${galaxy_rt_dir}/rt_water_scene.cpp"
    "${galaxy_rt_dir}/rt_fluid_stage.cpp")

# RenderCore's part (core/rt_walk.h): the frame graph and its glue. NEBULA_RT_HOST, set on the two renderers' targets below, is
# what makes render_core.h call it; every other target (Direct3D 11, Metal, the SDL builds) gets inline no-ops and none of it.
set(galaxy_rt_walk "${galaxy_rt_render_dir}/core/rt_walk.cpp" "${galaxy_rt_render_dir}/core/rt_glue.cpp"
    "${galaxy_rt_render_dir}/core/rt_emitters.cpp" "${galaxy_rt_render_dir}/core/rt_records.cpp"
    "${galaxy_rt_render_dir}/../rt_game_bridge.cpp")

if(TARGET galaxy_render)
    target_sources(galaxy_render PRIVATE ${galaxy_rt_common} "${galaxy_rt_dir}/rt_backend_d3d12.cpp" ${galaxy_rt_walk})
    target_compile_definitions(galaxy_render PRIVATE NEBULA_RT_HOST=1)
    target_link_libraries(galaxy_render PRIVATE galaxy_pbr)  # the surfaces and suns (pbr/pbr_sources.cmake)
    target_link_libraries(galaxy_render PRIVATE galaxy_water)  # the water's GPU pass (rt_water_device.h)
    if(GALAXY_RT_SHADER_DIR_DXIL)
        target_include_directories(galaxy_render PRIVATE "${GALAXY_RT_SHADER_DIR_DXIL}")
        target_compile_definitions(galaxy_render PRIVATE GALAXY_RT_DXIL=1)
    endif()
endif()

if(TARGET galaxy_render_vk)
    target_sources(galaxy_render_vk PRIVATE ${galaxy_rt_common} "${galaxy_rt_render_dir}/vk/rt_vk_backend.cpp" ${galaxy_rt_walk})
    target_compile_definitions(galaxy_render_vk PRIVATE NEBULA_RT_HOST=1)
    target_link_libraries(galaxy_render_vk PRIVATE galaxy_pbr)
    target_link_libraries(galaxy_render_vk PRIVATE galaxy_water)
    target_link_libraries(galaxy_render_vk PRIVATE ${CMAKE_DL_LIBS})  # rt_game_bridge.cpp finds the game module's record
    if(GALAXY_RT_SHADER_DIR_SPIRV)
        target_include_directories(galaxy_render_vk PRIVATE "${GALAXY_RT_SHADER_DIR_SPIRV}")
        target_compile_definitions(galaxy_render_vk PRIVATE GALAXY_RT_SPIRV=1)
    endif()
endif()

# The unit tests: the stand-in back end and the code over it need no GPU. Names match ctest -R "rt_|denoiser".
set(galaxy_rt_test_includes "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src")
galaxy_test(galaxy_rt_caps_tests SOURCES "${galaxy_rt_dir}/rt_caps_tests.cpp" "${galaxy_rt_dir}/rt_caps.cpp"
    "${galaxy_rt_dir}/rt_shaders.cpp")
# A build with the tracer's shaders tests the table the game links (rt_caps_tests: a DXIL container, and every pass the
# start makes under kRtStartPassBytesMost); one without, the empty table.
if(GALAXY_RT_SHADER_DIR_DXIL)
    target_include_directories(galaxy_rt_caps_tests PRIVATE "${GALAXY_RT_SHADER_DIR_DXIL}")
    target_compile_definitions(galaxy_rt_caps_tests PRIVATE GALAXY_RT_DXIL=1)
endif()
galaxy_test(galaxy_rt_geometry_tests SOURCES "${galaxy_rt_dir}/rt_geometry_tests.cpp" "${galaxy_rt_dir}/rt_geometry.cpp"
    "${galaxy_rt_dir}/rt_omm_upload.cpp" "${galaxy_rt_dir}/rt_pose_pass.cpp" "${galaxy_rt_dir}/vis_buffer.cpp" "${galaxy_rt_render_dir}/affine.cpp"
    "${galaxy_rt_dir}/rt_scene.cpp" "${galaxy_rt_dir}/rt_backend_fake.cpp" "${galaxy_rt_dir}/rt_program.cpp" "${galaxy_rt_dir}/rt_active.cpp"
    "${galaxy_rt_dir}/rt_caps.cpp")
galaxy_test(galaxy_rt_backend_fake_tests SOURCES "${galaxy_rt_dir}/rt_backend_fake_tests.cpp"
    "${galaxy_rt_dir}/rt_backend_fake.cpp" "${galaxy_rt_dir}/rt_program.cpp" "${galaxy_rt_dir}/rt_active.cpp" "${galaxy_rt_dir}/rt_caps.cpp"
    "${galaxy_rt_dir}/rt_shaders.cpp")
# The twelve-pass frame, its async queue and the transient heap (rt_frame_graph.h) over the stand-in back end.
galaxy_test(galaxy_rt_frame_graph_tests SOURCES "${galaxy_rt_dir}/rt_frame_graph_tests.cpp" "${galaxy_rt_dir}/rt_frame_graph.cpp"
    "${galaxy_rt_dir}/rt_backend_fake.cpp" "${galaxy_rt_dir}/rt_program.cpp" "${galaxy_rt_dir}/rt_active.cpp" "${galaxy_rt_dir}/rt_caps.cpp"
    "${galaxy_rt_dir}/rt_shaders.cpp")
galaxy_test(galaxy_rt_active_tests SOURCES "${galaxy_rt_dir}/rt_active_tests.cpp" "${galaxy_rt_dir}/rt_active.cpp"
    "${galaxy_rt_dir}/rt_backend_fake.cpp" "${galaxy_rt_dir}/rt_program.cpp" "${galaxy_rt_dir}/rt_caps.cpp")
# The builds that hold no tracer (Direct3D 11, Android): the gate is a compile-time false from the build's own macro.
galaxy_test(galaxy_rt_active_d3d11_tests SOURCES "${galaxy_rt_dir}/rt_active_compiled_out_tests.cpp" "${galaxy_rt_dir}/rt_caps.cpp")
target_compile_definitions(galaxy_rt_active_d3d11_tests PRIVATE NEBULA_GPU_D3D11=1)
galaxy_test(galaxy_rt_active_android_tests SOURCES "${galaxy_rt_dir}/rt_active_compiled_out_tests.cpp" "${galaxy_rt_dir}/rt_caps.cpp")
target_compile_definitions(galaxy_rt_active_android_tests PRIVATE __ANDROID__=1)
galaxy_test(galaxy_rt_bindings_tests SOURCES "${galaxy_rt_dir}/rt_bindings_tests.cpp")
target_compile_definitions(galaxy_rt_bindings_tests PRIVATE
    NEBULA_RT_BINDINGS_HLSLI="${galaxy_rt_dir}/rt_bindings.hlsli"
    NEBULA_RT_BACKEND_H="${CMAKE_CURRENT_SOURCE_DIR}/runtime/include/galaxy/render/rt/rt_backend.h"
    NEBULA_RT_BACKEND_D3D12="${galaxy_rt_dir}/rt_backend_d3d12.cpp"
    NEBULA_RT_BACKEND_VK="${galaxy_rt_render_dir}/vk/rt_vk_backend.cpp"
    NEBULA_RT_BACKEND_MTL="${galaxy_rt_render_dir}/mtl/rt_mtl_backend.mm"
    NEBULA_RT_BACKEND_FAKE="${galaxy_rt_dir}/rt_backend_fake.cpp")
# The tracer's shader rules read from the shader sources (the tree's root its argument): the world cache's jitter, metal
# in metal, Ray Reconstruction's linear light, one facing limit, the console's mirror copy left out.
galaxy_test(galaxy_rt_shader_rules_tests SOURCES "${galaxy_rt_dir}/rt_shader_rules_tests.cpp" ARGS "${galaxy_root}")
# The denoiser's tiers, the built-in denoiser's passes and shot rule, the retired tier gone from the sources (the tree's
# root its argument).
galaxy_test(galaxy_rt_denoiser_tests SOURCES "${galaxy_rt_dir}/rt_denoiser_tests.cpp" "${galaxy_rt_dir}/rt_denoiser.cpp"
    "${galaxy_rt_dir}/rt_caps.cpp" "${galaxy_rt}/render/frame_snapshot.cpp" "${galaxy_rt}/render/frame_interpolation.cpp"
    "${galaxy_rt}/render/affine.cpp" ARGS "${galaxy_root}")
target_include_directories(galaxy_rt_denoiser_tests SYSTEM PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/streamline/include")
# The Vulkan device's tracer features and the back end's start on a real device (a machine with no Vulkan prints SKIPPED).
if(TARGET galaxy_render_vk)
    galaxy_test(galaxy_rt_vk_context_tests SOURCES "${galaxy_rt_render_dir}/vk/rt_vk_context_tests.cpp" LIBS galaxy_render_vk)
endif()
galaxy_test(galaxy_rt_walk_tests SOURCES "${galaxy_rt_render_dir}/core/rt_walk_tests.cpp" "${galaxy_rt_render_dir}/core/rt_walk.cpp"
    "${galaxy_rt_render_dir}/affine.cpp"
    "${galaxy_rt_render_dir}/core/rt_emitters.cpp" "${galaxy_rt_render_dir}/core/rt_stages.cpp"
    "${galaxy_rt_dir}/rt_geometry.cpp" "${galaxy_rt_dir}/rt_omm_upload.cpp" "${galaxy_rt_dir}/rt_pose_pass.cpp" "${galaxy_rt_dir}/vis_buffer.cpp"
    "${galaxy_rt_dir}/rt_scene.cpp" "${galaxy_rt_dir}/rt_backend_fake.cpp" "${galaxy_rt_dir}/rt_program.cpp" "${galaxy_rt_dir}/rt_active.cpp" "${galaxy_rt_dir}/rt_caps.cpp"
    "${galaxy_rt_dir}/rt_shaders.cpp" "${galaxy_rt_dir}/rt_water_device.cpp" "${galaxy_rt_dir}/rt_water_scene.cpp"
    "${galaxy_rt_dir}/rt_fluid_stage.cpp" LIBS galaxy_water)
# The pak's surfaces and suns on the importer's golden section.
galaxy_test(galaxy_rt_records_tests SOURCES "${galaxy_rt_render_dir}/core/rt_records_tests.cpp" "${galaxy_rt_render_dir}/core/rt_records.cpp"
    "${galaxy_rt_render_dir}/core/rt_stages.cpp" LIBS galaxy_pbr ARGS "${galaxy_rt_render_dir}/pbr/pbr_pak_golden.txt")
galaxy_test(galaxy_world_lights_tests SOURCES "${galaxy_rt_render_dir}/core/world_lights_tests.cpp" "${galaxy_rt_render_dir}/core/world_lights.cpp")
foreach(name rt_caps rt_geometry rt_backend_fake rt_frame_graph rt_shader_rules rt_active rt_active_d3d11 rt_active_android rt_bindings rt_denoiser rt_walk rt_records world_lights)
    target_include_directories(galaxy_${name}_tests PRIVATE ${galaxy_rt_test_includes})
endforeach()
# The water's GPU pass on the tracer's back end (rt_water_device.h), over the stand-in, inside the water's own tests (the
# golden stage's scene is theirs: water_tests.cpp test_rt_device).
if(TARGET galaxy_water_tests)
    target_sources(galaxy_water_tests PRIVATE "${galaxy_rt_dir}/rt_water_device.cpp" "${galaxy_rt_dir}/rt_water_scene.cpp" "${galaxy_rt_dir}/rt_fluid_stage.cpp" "${galaxy_rt_dir}/rt_backend_fake.cpp"
        "${galaxy_rt_dir}/rt_program.cpp" "${galaxy_rt_dir}/rt_active.cpp" "${galaxy_rt_dir}/rt_caps.cpp" "${galaxy_rt_dir}/rt_shaders.cpp")
    target_include_directories(galaxy_water_tests PRIVATE ${galaxy_rt_test_includes})
    target_compile_definitions(galaxy_water_tests PRIVATE GALAXY_WATER_RT_DEVICE_TESTS=1)
endif()
