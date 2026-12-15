# SPDX-License-Identifier: GPL-3.0-only
# The Metal renderer: the renderer's own sources, as platform/sdl lists them for Vulkan, with
# runtime/src/render/mtl in place of the Vulkan backend. Included by CMakeLists.txt after the SDL host's build.

# The renderer's shaders that are not materials, as MSL (tools/utility_msl.cpp over the SPIR-V the SDL build makes).
set(nebula_apple_utility_spirv_dir "${CMAKE_BINARY_DIR}/sdl/generated/utility_spirv")
set(nebula_apple_utility_msl_dir "${CMAKE_BINARY_DIR}/generated/utility_msl")
file(MAKE_DIRECTORY "${nebula_apple_utility_msl_dir}")
if(nebula_apple_builds_tools)
    add_executable(nebula_apple_utility_msl
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/utility_msl.cpp"
        "${nebula_root}/runtime/src/render/vk/utility_spirv.cpp"
        "${nebula_apple_utility_spirv_dir}/utility_spirv_data.h")
    target_include_directories(nebula_apple_utility_msl PRIVATE "${nebula_apple_utility_spirv_dir}")
    target_link_libraries(nebula_apple_utility_msl PRIVATE nebula_msl)
    add_dependencies(nebula_apple_utility_msl galaxy_utility_spirv_header)  # made in platform/sdl
    set_target_properties(nebula_apple_utility_msl PROPERTIES
        OUTPUT_NAME utility_msl RUNTIME_OUTPUT_DIRECTORY "${NEBULA_HOST_TOOLS}")
    set(nebula_apple_utility_msl_tool "$<TARGET_FILE:nebula_apple_utility_msl>")
    set(nebula_apple_utility_msl_dependency nebula_apple_utility_msl)
else()
    set(nebula_apple_utility_msl_tool "${NEBULA_HOST_TOOLS}/utility_msl")
    set(nebula_apple_utility_msl_dependency "${NEBULA_HOST_TOOLS}/utility_msl")
endif()
set(nebula_apple_utility_texts "${nebula_apple_utility_msl_dir}/utility_msl.bin")
add_custom_command(OUTPUT "${nebula_apple_utility_msl_dir}/utility_msl_data.h" "${nebula_apple_utility_texts}"
    COMMAND "${nebula_apple_utility_msl_tool}" "${nebula_apple_utility_msl_dir}/utility_msl_data.h"
            "${nebula_apple_utility_texts}" ${nebula_apple_msl_platform}
    DEPENDS ${nebula_apple_utility_msl_dependency} VERBATIM)
# The texts the tool filed are the texts the runtime makes, each under the name it asks utility.metallib for
# (tools/utility_msl_check.cpp, over runtime/src/render/mtl/utility_msl.cpp): run at every build that makes the tools.
set(nebula_apple_utility_check_stamp)
if(nebula_apple_builds_tools)
    add_executable(nebula_apple_utility_msl_check
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/utility_msl_check.cpp"
        "${nebula_root}/runtime/src/render/mtl/utility_msl.cpp"
        "${nebula_apple_utility_msl_dir}/utility_msl_data.h")
    target_compile_features(nebula_apple_utility_msl_check PRIVATE cxx_std_20)
    target_include_directories(nebula_apple_utility_msl_check PRIVATE "${nebula_root}/runtime/include" "${nebula_apple_utility_msl_dir}")
    set_target_properties(nebula_apple_utility_msl_check PROPERTIES
        OUTPUT_NAME utility_msl_check RUNTIME_OUTPUT_DIRECTORY "${NEBULA_HOST_TOOLS}")
    set(nebula_apple_utility_check_stamp "${nebula_apple_utility_msl_dir}/utility_msl_check.stamp")
    add_custom_command(OUTPUT "${nebula_apple_utility_check_stamp}"
        COMMAND "$<TARGET_FILE:nebula_apple_utility_msl_check>" "${nebula_apple_utility_texts}" "${nebula_apple_utility_check_stamp}"
        DEPENDS nebula_apple_utility_msl_check "${nebula_apple_utility_texts}" VERBATIM)
endif()
# With Apple's Metal compiler (CMakeLists.txt) the texts are compiled here into the app's utility.metallib
# (tools/compile_metallib.py --utility): the renderer takes each function from it, and compiles a text only in a build
# without the compiler.
set(nebula_apple_utility_library)
if(NOT nebula_apple_no_metal_compiler)
    set(nebula_apple_utility_library "${CMAKE_BINARY_DIR}/generated/utility.metallib")
    add_custom_command(OUTPUT "${nebula_apple_utility_library}"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/compile_metallib.py"
                --utility "${nebula_apple_utility_texts}"
                --out-dir "${CMAKE_BINARY_DIR}/generated" --work "${CMAKE_BINARY_DIR}/generated/metallib-utility"
                --sdk ${nebula_apple_metal_sdk} --min-os ${nebula_apple_metal_min_os}
                ${nebula_apple_metal_developer_argument}
        DEPENDS "${nebula_apple_utility_texts}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/compile_metallib.py"
        USES_TERMINAL VERBATIM)
    list(APPEND nebula_apple_program_libraries "${nebula_apple_utility_library}")
endif()
add_custom_target(nebula_apple_utility_files DEPENDS "${nebula_apple_utility_msl_dir}/utility_msl_data.h"
    ${nebula_apple_utility_check_stamp} ${nebula_apple_utility_library})

