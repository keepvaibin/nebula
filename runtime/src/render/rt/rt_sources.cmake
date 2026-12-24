# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
# The tracer's host code and its tests, per graphics API (included once, at the end of the root CMakeLists.txt, after
# every renderer target exists). Direct3D 11 and Android get nothing from here: rt_active() is false there at compile
# time (galaxy/render/rt/rt_active.h) and no RT source is built into those renderers.
#
# The tracer's shader bytes are made here, at build (tools/dev/compile_rt_shaders.py, every shader under -WX): the
# DXIL by the dxc that compiles the programs (GALAXY_DXC), the DXIL of shader model 6.9 and the SPIR-V by a dxc that can write each
# (galaxy_rt_sm69_dxc and galaxy_rt_spirv_dxc below). A build that names a folder of its own (GALAXY_RT_SHADER_DIR_DXIL / _SPIRV, holding
# rt_shaders_dxil.h, rt_shaders_dxil69.h if it has one / rt_shaders_spirv.h) uses that instead. Without the bytes rt_shaders.cpp holds none and no back end
# starts: the Vulkan renderer once shipped so, every pass refused on the device while its test passed, so a Vulkan build
# with no SPIR-V compiler now warns at configure and galaxy_rt_vk_context_tests fails on any ray-tracing device.

set(galaxy_rt_dir "${CMAKE_CURRENT_LIST_DIR}")
set(galaxy_rt_render_dir "${galaxy_rt_dir}/..")

# The dxc that writes SPIR-V: GALAXY_DXC_SPIRV when given; on a Windows host the pinned release's (checked by
# SHA-256, as cmake/vulkan_deps.cmake pins its archives); elsewhere one on the PATH or in the Vulkan SDK. Each is kept
# only when it compiles a compute shader to SPIR-V (the Windows SDK's dxc has no SPIR-V code generation).
function(galaxy_rt_dxc_writes dxc out_var source)
    set(probe_dir "${CMAKE_BINARY_DIR}/generated/rt_shaders/probe")
    file(MAKE_DIRECTORY "${probe_dir}")
    file(WRITE "${probe_dir}/probe.hlsl" "${source}")
    execute_process(COMMAND "${dxc}" -E main ${ARGN} -Fo "${probe_dir}/probe.out" "${probe_dir}/probe.hlsl"
                    RESULT_VARIABLE result OUTPUT_QUIET ERROR_QUIET)
    if(result EQUAL 0 AND EXISTS "${probe_dir}/probe.out")
        set(${out_var} TRUE PARENT_SCOPE)
    else()
        set(${out_var} FALSE PARENT_SCOPE)
    endif()
    file(REMOVE "${probe_dir}/probe.out")
endfunction()
function(galaxy_rt_dxc_writes_spirv dxc out_var)
    galaxy_rt_dxc_writes("${dxc}" writes "RWByteAddressBuffer o : register(u0);\n[numthreads(1, 1, 1)] void main() { o.Store(0, 1u); }\n"
        -T cs_6_6 -spirv -fspv-target-env=vulkan1.2)
    set(${out_var} "${writes}" PARENT_SCOPE)
endfunction()
# Shader model 6.9: a ray query that meets opacity micromaps, as rt_query.hlsli has it.
function(galaxy_rt_dxc_writes_sm69 dxc out_var)
    galaxy_rt_dxc_writes("${dxc}" writes "RaytracingAccelerationStructure s : register(t0);\nRWByteAddressBuffer o : register(u0);\n\
[numthreads(1, 1, 1)] void main() {\n    RayDesc r = (RayDesc)0;\n    RayQuery<RAY_FLAG_NONE, RAYQUERY_FLAG_ALLOW_OPACITY_MICROMAPS> q;\n\
    q.TraceRayInline(s, RAY_FLAG_NONE, 0xFFu, r);\n    o.Store(0, q.Proceed() ? 1u : 0u);\n}\n"
        -T cs_6_9)
    set(${out_var} "${writes}" PARENT_SCOPE)
endfunction()
# The pinned release's dxc on a Windows host, fetched the first time it is asked for.
function(galaxy_rt_pinned_dxc out_var)
    include(FetchContent)
    FetchContent_Declare(nebula_dxc
        URL https://github.com/microsoft/DirectXShaderCompiler/releases/download/v1.9.2609/dxc_2026_09_29.zip
        URL_HASH SHA256=ad31b1fc8443175d204f77a611fdb3ef2ec42759bdc2f1167368de24a4a7e7f1
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE SOURCE_SUBDIR "nebula-no-cmake")
    FetchContent_MakeAvailable(nebula_dxc)
    if(CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "^(ARM64|arm64|aarch64)$")
        set(${out_var} "${nebula_dxc_SOURCE_DIR}/bin/arm64/dxc.exe" PARENT_SCOPE)
    else()
        set(${out_var} "${nebula_dxc_SOURCE_DIR}/bin/x64/dxc.exe" PARENT_SCOPE)
    endif()
endfunction()

set(galaxy_rt_spirv_dxc "")
if(TARGET galaxy_render_vk AND NOT GALAXY_RT_SHADER_DIR_SPIRV)
    set(GALAXY_DXC_SPIRV "" CACHE FILEPATH "A dxc with SPIR-V code generation, for the tracer's Vulkan shaders")
    set(galaxy_rt_spirv_candidates "")
    if(GALAXY_DXC_SPIRV)
        list(APPEND galaxy_rt_spirv_candidates "${GALAXY_DXC_SPIRV}")
    elseif(CMAKE_HOST_WIN32)
        galaxy_rt_pinned_dxc(galaxy_rt_fetched_dxc)
        list(APPEND galaxy_rt_spirv_candidates "${galaxy_rt_fetched_dxc}")
    else()
        find_program(galaxy_rt_path_dxc NAMES dxc dxc-3 HINTS "$ENV{VULKAN_SDK}/bin" "$ENV{VULKAN_SDK}/Bin")
        if(galaxy_rt_path_dxc)
            list(APPEND galaxy_rt_spirv_candidates "${galaxy_rt_path_dxc}")
        endif()
    endif()
    foreach(candidate IN LISTS galaxy_rt_spirv_candidates)
        if(NOT galaxy_rt_spirv_dxc AND EXISTS "${candidate}")
            galaxy_rt_dxc_writes_spirv("${candidate}" galaxy_rt_candidate_writes)
            if(galaxy_rt_candidate_writes)
                set(galaxy_rt_spirv_dxc "${candidate}")
            endif()
        endif()
    endforeach()
    if(NOT galaxy_rt_spirv_dxc)
        message(WARNING "No dxc with SPIR-V code generation (GALAXY_DXC_SPIRV): the Vulkan renderer holds no tracer shaders, "
                        "ray tracing will not start on Vulkan and galaxy_rt_vk_context_tests fails on a ray-tracing device")
    endif()
endif()

# The dxc that writes shader model 6.9, for the table whose ray queries meet opacity micromaps: GALAXY_DXC_SM69 when given, else
# the first of the programs' own, the SPIR-V's and the pinned release's that compiles such a query. None: the build has the 6.6 table alone, and
# Direct3D 12 traces without micromaps.
set(galaxy_rt_sm69_dxc "")
if(TARGET galaxy_render AND NOT GALAXY_RT_SHADER_DIR_DXIL AND GALAXY_DXC)
    set(GALAXY_DXC_SM69 "" CACHE FILEPATH "A dxc that writes shader model 6.9, for the tracer's Direct3D 12 shaders")
    foreach(candidate IN ITEMS "${GALAXY_DXC_SM69}" "${GALAXY_DXC}" "${galaxy_rt_spirv_dxc}" "pinned")
        if(galaxy_rt_sm69_dxc OR candidate STREQUAL "" OR (GALAXY_DXC_SM69 AND NOT candidate STREQUAL GALAXY_DXC_SM69))
            continue()
        endif()
        if(candidate STREQUAL "pinned")
            if(NOT CMAKE_HOST_WIN32)
                continue()
            endif()
            galaxy_rt_pinned_dxc(candidate)
        endif()
        if(EXISTS "${candidate}")
            galaxy_rt_dxc_writes_sm69("${candidate}" galaxy_rt_candidate_writes)
            if(galaxy_rt_candidate_writes)
                set(galaxy_rt_sm69_dxc "${candidate}")
            endif()
        endif()
    endforeach()
    if(NOT galaxy_rt_sm69_dxc)
        message(WARNING "No dxc that writes shader model 6.9 (GALAXY_DXC_SM69): the Direct3D 12 renderer traces without opacity micromaps")
    endif()