# Every source of the Vulkan library that is not Vulkan's: what other lanes add to the renderer comes along.
get_target_property(nebula_apple_vk_sources galaxy_render_vk SOURCES)
set(nebula_apple_mtl_sources)
foreach(source IN LISTS nebula_apple_vk_sources)
    # The tracer's host code is listed below, once, with Metal's own shader table (mtl/rt_mtl_backend.mm): what the Vulkan
    # library might hold of runtime/src/render/rt is not taken a second time.
    if(source MATCHES "/render/vk/" OR source MATCHES "_vk\\.cpp$" OR source MATCHES "utility_spirv_data\\.h$"
       OR source MATCHES "/render/rt/" OR source MATCHES "rt_shaders_spirv\\.h$")
        continue()
    endif()
    list(APPEND nebula_apple_mtl_sources "${source}")
endforeach()
file(GLOB nebula_apple_mtl_backend CONFIGURE_DEPENDS
    "${nebula_root}/runtime/src/render/mtl/*.mm" "${nebula_root}/runtime/src/render/mtl/*.cpp")
# shader_msl.cpp is nebula_msl's (it needs SPIRV-Cross's headers).
list(FILTER nebula_apple_mtl_backend EXCLUDE REGEX "/shader_msl\\.cpp$")
# A mod's programs are made on the player's machine through the Vulkan renderer's HLSL front end, then SPIRV-Cross
# (mtl/mod_shader_compile_mtl.cpp): that one source of render/vk comes along, with glslang.
add_library(galaxy_render_mtl STATIC ${nebula_apple_mtl_sources} ${nebula_apple_mtl_backend}
    "${nebula_root}/runtime/src/render/vk/shader_compile_vk.cpp"
    "${nebula_apple_utility_msl_dir}/utility_msl_data.h")
target_link_libraries(galaxy_render_mtl PRIVATE nebula_shader_compiler)
target_compile_features(galaxy_render_mtl PUBLIC cxx_std_20)
# The ray tracer's Metal back end (mtl/rt_mtl_backend.mm, in the glob above) and the code every API's tracer shares: the
# capability record, the gate rt_active() and its start rule, the denoiser choice, the scene and its geometry
# (runtime/src/render/rt/rt_sources.cmake lists the same for the other APIs). Not rt_shaders.cpp: Metal's shader table is
# the back end's own (rt_shader() and rt_shaders_present() are defined there). With the option off, or as plain C++, the
# back end is a refusal the render core links against and nothing here is used. Nothing runs until the render core
# starts it, which asks rt_start_allowed() first: with the setting off nothing is allocated. Direct3D 11 and Android are
# not built from this file.
option(NEBULA_METAL_RAY_TRACING "Build the ray tracer's Metal back end (it starts only on a device that can trace)" ON)
set(nebula_apple_rt_dir "${nebula_root}/runtime/src/render/rt")
if(NOT TARGET galaxy_pbr)
    include("${nebula_root}/runtime/src/render/pbr/pbr_sources.cmake")
endif()
if(NOT TARGET galaxy_water)
    include("${nebula_root}/runtime/src/render/water/water_sources.cmake")
    add_library(galaxy_water STATIC ${GALAXY_WATER_SOURCES})
    target_include_directories(galaxy_water PUBLIC "${nebula_root}/runtime/include")
    target_compile_features(galaxy_water PUBLIC cxx_std_20)
endif()
target_sources(galaxy_render_mtl PRIVATE
    "${nebula_apple_rt_dir}/rt_caps.cpp"
    "${nebula_apple_rt_dir}/rt_active.cpp"
    "${nebula_root}/runtime/src/render/core/rt_stages.cpp"
    "${nebula_apple_rt_dir}/rt_denoiser.cpp"
    "${nebula_apple_rt_dir}/rt_geometry.cpp"
    "${nebula_apple_rt_dir}/rt_omm_upload.cpp"
    "${nebula_apple_rt_dir}/rt_pose_pass.cpp"
    "${nebula_apple_rt_dir}/vis_buffer.cpp"
    "${nebula_apple_rt_dir}/rt_scene.cpp"
    "${nebula_apple_rt_dir}/rt_transient_heap.cpp"
    "${nebula_apple_rt_dir}/rt_program.cpp"
    "${nebula_apple_rt_dir}/rt_water_device.cpp"
    "${nebula_apple_rt_dir}/rt_water_scene.cpp"
    "${nebula_apple_rt_dir}/rt_fluid_stage.cpp"
    # The frame graph and its glue (rt_sources.cmake's galaxy_rt_walk): the render core calls them (NEBULA_RT_HOST) through
    # the renderer's hooks (mtl/renderer_mtl_rt.mm); with the back end a refusal, nothing starts.
    "${nebula_root}/runtime/src/render/core/rt_walk.cpp"
    "${nebula_root}/runtime/src/render/core/rt_glue.cpp"
    "${nebula_root}/runtime/src/render/core/rt_emitters.cpp"
    "${nebula_root}/runtime/src/render/core/rt_records.cpp"
    "${nebula_root}/runtime/src/rt_game_bridge.cpp")
target_compile_definitions(galaxy_render_mtl PRIVATE NEBULA_RT_HOST=1)
target_link_libraries(galaxy_render_mtl PRIVATE galaxy_pbr galaxy_water ${CMAKE_DL_LIBS})  # rt_game_bridge.cpp finds the game module's record
# What the tracer's MSL and the enhanced picture's are made with (both below): a dxc with SPIR-V code generation or SPIR-V
# bound where there is one, SPIRV-Cross as a host tool, and Apple's compiler where the build machine has it.
set(GALAXY_RT_SPIRV_FOR_METAL "" CACHE PATH
    "The tracer's SPIR-V at its Metal places: the WORK folder of translate_rt_shaders_msl.py bound (with bound.tsv)")
set(GALAXY_DXC_SPIRV "" CACHE FILEPATH "A dxc with SPIR-V code generation, for the tracer's shaders")
set(GALAXY_PBR_SPIRV_FOR_METAL "" CACHE PATH
    "The enhanced picture's SPIR-V at its Metal places: the WORK folder of compile_pbr_shaders.py bound (with pbr_bound.tsv)")
if(NOT GALAXY_PBR_SHADER_DIR_MSL OR (NEBULA_METAL_RAY_TRACING AND NOT GALAXY_RT_SHADER_DIR_MSL))
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    if(nebula_apple_builds_tools)
        # SPIRV-Cross's command line (its main.cpp and what that names beside the MSL compiler) as a host tool.
        add_executable(nebula_apple_spirv_cross "${NEBULA_SPIRV_CROSS_DIR}/main.cpp" "${NEBULA_SPIRV_CROSS_DIR}/spirv_cpp.cpp"
            "${NEBULA_SPIRV_CROSS_DIR}/spirv_hlsl.cpp" "${NEBULA_SPIRV_CROSS_DIR}/spirv_reflect.cpp"
            "${NEBULA_SPIRV_CROSS_DIR}/spirv_cross_util.cpp")
        target_include_directories(nebula_apple_spirv_cross SYSTEM PRIVATE "${NEBULA_SPIRV_CROSS_DIR}")
        target_link_libraries(nebula_apple_spirv_cross PRIVATE spirv-cross-msl)
        set_target_properties(nebula_apple_spirv_cross PROPERTIES
            OUTPUT_NAME spirv_cross RUNTIME_OUTPUT_DIRECTORY "${NEBULA_HOST_TOOLS}")
        set(nebula_apple_rt_cross "$<TARGET_FILE:nebula_apple_spirv_cross>")
        set(nebula_apple_rt_cross_dependency nebula_apple_spirv_cross)
    else()
        set(nebula_apple_rt_cross "${NEBULA_HOST_TOOLS}/spirv_cross")
        set(nebula_apple_rt_cross_dependency "${NEBULA_HOST_TOOLS}/spirv_cross")
    endif()
    set(nebula_apple_rt_dxc "${GALAXY_DXC_SPIRV}")
    if(NOT nebula_apple_rt_dxc)
        find_program(nebula_apple_path_dxc NAMES dxc dxc-3 HINTS "$ENV{VULKAN_SDK}/bin" "$ENV{VULKAN_SDK}/macOS/bin")
        if(nebula_apple_path_dxc)
            set(nebula_apple_rt_dxc "${nebula_apple_path_dxc}")
        endif()
    endif()
    # Apple's compiler takes every shader before the header is written, where the build machine has it.
    set(nebula_apple_rt_metal_check)
    if(NOT nebula_apple_no_metal_compiler)
        set(nebula_apple_rt_metal_check --metal ${nebula_apple_metal_sdk})
    endif()