endif()

# One header per output, remade when a shader, the shared bindings or the compiler script changes.
set(galaxy_rt_generated "${CMAKE_BINARY_DIR}/generated/rt_shaders")
file(GLOB galaxy_rt_shader_inputs CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/runtime/shaders/rt/*.hlsl" "${CMAKE_CURRENT_SOURCE_DIR}/runtime/shaders/rt/*.hlsli"
    "${CMAKE_CURRENT_SOURCE_DIR}/runtime/shaders/rt/shaders.tsv"
    "${CMAKE_CURRENT_SOURCE_DIR}/runtime/shaders/water/*.hlsl" "${CMAKE_CURRENT_SOURCE_DIR}/runtime/shaders/water/*.hlsli"
    "${CMAKE_CURRENT_SOURCE_DIR}/runtime/shaders/pbr/*.hlsl" "${CMAKE_CURRENT_SOURCE_DIR}/runtime/shaders/pbr/*.hlsli")
list(APPEND galaxy_rt_shader_inputs "${galaxy_rt_dir}/rt_bindings.hlsli" "${CMAKE_CURRENT_SOURCE_DIR}/tools/dev/compile_rt_shaders.py"
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/dev/shader_cache.py")
function(galaxy_rt_shader_header output dxc)
    file(MAKE_DIRECTORY "${galaxy_rt_generated}")
    add_custom_command(OUTPUT "${galaxy_rt_generated}/rt_shaders_${output}.h"
        COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/dev/compile_rt_shaders.py" ${output} "${dxc}"
                "${galaxy_rt_generated}/rt_shaders_${output}.h"
        DEPENDS ${galaxy_rt_shader_inputs} DEPFILE "${galaxy_rt_generated}/rt_shaders_${output}.h.d"
        COMMENT "The tracer's ${output} shaders (compile_rt_shaders.py)"
        VERBATIM)
    add_custom_target(galaxy_rt_shaders_${output} DEPENDS "${galaxy_rt_generated}/rt_shaders_${output}.h")
endfunction()
set(galaxy_rt_made_dxil FALSE)
set(galaxy_rt_made_spirv FALSE)
if(TARGET galaxy_render AND NOT GALAXY_RT_SHADER_DIR_DXIL AND GALAXY_DXC)
    galaxy_rt_shader_header(dxil "${GALAXY_DXC}")
    if(galaxy_rt_sm69_dxc)
        galaxy_rt_shader_header(dxil69 "${galaxy_rt_sm69_dxc}")
        add_dependencies(galaxy_rt_shaders_dxil galaxy_rt_shaders_dxil69)
    endif()
    set(GALAXY_RT_SHADER_DIR_DXIL "${galaxy_rt_generated}")
    set(galaxy_rt_made_dxil TRUE)
endif()
if(TARGET galaxy_render_vk AND NOT GALAXY_RT_SHADER_DIR_SPIRV AND galaxy_rt_spirv_dxc)
    galaxy_rt_shader_header(spirv "${galaxy_rt_spirv_dxc}")
    set(GALAXY_RT_SHADER_DIR_SPIRV "${galaxy_rt_generated}")
    set(galaxy_rt_made_spirv TRUE)
endif()

# What a target that takes the DXIL is told of it: the folder, that it has the table, and whether it has the 6.9 one too.
function(galaxy_rt_takes_dxil target)
    target_include_directories(${target} PRIVATE "${GALAXY_RT_SHADER_DIR_DXIL}")
    target_compile_definitions(${target} PRIVATE GALAXY_RT_DXIL=1)
    if(galaxy_rt_made_dxil)
        add_dependencies(${target} galaxy_rt_shaders_dxil)
    endif()
    if(TARGET galaxy_rt_shaders_dxil69 OR (NOT galaxy_rt_made_dxil AND EXISTS "${GALAXY_RT_SHADER_DIR_DXIL}/rt_shaders_dxil69.h"))
        target_compile_definitions(${target} PRIVATE GALAXY_RT_DXIL69=1)
    endif()
endfunction()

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
    "${galaxy_rt_dir}/rt_scene.cpp" "${galaxy_rt_dir}/rt_transient_heap.cpp" "${galaxy_rt_dir}/rt_program.cpp"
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
        galaxy_rt_takes_dxil(galaxy_render)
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
        if(galaxy_rt_made_spirv)
            add_dependencies(galaxy_render_vk galaxy_rt_shaders_spirv)
        endif()
    endif()
endif()

# The unit tests: the stand-in back end and the code over it need no GPU. Names match ctest -R "rt_|denoiser".
set(galaxy_rt_test_includes "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src")
galaxy_test(galaxy_rt_caps_tests SOURCES "${galaxy_rt_dir}/rt_caps_tests.cpp" "${galaxy_rt_dir}/rt_caps.cpp"
    "${galaxy_rt_dir}/rt_shaders.cpp")
# A build with the tracer's shaders tests the tables the game links (rt_caps_tests: a DXIL container, every pass the
# start makes under kRtStartPassBytesMost, the 6.9 table whole); one without, the empty table.
if(GALAXY_RT_SHADER_DIR_DXIL)
    galaxy_rt_takes_dxil(galaxy_rt_caps_tests)
endif()
galaxy_test(galaxy_rt_geometry_tests SOURCES "${galaxy_rt_dir}/rt_geometry_tests.cpp" "${galaxy_rt_dir}/rt_geometry.cpp"
    "${galaxy_rt_dir}/rt_omm_upload.cpp" "${galaxy_rt_dir}/rt_pose_pass.cpp" "${galaxy_rt_dir}/vis_buffer.cpp" "${galaxy_rt_render_dir}/affine.cpp"
    "${galaxy_rt_dir}/rt_scene.cpp" "${galaxy_rt_dir}/rt_backend_fake.cpp" "${galaxy_rt_dir}/rt_program.cpp" "${galaxy_rt_dir}/rt_active.cpp"
    "${galaxy_rt_dir}/rt_caps.cpp")
galaxy_test(galaxy_rt_backend_fake_tests SOURCES "${galaxy_rt_dir}/rt_backend_fake_tests.cpp"
    "${galaxy_rt_dir}/rt_backend_fake.cpp" "${galaxy_rt_dir}/rt_program.cpp" "${galaxy_rt_dir}/rt_active.cpp" "${galaxy_rt_dir}/rt_caps.cpp"
    "${galaxy_rt_dir}/rt_shaders.cpp")
# The transient heap (rt_transient_heap.h) over the stand-in back end.
galaxy_test(galaxy_rt_transient_heap_tests SOURCES "${galaxy_rt_dir}/rt_transient_heap_tests.cpp" "${galaxy_rt_dir}/rt_transient_heap.cpp"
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
    NEBULA_RT_BACKEND_VK_SLOTS="${galaxy_rt_render_dir}/vk/rt_vk_backend.h"
    NEBULA_RT_BACKEND_MTL="${galaxy_rt_render_dir}/mtl/rt_mtl_backend.mm"
    NEBULA_RT_BACKEND_FAKE="${galaxy_rt_dir}/rt_backend_fake.cpp")
# The tracer's shader rules read from the shader sources (the tree's root its argument): the world cache's jitter, metal
# in metal, Ray Reconstruction's linear light, one facing limit, the console's mirror copy left out.
galaxy_test(galaxy_rt_shader_rules_tests SOURCES "${galaxy_rt_dir}/rt_shader_rules_tests.cpp" ARGS "${galaxy_root}")
# The path-traced reference's own paths, on the processor, in scenes whose light has a closed form (a furnace, a lamp and a
# wall, mirrors, a pane), each refused again with a fault planted.
galaxy_test(galaxy_rt_reference_tests SOURCES "${galaxy_rt_dir}/rt_reference_tests.cpp" LIBS galaxy_pbr)
# How reservoirs are shared, the shaders' own text: bounce light round a wall and lamps past a plate, frame after frame, against
# their light worked out whole; refused when what a neighbour sees is left out.
galaxy_test(galaxy_rt_reuse_tests SOURCES "${galaxy_rt_dir}/rt_reuse_tests.cpp" LIBS galaxy_pbr)
# Where a reflection moves, the denoiser's guides' own text: a mirror and what it shows worked out whole in both frames, the eye
# stepping and turning, the mirror rising, sliding, turning and tilting; the text it replaced is refused.
galaxy_test(galaxy_rt_rr_motion_tests SOURCES "${galaxy_rt_dir}/rt_rr_motion_tests.cpp" LIBS galaxy_pbr)
# The HDR target's colour into light and back round a denoiser, the shader's own text.
galaxy_test(galaxy_rt_light_wide_tests SOURCES "${galaxy_rt_dir}/rt_light_wide_tests.cpp" LIBS galaxy_pbr)
# Ray tracing turned on in play: its work spread over frames, started over, cancelled, always ended (rt_warming.h).
galaxy_test(galaxy_rt_warming_tests SOURCES "${galaxy_rt_dir}/../core/rt_warming_tests.cpp")
# The denoiser's tiers, the built-in denoiser's passes and shot rule, the retired tier gone from the sources (the tree's
# root its argument).
galaxy_test(galaxy_rt_denoiser_tests SOURCES "${galaxy_rt_dir}/rt_denoiser_tests.cpp" "${galaxy_rt_dir}/rt_denoiser.cpp"
    "${galaxy_rt_dir}/rt_caps.cpp" "${galaxy_rt}/render/frame_snapshot.cpp" "${galaxy_rt}/render/frame_interpolation.cpp"
    "${galaxy_rt}/render/affine.cpp" ARGS "${galaxy_root}")
target_include_directories(galaxy_rt_denoiser_tests SYSTEM PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/streamline/include")
# The Vulkan device's tracer features and the back end's start on a real device (a machine with no Vulkan prints SKIPPED).
if(TARGET galaxy_render_vk)
    galaxy_test(galaxy_rt_vk_context_tests SOURCES "${galaxy_rt_render_dir}/vk/rt_vk_context_tests.cpp" LIBS galaxy_render_vk)
    set_tests_properties(galaxy_rt_vk_context_tests PROPERTIES SKIP_RETURN_CODE 77)
    if(WIN32)  # Parts that are a run of their own: lost devices, Streamline started again on nine devices, refused, and its
        # library kept from its old address (streamline_common.h CommonPlace)
        foreach(part lost again refused elsewhere)
            add_test(NAME galaxy_rt_vk_context_${part}_tests COMMAND galaxy_rt_vk_context_tests ${part})
            set_tests_properties(galaxy_rt_vk_context_${part}_tests PROPERTIES SKIP_RETURN_CODE 77)
        endforeach()
    endif()
endif()
galaxy_test(galaxy_rt_particles_tests SOURCES "${galaxy_rt_render_dir}/core/rt_particles_tests.cpp")
target_include_directories(galaxy_rt_particles_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/native/include")
galaxy_test(galaxy_rt_walk_tests SOURCES "${galaxy_rt_render_dir}/core/rt_walk_tests.cpp" "${galaxy_rt_render_dir}/core/rt_walk.cpp"
    "${galaxy_rt_render_dir}/gpu_pass_times.cpp" "${galaxy_rt_render_dir}/affine.cpp" "${galaxy_rt_render_dir}/frame_interpolation.cpp"
    "${galaxy_rt_render_dir}/core/rt_emitters.cpp" "${galaxy_rt_render_dir}/core/rt_stages.cpp"
    "${galaxy_rt_dir}/rt_geometry.cpp" "${galaxy_rt_dir}/rt_omm_upload.cpp" "${galaxy_rt_dir}/rt_pose_pass.cpp" "${galaxy_rt_dir}/vis_buffer.cpp"
    "${galaxy_rt_dir}/rt_scene.cpp" "${galaxy_rt_dir}/rt_backend_fake.cpp" "${galaxy_rt_dir}/rt_program.cpp" "${galaxy_rt_dir}/rt_active.cpp" "${galaxy_rt_dir}/rt_caps.cpp"
    "${galaxy_rt_dir}/rt_shaders.cpp" "${galaxy_rt_dir}/rt_water_device.cpp" "${galaxy_rt_dir}/rt_water_scene.cpp"
    "${galaxy_rt_dir}/rt_fluid_stage.cpp" "${galaxy_rt_dir}/rt_transient_heap.cpp" "${galaxy_rt_render_dir}/gpu_pass_times.cpp"
    LIBS galaxy_water)
# What the tracer keeps over missed pictures and resolution steps, and its raw-signal plan.
galaxy_test(galaxy_rt_continuity_tests SOURCES "${galaxy_rt_render_dir}/core/rt_continuity_tests.cpp" "${galaxy_rt_render_dir}/core/rt_walk.cpp"
    "${galaxy_rt_render_dir}/gpu_pass_times.cpp" "${galaxy_rt_render_dir}/affine.cpp" "${galaxy_rt_render_dir}/frame_interpolation.cpp"
    "${galaxy_rt_render_dir}/core/rt_emitters.cpp" "${galaxy_rt_render_dir}/core/rt_stages.cpp"
    "${galaxy_rt_dir}/rt_geometry.cpp" "${galaxy_rt_dir}/rt_omm_upload.cpp" "${galaxy_rt_dir}/rt_pose_pass.cpp" "${galaxy_rt_dir}/vis_buffer.cpp"
    "${galaxy_rt_dir}/rt_scene.cpp" "${galaxy_rt_dir}/rt_backend_fake.cpp" "${galaxy_rt_dir}/rt_program.cpp" "${galaxy_rt_dir}/rt_active.cpp" "${galaxy_rt_dir}/rt_caps.cpp"
    "${galaxy_rt_dir}/rt_shaders.cpp" "${galaxy_rt_dir}/rt_water_device.cpp" "${galaxy_rt_dir}/rt_water_scene.cpp"
    "${galaxy_rt_dir}/rt_fluid_stage.cpp" "${galaxy_rt_dir}/rt_transient_heap.cpp" "${galaxy_rt_render_dir}/gpu_pass_times.cpp"
    LIBS galaxy_water)
target_compile_definitions(galaxy_rt_continuity_tests PRIVATE GALAXY_RT_GLUE_CPP="${galaxy_rt_render_dir}/core/rt_glue.cpp")
# The pak's surfaces and suns on the importer's golden section.
galaxy_test(galaxy_rt_records_tests SOURCES "${galaxy_rt_render_dir}/core/rt_records_tests.cpp" "${galaxy_rt_render_dir}/core/rt_records.cpp"
    "${galaxy_rt_render_dir}/core/rt_stages.cpp" "${galaxy_rt_render_dir}/core/rt_emitters.cpp" LIBS galaxy_pbr ARGS "${galaxy_rt_render_dir}/pbr/pbr_pak_golden.txt")
galaxy_test(galaxy_world_lights_tests SOURCES "${galaxy_rt_render_dir}/core/world_lights_tests.cpp" "${galaxy_rt_render_dir}/core/world_lights.cpp")
foreach(name rt_caps rt_geometry rt_backend_fake rt_transient_heap rt_shader_rules rt_active rt_active_d3d11 rt_active_android rt_bindings rt_denoiser rt_walk rt_continuity rt_particles rt_records world_lights)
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