endif()
if(NEBULA_METAL_RAY_TRACING)
    target_compile_definitions(galaxy_render_mtl PRIVATE NEBULA_METAL_RAY_TRACING=1)
    # The tracer's MSL, made at build (tools/dev/translate_rt_shaders_msl.py): rt_shaders_msl.h, kRtShaders (each table
    # shader's text and threadgroup, in RtShader's order) and kRtWaterPrograms (the water's programs and where each of
    # their registers sits in Metal's tables). dxc writes each shader's SPIR-V with every register at its Metal index,
    # SPIRV-Cross (built here from NEBULA_SPIRV_CROSS_DIR, the source the programs' MSL is made with) writes the MSL, and
    # with Apple's compiler on the build machine every shader is compiled once before the header is written (an error
    # refuses it). A Mac has no dxc of its own: the SPIR-V then comes from a `bound` run where there is one
    # (GALAXY_RT_SPIRV_FOR_METAL, its WORK folder with bound.tsv; build_macos.sh -R), or from a dxc with SPIR-V code
    # generation named or on the PATH (the Vulkan SDK's). A build with neither holds no tracer shaders: it warns here, the
    # back end refuses to start and galaxy_rt_mtl_context_tests fails on a device that traces. A folder named
    # GALAXY_RT_SHADER_DIR_MSL (holding rt_shaders_msl.h) is used as it is.
    if(NOT GALAXY_RT_SHADER_DIR_MSL)
        set(nebula_apple_rt_generated "${CMAKE_BINARY_DIR}/generated/rt_shaders")
        file(MAKE_DIRECTORY "${nebula_apple_rt_generated}")
        set(nebula_apple_rt_translate "${nebula_root}/tools/dev/translate_rt_shaders_msl.py")
        file(GLOB nebula_apple_rt_sources CONFIGURE_DEPENDS "${nebula_root}/runtime/shaders/rt/*.hlsl"
            "${nebula_root}/runtime/shaders/rt/*.hlsli" "${nebula_root}/runtime/shaders/rt/shaders.tsv"
            "${nebula_root}/runtime/shaders/water/*.hlsl" "${nebula_root}/runtime/shaders/water/*.hlsli"
            "${nebula_root}/runtime/shaders/pbr/*.hlsli")
        list(APPEND nebula_apple_rt_sources "${nebula_root}/runtime/src/render/rt/rt_bindings.hlsli"
            "${nebula_root}/runtime/src/render/mtl/rt_mtl_indices.h" "${nebula_apple_rt_translate}")
        set(nebula_apple_rt_command)
        if(nebula_apple_rt_dxc)
            set(nebula_apple_rt_command "${Python3_EXECUTABLE}" -X utf8 -I "${nebula_apple_rt_translate}" "${nebula_apple_rt_dxc}"
                "${nebula_apple_rt_cross}" "${nebula_apple_rt_generated}/rt_shaders_msl.h" ${nebula_apple_rt_metal_check})
            message(STATUS "Nebula: the tracer's MSL from ${nebula_apple_rt_dxc} and SPIRV-Cross")
        elseif(GALAXY_RT_SPIRV_FOR_METAL)
            if(NOT EXISTS "${GALAXY_RT_SPIRV_FOR_METAL}/bound.tsv")
                message(FATAL_ERROR "GALAXY_RT_SPIRV_FOR_METAL (${GALAXY_RT_SPIRV_FOR_METAL}) has no bound.tsv: give the WORK folder of "
                                    "a whole `translate_rt_shaders_msl.py bound DXC WORK` run of this tree")
            endif()
            file(GLOB nebula_apple_rt_spirv CONFIGURE_DEPENDS "${GALAXY_RT_SPIRV_FOR_METAL}/*.spv")
            list(APPEND nebula_apple_rt_sources "${GALAXY_RT_SPIRV_FOR_METAL}/bound.tsv" ${nebula_apple_rt_spirv})
            set(nebula_apple_rt_command "${Python3_EXECUTABLE}" -X utf8 -I "${nebula_apple_rt_translate}" cross "${nebula_apple_rt_cross}"
                "${GALAXY_RT_SPIRV_FOR_METAL}" "${nebula_apple_rt_generated}/rt_shaders_msl.h" ${nebula_apple_rt_metal_check})
            message(STATUS "Nebula: the tracer's MSL from the SPIR-V in ${GALAXY_RT_SPIRV_FOR_METAL} and SPIRV-Cross")
        else()
            message(WARNING "No dxc with SPIR-V code generation (GALAXY_DXC_SPIRV) and no bound SPIR-V (GALAXY_RT_SPIRV_FOR_METAL, "
                            "build_macos.sh -R): the Metal renderer holds no tracer shaders, ray tracing will not start on Metal "
                            "and galaxy_rt_mtl_context_tests fails on a device that traces")
        endif()
        if(nebula_apple_rt_command)
            add_custom_command(OUTPUT "${nebula_apple_rt_generated}/rt_shaders_msl.h"
                COMMAND ${nebula_apple_metal_environment} ${nebula_apple_rt_command}
                DEPENDS ${nebula_apple_rt_sources} ${nebula_apple_rt_cross_dependency}
                COMMENT "The tracer's MSL (translate_rt_shaders_msl.py)"
                USES_TERMINAL VERBATIM)
            add_custom_target(galaxy_rt_shaders_msl DEPENDS "${nebula_apple_rt_generated}/rt_shaders_msl.h")
            add_dependencies(galaxy_render_mtl galaxy_rt_shaders_msl)
            set(GALAXY_RT_SHADER_DIR_MSL "${nebula_apple_rt_generated}")
        endif()
    endif()
    if(GALAXY_RT_SHADER_DIR_MSL)
        target_include_directories(galaxy_render_mtl PRIVATE "${GALAXY_RT_SHADER_DIR_MSL}")
        target_compile_definitions(galaxy_render_mtl PRIVATE GALAXY_RT_MSL=1)
    endif()
    # The tracer on this Mac's own GPU (runtime/src/render/rt/rt_mtl_context_tests.mm): every pass and water program made,
    # none refused, a water program run on the GPU and timed. A Mac without a device that traces prints SKIPPED.
    if(nebula_apple_builds_tools AND CMAKE_SYSTEM_NAME STREQUAL "Darwin")
        add_executable(galaxy_rt_mtl_context_tests "${nebula_root}/runtime/src/render/rt/rt_mtl_context_tests.mm")
        set_source_files_properties("${nebula_root}/runtime/src/render/rt/rt_mtl_context_tests.mm" PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
        target_compile_features(galaxy_rt_mtl_context_tests PRIVATE cxx_std_20)
        target_include_directories(galaxy_rt_mtl_context_tests PRIVATE "${nebula_root}/runtime/include" "${nebula_root}/runtime/src"
            "${nebula_root}/native/include")
        target_link_libraries(galaxy_rt_mtl_context_tests PRIVATE galaxy_render_mtl galaxy_water "-framework Metal" "-framework Foundation")
    endif()
endif()
# The enhanced picture's MSL (runtime/shaders/pbr/compile_pbr_shaders.py msl or cross): pbr_shaders_msl.h, each program
# of the GPU's list with where its registers sit in Metal's tables, which SkyPostMtl (runtime/src/render/pbr/
# sky_post_mtl.mm) binds by. Made as the tracer's is: from a dxc with SPIR-V code generation, or from the SPIR-V of a
# `bound` run where there is one (GALAXY_PBR_SPIRV_FOR_METAL, its WORK folder with pbr_bound.tsv; build_macos.sh -R
# passes its pbr folder), with Apple's compiler taking every program where the build machine has it. Without either the
# walker refuses to start and the enhanced picture is not drawn on Metal. A folder named GALAXY_PBR_SHADER_DIR_MSL (holding
# pbr_shaders_msl.h) is used as it is.
if(NOT GALAXY_PBR_SHADER_DIR_MSL)
    set(nebula_apple_pbr_generated "${CMAKE_BINARY_DIR}/generated/pbr_shaders")
    file(MAKE_DIRECTORY "${nebula_apple_pbr_generated}")
    set(nebula_apple_pbr_compile "${nebula_root}/runtime/shaders/pbr/compile_pbr_shaders.py")
    file(GLOB nebula_apple_pbr_sources CONFIGURE_DEPENDS "${nebula_root}/runtime/shaders/pbr/*.hlsl" "${nebula_root}/runtime/shaders/pbr/*.hlsli"
        "${nebula_root}/runtime/shaders/rt/*.hlsli")
    list(APPEND nebula_apple_pbr_sources "${nebula_root}/runtime/src/render/rt/rt_bindings.hlsli" "${nebula_root}/runtime/src/render/pbr/gpu_binds_golden.txt"
        "${nebula_apple_pbr_compile}" "${nebula_root}/tools/dev/translate_rt_shaders_msl.py")
    set(nebula_apple_pbr_command)
    if(nebula_apple_rt_dxc)
        set(nebula_apple_pbr_command "${Python3_EXECUTABLE}" -X utf8 -I "${nebula_apple_pbr_compile}" msl "${nebula_apple_rt_dxc}" "${nebula_apple_rt_cross}"
            "${nebula_apple_pbr_generated}/pbr_shaders_msl.h" ${nebula_apple_rt_metal_check})
        message(STATUS "Nebula: the enhanced picture's MSL from ${nebula_apple_rt_dxc} and SPIRV-Cross")
    elseif(GALAXY_PBR_SPIRV_FOR_METAL)
        if(NOT EXISTS "${GALAXY_PBR_SPIRV_FOR_METAL}/pbr_bound.tsv")
            message(FATAL_ERROR "GALAXY_PBR_SPIRV_FOR_METAL (${GALAXY_PBR_SPIRV_FOR_METAL}) has no pbr_bound.tsv: give the WORK folder of "
                                "a whole `compile_pbr_shaders.py bound DXC WORK` run of this tree")
        endif()
        file(GLOB nebula_apple_pbr_spirv CONFIGURE_DEPENDS "${GALAXY_PBR_SPIRV_FOR_METAL}/*.spv")
        list(APPEND nebula_apple_pbr_sources "${GALAXY_PBR_SPIRV_FOR_METAL}/pbr_bound.tsv" ${nebula_apple_pbr_spirv})
        set(nebula_apple_pbr_command "${Python3_EXECUTABLE}" -X utf8 -I "${nebula_apple_pbr_compile}" cross "${nebula_apple_rt_cross}"
            "${GALAXY_PBR_SPIRV_FOR_METAL}" "${nebula_apple_pbr_generated}/pbr_shaders_msl.h" ${nebula_apple_rt_metal_check})
        message(STATUS "Nebula: the enhanced picture's MSL from the SPIR-V in ${GALAXY_PBR_SPIRV_FOR_METAL} and SPIRV-Cross")
    else()
        message(WARNING "No dxc with SPIR-V code generation (GALAXY_DXC_SPIRV) and no bound SPIR-V (GALAXY_PBR_SPIRV_FOR_METAL, "
                        "build_macos.sh -R with a pbr folder): the Metal renderer holds no programs of the enhanced picture's list")
    endif()
    if(nebula_apple_pbr_command)
        add_custom_command(OUTPUT "${nebula_apple_pbr_generated}/pbr_shaders_msl.h"
            COMMAND ${nebula_apple_metal_environment} ${nebula_apple_pbr_command}
            DEPENDS ${nebula_apple_pbr_sources} ${nebula_apple_rt_cross_dependency}
            COMMENT "The enhanced picture's MSL (compile_pbr_shaders.py)"
            USES_TERMINAL VERBATIM)
        add_custom_target(galaxy_pbr_shaders_msl DEPENDS "${nebula_apple_pbr_generated}/pbr_shaders_msl.h")
        add_dependencies(galaxy_pbr galaxy_pbr_shaders_msl)
        set(GALAXY_PBR_SHADER_DIR_MSL "${nebula_apple_pbr_generated}")
    endif()
endif()
if(GALAXY_PBR_SHADER_DIR_MSL)
    target_include_directories(galaxy_pbr PRIVATE "${GALAXY_PBR_SHADER_DIR_MSL}")
    target_compile_definitions(galaxy_pbr PRIVATE GALAXY_PBR_MSL=1)
endif()
# The list's walker for Metal, in the renderer's library; and the list walked on this Mac's own GPU with the game's own
# programs (runtime/src/render/pbr/sky_post_mtl_tests.mm): the picture of a small scene against looks from its pixels.
set(nebula_apple_sky_post "${nebula_root}/runtime/src/render/pbr/sky_post_mtl.mm")
set(nebula_apple_sky_post_seat "${nebula_root}/runtime/src/render/pbr/sky_post_seat_mtl.mm")
target_sources(galaxy_render_mtl PRIVATE "${nebula_apple_sky_post}" "${nebula_apple_sky_post_seat}")
set_source_files_properties("${nebula_apple_sky_post}" "${nebula_apple_sky_post_seat}" PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
if(nebula_apple_builds_tools AND CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    set(nebula_apple_pbr_dir "${nebula_root}/runtime/src/render/pbr")
    add_executable(galaxy_sky_post_mtl_tests "${nebula_apple_pbr_dir}/sky_post_mtl_tests.mm" "${nebula_apple_sky_post}"
        "${nebula_apple_pbr_dir}/gpu_scene.cpp" "${nebula_apple_pbr_dir}/pbr_test_tools.cpp")
    set_source_files_properties("${nebula_apple_pbr_dir}/sky_post_mtl_tests.mm" PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_compile_features(galaxy_sky_post_mtl_tests PRIVATE cxx_std_20)
    target_include_directories(galaxy_sky_post_mtl_tests PRIVATE "${nebula_root}/runtime/include" "${nebula_apple_pbr_dir}")
    target_link_libraries(galaxy_sky_post_mtl_tests PRIVATE galaxy_pbr "-framework Metal" "-framework Foundation")
    # And through the renderer's seat (sky_post_seat_mtl.mm): its context's device, ring and deferred releases.
    add_executable(galaxy_sky_post_seat_mtl_tests "${nebula_apple_pbr_dir}/sky_post_mtl_tests.mm" "${nebula_apple_pbr_dir}/gpu_scene.cpp"
        "${nebula_apple_pbr_dir}/pbr_test_tools.cpp")
    target_compile_definitions(galaxy_sky_post_seat_mtl_tests PRIVATE GALAXY_PBR_SEAT=1)
    target_compile_features(galaxy_sky_post_seat_mtl_tests PRIVATE cxx_std_20)
    target_include_directories(galaxy_sky_post_seat_mtl_tests PRIVATE "${nebula_root}/runtime/include" "${nebula_root}/runtime/src" "${nebula_apple_pbr_dir}"
        "${nebula_root}/native/include")
    target_link_libraries(galaxy_sky_post_seat_mtl_tests PRIVATE galaxy_render_mtl galaxy_pbr galaxy_water "-framework Metal" "-framework Foundation")
endif()
# The game's version, from the main project's file (as platform/sdl reads it for its own targets).
file(STRINGS "${nebula_root}/CMakeLists.txt" nebula_apple_project_line REGEX "^project\\(Nebula VERSION ")
string(REGEX MATCH "[0-9]+\\.[0-9]+\\.[0-9]+" nebula_apple_version "${nebula_apple_project_line}")
target_compile_definitions(galaxy_render_mtl PUBLIC NEBULA_GPU_METAL NEBULA_VERSION="${nebula_apple_version}${NEBULA_VERSION_SUFFIX}")
if(TARGET nebula_archive)
    target_compile_definitions(galaxy_render_mtl PUBLIC NEBULA_MOD_IMPORT=1)
    target_link_libraries(galaxy_render_mtl PUBLIC nebula_archive)
endif()
target_include_directories(galaxy_render_mtl PUBLIC "${nebula_root}/runtime/src" "${nebula_root}/runtime/include")
target_include_directories(galaxy_render_mtl PRIVATE "${nebula_root}/third_party/smaa" "${nebula_root}/native/include"
    "${nebula_apple_utility_msl_dir}")
target_link_libraries(galaxy_render_mtl PRIVATE nebula_msl)
# As platform/sdl gives galaxy_render_vk: TLS and gzip for the net services (luma_net.cpp), the save import's AES,
# hashes and inflate (save_transfer.cpp), and the game's GameData.bin check (a source property is its folder's, so
# platform/sdl's does not reach this folder's target); mods' WebP pictures (texture_pack_codecs.cpp).
target_link_libraries(galaxy_render_mtl PRIVATE nebula_bssl_ssl nebula_zinflate nebula_webpdec)
set_property(SOURCE "${nebula_root}/runtime/src/save_transfer.cpp" APPEND PROPERTY INCLUDE_DIRECTORIES
    "${nebula_root}/native/petari/include")
if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    # The settings' UPDATES rows (native_settings.cpp), as galaxy_render_vk has them on macOS: the service is
    # nebula_native's (CMakeLists.txt); iOS updates through its store.
    target_compile_definitions(galaxy_render_mtl PRIVATE NEBULA_UPDATE_CHECK=1)
endif()
target_link_libraries(galaxy_render_mtl PUBLIC "-framework Metal" "-framework QuartzCore" "-framework Foundation"
    "-framework CoreGraphics" "-framework IOSurface")
# MetalFX is asked for at run time (macOS 13, iOS 16): the program starts without it. The iOS Simulator's SDK has none
# (metalfx_mtl.mm makes no scaler there).
if(EXISTS "${CMAKE_OSX_SYSROOT}/System/Library/Frameworks/MetalFX.framework")
    target_link_libraries(galaxy_render_mtl PUBLIC "-weak_framework MetalFX")
endif()
# AV1 movies (a mod's movie, NMOV codec 1), as the other renderers decode them (P-116): the SDL folder's dav1d.
if(NEBULA_AV1 AND TARGET nebula_dav1d)
    target_link_libraries(galaxy_render_mtl PRIVATE nebula_dav1d)
    target_compile_definitions(galaxy_render_mtl PRIVATE NEBULA_AV1=1)
endif()
set_source_files_properties(${nebula_apple_mtl_backend} PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
# LumaCore's microphone and camera (runtime/src/luma_capture.cpp): AVFoundation's engine input and capture session.
# Only this renderer's library has them: luma_capture.cpp answers ABSENT where NEBULA_CAPTURE_APPLE is not defined.
set(nebula_apple_capture "${nebula_root}/runtime/src/luma_capture_apple.mm")
target_sources(galaxy_render_mtl PRIVATE "${nebula_apple_capture}")
set_source_files_properties("${nebula_apple_capture}" PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
target_compile_definitions(galaxy_render_mtl PRIVATE NEBULA_CAPTURE_APPLE=1)
target_link_libraries(galaxy_render_mtl PUBLIC "-framework AVFoundation" "-framework CoreMedia" "-framework CoreVideo")
# The programs' file in this library is Metal's (core/program_table.cpp includes it): the texts, or with Apple's
# compiler on the build machine the names of the functions in the app's Metal libraries (CMakeLists.txt).
set_source_files_properties("${nebula_root}/runtime/src/render/core/program_table.cpp" PROPERTIES
    COMPILE_DEFINITIONS "GALAXY_PROGRAM_BLOB=\"${nebula_apple_programs_blob}\"" OBJECT_DEPENDS "${nebula_apple_programs_blob}")
add_dependencies(galaxy_render_mtl nebula_apple_programs_msl_file nebula_apple_utility_files)

# The game on the Metal renderer with the SDL host: a development build until Apple's own host (host/) carries it.
get_target_property(nebula_apple_main_sources main SOURCES)
add_executable(nebula_metal ${nebula_apple_main_sources})
set_target_properties(nebula_metal PROPERTIES OUTPUT_NAME nebula-metal
    BUILD_RPATH "@executable_path;@executable_path/../Frameworks")
target_include_directories(nebula_metal PRIVATE "${nebula_root}/native/include" "${nebula_root}/runtime/include"
    "${nebula_root}/platform/sdl" "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(nebula_metal PRIVATE NEBULA_HOST_RENDERER=1 NEBULA_HOST_SDL=1 NEBULA_HOST_APPLE=1)
set_source_files_properties(${nebula_apple_host_sources} PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
target_link_libraries(nebula_metal PRIVATE galaxy_render_mtl SDL3::SDL3 "-framework CoreVideo")
if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    target_link_libraries(nebula_metal PRIVATE "-framework AppKit" "-framework CoreAudio")
else()
    # The iPhone and iPad app (platform/ios/build_ios.sh): SDL's UIKit window and lifecycle. The game module is in the
    # app's Frameworks folder, the program at the bundle's top.
    target_link_libraries(nebula_metal PRIVATE "-framework UIKit")
    # The iOS host's own pieces beside SDL's (platform/ios/ios_host.mm).
    set(nebula_ios_host_sources "${nebula_root}/platform/ios/ios_host.mm" "${nebula_root}/platform/ios/ios_setup.mm"
        "${nebula_root}/platform/ios/ios_touch.mm")
    target_sources(nebula_metal PRIVATE ${nebula_ios_host_sources})
    set_source_files_properties(${nebula_ios_host_sources} PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_include_directories(nebula_metal PRIVATE "${nebula_root}/platform/ios")
    target_link_libraries(nebula_metal PRIVATE "-framework UniformTypeIdentifiers" "-framework AVFAudio")
    # The program alone (CMake makes an iOS program an app bundle of its own by default): build_ios.sh packs the app.
    set_target_properties(nebula_metal PROPERTIES MACOSX_BUNDLE OFF
        BUILD_RPATH "@executable_path;@executable_path/Frameworks")
endif()

# The game as Apple's systems run it: the Metal renderer and Apple's own host (host_window_apple.mm,
# audio_device_apple.mm, display_clock_apple.mm): AppKit, Game Controller, Core Haptics, Core Audio. No SDL.
add_executable(nebula_native
    "${nebula_root}/native/host/host_main.cpp"
    "${nebula_root}/runtime/src/whole_lines.cpp"
    "${nebula_root}/platform/sdl/native_game_host_sdl.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/host_window_apple.mm"
    "${CMAKE_CURRENT_SOURCE_DIR}/luma_system_apple.mm"
    "${CMAKE_CURRENT_SOURCE_DIR}/pasteboard_image_apple.mm"
    "${CMAKE_CURRENT_SOURCE_DIR}/audio_device_apple.mm"
    "${CMAKE_CURRENT_SOURCE_DIR}/display_clock_apple.mm"
    "${nebula_root}/runtime/src/frame_phase.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/apple_host.mm"
    "${CMAKE_CURRENT_SOURCE_DIR}/setup_apple.mm"
    # A real Wii Remote (wiimote_hid.h) through IOKit's HID manager: a DolphinBar, or one paired over Bluetooth.
    "${CMAKE_CURRENT_SOURCE_DIR}/wiimote_link_apple.mm"
    "${nebula_root}/runtime/src/wiimote_hid.cpp"
    "${nebula_root}/runtime/src/wiimote_protocol.cpp"
    "${nebula_root}/runtime/src/input/wiimote_input.cpp"
    "${nebula_root}/runtime/src/input/wiimote_motion_pointer.cpp")
set_target_properties(nebula_native PROPERTIES OUTPUT_NAME Nebula)
target_include_directories(nebula_native PRIVATE "${nebula_root}/native/include" "${nebula_root}/runtime/include"
    "${nebula_root}/platform/sdl" "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(nebula_native PRIVATE NEBULA_HOST_RENDERER=1 NEBULA_HOST_SDL=1 NEBULA_HOST_APPLE=1
    NEBULA_HOST_NATIVE_APPLE=1)
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/host_window_apple.mm" "${CMAKE_CURRENT_SOURCE_DIR}/luma_system_apple.mm" "${CMAKE_CURRENT_SOURCE_DIR}/pasteboard_image_apple.mm" "${CMAKE_CURRENT_SOURCE_DIR}/audio_device_apple.mm"
    "${CMAKE_CURRENT_SOURCE_DIR}/setup_apple.mm" "${CMAKE_CURRENT_SOURCE_DIR}/wiimote_link_apple.mm" PROPERTIES COMPILE_OPTIONS "-fobjc-arc")

# The importer (crates/nebula-import), linked into each program for the first start's setup, the mods' cooker and
# the refusals' words: its static library for this processor, made by cargo (the crate's own manifest builds a shared
# library for the launcher; this asks for the archive without touching it).
if(NEBULA_APPLE_PLATFORM STREQUAL "ios-simulator")
    # The Simulator's own target: its objects name the Simulator's platform, which the linker checks.
    set(nebula_apple_rust_triple "aarch64-apple-ios-sim")
elseif(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set(nebula_apple_rust_triple "aarch64-apple-ios")
elseif(CMAKE_SYSTEM_PROCESSOR STREQUAL "arm64")
    set(nebula_apple_rust_triple "aarch64-apple-darwin")
else()
    set(nebula_apple_rust_triple "x86_64-apple-darwin")
endif()
find_program(NEBULA_CARGO cargo HINTS "$ENV{HOME}/.cargo/bin" REQUIRED)
set(nebula_apple_importer "${nebula_root}/target/${nebula_apple_rust_triple}/dist/libnebula_import.a")
file(GLOB_RECURSE nebula_apple_importer_sources CONFIGURE_DEPENDS "${nebula_root}/crates/nebula-import/src/*.rs")
add_custom_command(OUTPUT "${nebula_apple_importer}"
    COMMAND "${CMAKE_COMMAND}" -E env "MACOSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}"
            "IPHONEOS_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}"
            "${NEBULA_CARGO}" rustc --profile dist --target "${nebula_apple_rust_triple}" -p nebula-import --lib --crate-type staticlib
    WORKING_DIRECTORY "${nebula_root}"
    DEPENDS ${nebula_apple_importer_sources} "${nebula_root}/crates/nebula-import/Cargo.toml"
    USES_TERMINAL VERBATIM)
add_custom_target(nebula_apple_importer_file DEPENDS "${nebula_apple_importer}")
# Every program that compiles mod_plugins.cpp (galaxy_render_vk, whose sources galaxy_render_mtl takes) or host_main.cpp
# calls luma_validate_message and nebula_cook_overlay directly on Apple: main (MoltenVK on macOS, UIKit on iOS),
# nebula_metal and nebula_native.
foreach(program IN ITEMS main nebula_metal nebula_native)
    add_dependencies(${program} nebula_apple_importer_file)
    target_link_libraries(${program} PRIVATE "${nebula_apple_importer}" "-liconv" "-lresolv" "-framework Security")
endforeach()
foreach(nebula_apple_renderer_test galaxy_rt_mtl_context_tests galaxy_sky_post_seat_mtl_tests)
    if(TARGET ${nebula_apple_renderer_test})
        # A test that links the renderer's library whole, as the programs do: the importer it calls, Apple's frameworks.
        add_dependencies(${nebula_apple_renderer_test} nebula_apple_importer_file)
        target_link_libraries(${nebula_apple_renderer_test} PRIVATE "${nebula_apple_importer}" "-liconv" "-lresolv" "-framework Security"
            "-framework AppKit" "-framework CoreVideo" "-framework IOKit" "-framework ColorSync" "-framework ImageIO")
    endif()
endforeach()
target_link_libraries(nebula_native PRIVATE galaxy_render_mtl
    "-framework AppKit" "-framework GameController" "-framework CoreHaptics" "-framework AudioToolbox"
    "-framework CoreAudio" "-framework CoreVideo" "-framework IOKit" "-framework ColorSync" "-framework ImageIO")
if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    # The update check and install of the home screen (runtime/include/galaxy/update.h); iOS updates through its store.
    set(nebula_apple_update_objc "${nebula_root}/runtime/src/update/update_transport_apple.mm"
        "${nebula_root}/runtime/src/update/update_install_macos.mm")
    target_sources(nebula_native PRIVATE "${nebula_root}/runtime/src/update/update.cpp"
        "${nebula_root}/runtime/src/update/update_crypto.cpp" "${nebula_root}/runtime/src/update/update_probe_posix.cpp"
        ${nebula_apple_update_objc})
    set_source_files_properties(${nebula_apple_update_objc} TARGET_DIRECTORY nebula_native PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_compile_definitions(nebula_native PRIVATE NEBULA_UPDATE_CHECK=1)
    if(TARGET nebula_archive)
        # The diagnostics report modes (diag_report.h): zlib from the archive libraries, the update check's transport.
        target_sources(nebula_native PRIVATE "${nebula_root}/runtime/src/diag_report.cpp"
            "${nebula_root}/runtime/src/diag_seal.cpp")
        target_compile_definitions(nebula_native PRIVATE NEBULA_DIAG_REPORTS=1)
        # The report's seal (diag_seal.cpp): BoringSSL's HPKE.
        include("${nebula_root}/third_party/boringssl.cmake")
        target_link_libraries(nebula_native PRIVATE nebula_bssl_crypto)
    endif()
    target_link_libraries(nebula_native PRIVATE "-framework Foundation" "-framework CFNetwork" "-framework Security")
endif()

# The app's Metal libraries beside the program (a development run reads them there; build_macos.sh puts them in the
# app's Resources).
foreach(library IN LISTS nebula_apple_program_libraries)
    add_custom_command(TARGET nebula_native POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${library}" "$<TARGET_FILE_DIR:nebula_native>" VERBATIM)
endforeach()
