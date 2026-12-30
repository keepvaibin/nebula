# The native game on SDL3 platforms (Android, Linux, SteamOS): the shared render layer
# with the Vulkan renderer, the host's runtime pieces, and the SDL host. Dependencies are source checkouts named by
# the cache paths below; the game module is native/CMakeLists.txt.
cmake_minimum_required(VERSION 3.22)
project(NebulaSDL LANGUAGES C CXX)
# What the host computes for the game (a stick's position above all) is the same bits on every CPU: no multiply and
# add is fused into one rounding. Clang fuses them by default on CPUs with a fused multiply-add (arm64, and x86-64 at
# AVX2): a tablet's stick then differed from a computer's by one ulp, and its replay from the computer's (N-1064). The
# game module is built the same way (native/CMakeLists.txt). MSVC fuses none at /fp:precise without /fp:contract.
add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-ffp-contract=off>)
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/nebula_options.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/nebula_version.cmake")
nebula_version_define()
# Settings > ADVANCED without dev mode: test builds only (the main project's NEBULA_TEST_TOOLS).
option(NEBULA_TEST_TOOLS "Show the testing tools in Settings without dev mode (test builds, never a release)" OFF)
if(NEBULA_TEST_TOOLS)
    add_compile_definitions(NEBULA_TEST_TOOLS=1)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

get_filename_component(nebula_root "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(NEBULA_DEPS "" CACHE PATH "Folder of the dependency checkouts")
if(NOT IS_DIRECTORY "${NEBULA_DEPS}")
    message(FATAL_ERROR "Set NEBULA_DEPS to the folder of the dependency checkouts (platform/android/build_apk.ps1 -Deps)")
endif()
set(NEBULA_VULKAN_HEADERS_DIR "${NEBULA_DEPS}/Vulkan-Headers-vulkan-sdk-1.4.350.1" CACHE PATH "Vulkan-Headers")
set(NEBULA_VOLK_DIR "${NEBULA_DEPS}/volk-vulkan-sdk-1.4.350.1" CACHE PATH "volk")
set(NEBULA_VMA_DIR "${NEBULA_DEPS}/VulkanMemoryAllocator-v3.4.0" CACHE PATH "VulkanMemoryAllocator")
set(NEBULA_GLSLANG_SOURCE_DIR "${NEBULA_DEPS}/glslang-src" CACHE PATH "glslang source (External/spirv-tools inside)")
set(NEBULA_SDL_DIR "${NEBULA_DEPS}/SDL3-3.4.18" CACHE PATH "SDL3 source")

# The shader compiler, for mods' materials: glslang's HLSL front end and the SPIR-V optimizer.
set(ENABLE_GLSLANG_BINARIES OFF CACHE BOOL "" FORCE)
set(ENABLE_HLSL ON CACHE BOOL "" FORCE)
set(ENABLE_OPT ON CACHE BOOL "" FORCE)
set(GLSLANG_TESTS OFF CACHE BOOL "" FORCE)
set(GLSLANG_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(SPIRV_SKIP_TESTS ON CACHE BOOL "" FORCE)
set(SPIRV_SKIP_EXECUTABLES ON CACHE BOOL "" FORCE)
set(SPIRV_TOOLS_BUILD_STATIC ON CACHE BOOL "" FORCE)
add_subdirectory("${NEBULA_GLSLANG_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/glslang" EXCLUDE_FROM_ALL)
file(GLOB nebula_glslang_spirv_headers "${NEBULA_GLSLANG_SOURCE_DIR}/SPIRV/*.h" "${NEBULA_GLSLANG_SOURCE_DIR}/SPIRV/*.hpp")
file(COPY ${nebula_glslang_spirv_headers} DESTINATION "${CMAKE_BINARY_DIR}/glslang-include/glslang/SPIRV")
add_library(nebula_shader_compiler INTERFACE)
target_include_directories(nebula_shader_compiler SYSTEM INTERFACE
    "${CMAKE_BINARY_DIR}/glslang-include" "${NEBULA_GLSLANG_SOURCE_DIR}" "${NEBULA_GLSLANG_SOURCE_DIR}/External/spirv-tools/include")
target_link_libraries(nebula_shader_compiler INTERFACE glslang SPIRV glslang-default-resource-limits SPIRV-Tools-opt SPIRV-Tools-static)

add_library(nebula_vulkan_deps INTERFACE)
target_include_directories(nebula_vulkan_deps INTERFACE
    "${NEBULA_VULKAN_HEADERS_DIR}/include" "${NEBULA_VOLK_DIR}" "${NEBULA_VMA_DIR}/include")
target_compile_definitions(nebula_vulkan_deps INTERFACE NEBULA_GPU_VULKAN VK_NO_PROTOTYPES
    $<$<PLATFORM_ID:Android>:VK_USE_PLATFORM_ANDROID_KHR>)

# Android arm64: a Vulkan driver the player imports (Turnip, or another build for Adreno GPUs) in place of the
# system's, through libadrenotools (vk_context.cpp load_vulkan). Its two hooks, libhook_impl.so and libmain_hook.so,
# are built with libmain.so and go beside it in the APK (build_apk.ps1).
if(ANDROID AND ANDROID_ABI STREQUAL "arm64-v8a")
    set(NEBULA_ADRENOTOOLS_DIR "${NEBULA_DEPS}/libadrenotools-8fae8ce" CACHE PATH "libadrenotools, lib/linkernsbypass inside")
    add_subdirectory("${NEBULA_ADRENOTOOLS_DIR}" "${CMAKE_BINARY_DIR}/adrenotools" EXCLUDE_FROM_ALL)
endif()

# Shaders are compiled at build time by two tools that run on the build machine, galaxy_native_spirv and
# galaxy_utility_spirv (the renderer's HLSL front end): a device compiles nothing. A build for the machine it runs on
# (Linux) makes them itself, as the Windows Vulkan build does; a build for another system (Android, Apple's) takes them
# from NEBULA_HOST_TOOLS, the folder of a build that made them for the build machine.
set(NEBULA_HOST_TOOLS "" CACHE PATH "Folder of galaxy_native_spirv and galaxy_utility_spirv for the build machine (empty: built here)")
if(NEBULA_HOST_TOOLS STREQUAL "" AND NOT CMAKE_CROSSCOMPILING)
    include("${nebula_root}/cmake/post_shader_sources.cmake")
    set(galaxy_post_embed_cpp "${CMAKE_CURRENT_BINARY_DIR}/generated/post_shader_embed.cpp")
    galaxy_embed_post_sources("${galaxy_post_embed_cpp}" "${nebula_root}")
    add_executable(galaxy_native_spirv
        "${nebula_root}/tools/dev/native_spirv.cpp"
        "${nebula_root}/runtime/src/render/vk/shader_compile_vk.cpp")
    add_executable(galaxy_utility_spirv
        "${nebula_root}/tools/dev/utility_spirv.cpp"
        "${nebula_root}/runtime/src/render/vk/shader_compile_vk.cpp"
        "${nebula_root}/runtime/src/render/renderer_common.cpp"
        "${galaxy_post_embed_cpp}")
    foreach(tool galaxy_native_spirv galaxy_utility_spirv)
        target_include_directories(${tool} PRIVATE "${nebula_root}/runtime/include" "${nebula_root}/native/include")
        target_compile_features(${tool} PRIVATE cxx_std_20)
        target_link_libraries(${tool} PRIVATE nebula_vulkan_deps nebula_shader_compiler)
    endforeach()
else()
    if(NOT IS_DIRECTORY "${NEBULA_HOST_TOOLS}")
        message(FATAL_ERROR "A build for another system than the build machine's: set NEBULA_HOST_TOOLS to the folder of "
            "galaxy_native_spirv and galaxy_utility_spirv made for the build machine (a Windows Vulkan build's folder)")
    endif()
    add_executable(galaxy_native_spirv IMPORTED)
    set_target_properties(galaxy_native_spirv PROPERTIES IMPORTED_LOCATION "${NEBULA_HOST_TOOLS}/galaxy_native_spirv${CMAKE_HOST_EXECUTABLE_SUFFIX}")
    add_executable(galaxy_utility_spirv IMPORTED)
    set_target_properties(galaxy_utility_spirv PROPERTIES IMPORTED_LOCATION "${NEBULA_HOST_TOOLS}/galaxy_utility_spirv${CMAKE_HOST_EXECUTABLE_SUFFIX}")
endif()
include("${nebula_root}/cmake/native_materials.cmake")
galaxy_program_blob(galaxy_programs_spirv spirv)
set(galaxy_utility_spirv_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/utility_spirv")
file(MAKE_DIRECTORY "${galaxy_utility_spirv_dir}")
add_custom_command(OUTPUT "${galaxy_utility_spirv_dir}/utility_spirv_data.h"
    COMMAND galaxy_utility_spirv "${galaxy_utility_spirv_dir}/utility_spirv_data.h"
    COMMAND "${Python3_EXECUTABLE}" "${nebula_root}/tools/dev/spirv_index_check.py" --remove
        "${galaxy_utility_spirv_dir}/utility_spirv_data.h"
    DEPENDS galaxy_utility_spirv "${nebula_root}/tools/dev/spirv_index_check.py" VERBATIM)
# The header as a target of its own: the Apple build's MSL tool (platform/apple/metal.cmake), in another folder, waits
# for it.
add_custom_target(galaxy_utility_spirv_header DEPENDS "${galaxy_utility_spirv_dir}/utility_spirv_data.h")

set(rt "${nebula_root}/runtime/src")
add_library(galaxy_render_vk STATIC
    ${rt}/render/render_api.cpp
    ${rt}/render/render_config.cpp
    ${rt}/render/device_memory.cpp
    ${rt}/render/renderer_choice.cpp
    ${rt}/ui/menu_steps.cpp
    ${rt}/ui/native_settings.cpp
    ${rt}/ui/launcher.cpp
    ${rt}/ui/settings_model.cpp
    ${rt}/ui/settings_system_page.cpp
    ${rt}/ui/settings_benchmark_page.cpp
    ${rt}/ui/benchmark_menu.cpp
    ${rt}/ui/hdr_calibration.cpp
    ${rt}/ui/settings_advanced_page.cpp
    ${rt}/ui/settings_display_page.cpp
    ${rt}/ui/settings_access_page.cpp
    ${rt}/ui/settings_general_page.cpp
    ${rt}/ui/settings_retro_page.cpp
    ${rt}/ui/settings_graphics_page.cpp
    ${rt}/ui/settings_save_model.cpp
    ${rt}/ui/settings_transaction.cpp
    ${rt}/render/renderer_common.cpp
    ${rt}/render/screenshot.cpp
    ${rt}/render/gpu_upload_ring.cpp
    ${rt}/render/release_worker.cpp
    ${rt}/render/texture_store.cpp
    ${rt}/render/texture_pack.cpp
    ${rt}/render/texture_pack_codecs.cpp
    ${rt}/render/texture_pack_cache.cpp
    ${rt}/render/movie_playback.cpp
    ${rt}/render/movie_upscale.cpp
    ${rt}/render/frame_snapshot.cpp
    ${rt}/movie_video.cpp
    ${rt}/render/frame_pass.cpp
    ${rt}/render/post_process_settings.cpp
    ${rt}/render/render_core.cpp
    ${rt}/render/frame_schedule.cpp
    ${rt}/render/gpu_drains.cpp
    ${rt}/render/gpu_pass_times.cpp
    ${rt}/render/affine.cpp
    ${rt}/render/core/compose_plan.cpp
    ${rt}/render/core/draw_walker.cpp
    ${rt}/render/core/display_walk.cpp
    ${rt}/render/display_outputs.cpp
    ${rt}/render/core/pairing.cpp
    ${rt}/render/core/pipelines.cpp
    ${rt}/render/core/program_table.cpp
    ${rt}/render/core/registries.cpp
    ${rt}/render/core/pipelines_vk.cpp
    ${rt}/render/core/encoder_vk.cpp
    ${rt}/render/galaxy_select.cpp
    ${rt}/benchmark_recommend.cpp
    ${rt}/benchmark.cpp
    ${rt}/benchmark_stats.cpp
    ${rt}/benchmark_results.cpp
    ${rt}/benchmark_compare.cpp
    ${rt}/strict_json.cpp
    ${rt}/render/frame_interpolation.cpp
    ${rt}/frame_telemetry.cpp
    ${rt}/perf_hint.cpp
    ${rt}/pacing.cpp
    ${rt}/pacing_recorder.cpp
    ${rt}/render/vk/vk_context.cpp
    # The ray tracing capability record vk_context.cpp stores, the tracer's shader table, the gate the renderer and the
    # render core ask (rt_active: compiled out on Android) and the stage table the host hands the pak's rows to. The
    # tracer itself is added below, for Linux.
    ${rt}/render/rt/rt_caps.cpp
    ${rt}/render/rt/rt_shaders.cpp
    ${rt}/render/rt/rt_active.cpp
    ${rt}/render/core/rt_stages.cpp
    ${rt}/render/vk/device_quirks_vk.cpp
    ${rt}/render/vk/vk_libraries.cpp
    ${rt}/render/vk/utility_spirv.cpp
    ${rt}/render/vk/texture_backend_vk.cpp
    ${rt}/render/mod_shaders.cpp
    ${rt}/render/mod_shader_build.cpp
    ${rt}/render/vk/mod_shader_compile_vk.cpp
    ${rt}/render/mod_post.cpp
    ${rt}/render/xr/xr_bridge.cpp
    ${rt}/render/vk/mod_post_vk.cpp
    ${rt}/render/vk/mod_shader_present_vk.cpp
    ${rt}/render/vk/shader_compile_vk.cpp
    ${rt}/render/vk/compile_journal.cpp
    ${rt}/render/vk/display_vk.cpp
    ${rt}/render/vk/renderer_vk.cpp
    ${rt}/render/present_slots.cpp
    ${rt}/render/vk/ambient_occlusion_vk.cpp
    ${rt}/render/vk/temporal_upscaler_vk.cpp
    ${rt}/render/vk/sgsr2_vk.cpp
    ${rt}/render/vk/ffx_vk_forward.cpp
    ${rt}/render/vk/fsr_frame_generation_vk.cpp
    ${rt}/render/vk/vendor_latency_vk.cpp
    ${rt}/render/vendor_latency.cpp
    ${rt}/render/vk/scene_camera_vk.cpp
    ${rt}/render/vk/compose_rows_vk.cpp
    ${rt}/render/vk/renderer_vk_frame.cpp
    ${rt}/render/vk/post_process_vk.cpp
    ${rt}/render/vk/game_bloom_vk.cpp
    "${galaxy_utility_spirv_dir}/utility_spirv_data.h"
    ${rt}/runtime_settings.cpp
    ${rt}/host_extension.cpp
    ${rt}/luma_services_host.cpp
    ${rt}/luma_system.cpp
    ${rt}/luma_mods.cpp
    ${rt}/luma_fs.cpp
    ${rt}/luma_net.cpp
    ${rt}/luma_net_reach.cpp
    ${rt}/luma_presence.cpp
    ${rt}/luma_assets.cpp
    ${rt}/luma_audio.cpp
    ${rt}/luma_capture.cpp
    ${rt}/luma_input.cpp
    ${rt}/achievements.cpp
    ${rt}/achievement_hook.cpp
    ${rt}/recomp_achievements.cpp
    ${rt}/retro_achievements.cpp
    ${rt}/retro_achievements_core.cpp
    ${rt}/retro_achievements_crypto.cpp
    ${rt}/retro_achievements_memory.cpp
    ${rt}/retro_achievements_net_bssl.cpp
    ${rt}/retro_achievements_phone.cpp
    ${rt}/retro_achievements_phone_server.cpp
    ${rt}/retro_achievements_qr.cpp
    ${rt}/live_pause.cpp
    ${rt}/stats.cpp
    ${rt}/input_bindings.cpp
    ${rt}/input/mod_actions.cpp
    ${rt}/ui/rich_text.cpp
    ${rt}/host_pointer_events.cpp
    ${rt}/input/wiimote_motion.cpp
    ${rt}/input/controls_engine.cpp
    ${rt}/input/live_controls_engine.cpp
    ${rt}/input/co_star.cpp
    ${rt}/input/extension_devices.cpp
    ${rt}/native_input.cpp
    ${rt}/pointer_control.cpp
    ${rt}/rumble.cpp
    ${rt}/switch_controller.cpp
    ${rt}/tilt.cpp
    ${rt}/audio_mixer.cpp
    ${rt}/speaker_law.cpp
    ${rt}/audio_dsp.cpp
    ${rt}/native_audio.cpp
    ${rt}/movie_audio.cpp
    ${rt}/atomic_file.cpp
    ${rt}/asset_store.cpp
    ${rt}/async_read.cpp
    ${rt}/save_files.cpp
    ${rt}/one_game_posix.cpp
    ${rt}/save_transfer.cpp
    ${rt}/mii_import.cpp
    ${rt}/mii_formats.cpp
    ${rt}/mod_xml.cpp
    ${rt}/luma.cpp
    ${rt}/dev_session.cpp
    ${rt}/mod_log.cpp
    ${rt}/mod_check.cpp
    ${rt}/luma_game_store.cpp
    ${rt}/mod_screens.cpp
    ${rt}/mod_start_check.cpp
    ${rt}/mod_plugins.cpp
    ${rt}/game_module.cpp
    ${rt}/rt_game_bridge.cpp
    ${nebula_root}/native/host/luma_guard.cpp
    ${nebula_root}/native/host/crash_watch.cpp
    ${rt}/mods.cpp
    ${rt}/mod_consent.cpp
    ${rt}/texture_categories.cpp
    ${rt}/dolphin_pack.cpp
    ${rt}/crash_report.cpp
    ${rt}/discord_presence.cpp
    ${rt}/controller_roster.cpp
    ${rt}/wiimote_speaker.cpp)
# Mod import (folders and archives), on iOS as well: the importer is the same, the archives come from the document
# picker or Nebula's folder in the Files app.
if(TRUE)
    set(NEBULA_ARCHIVE_SOURCES "${nebula_root}/third_party/archive" CACHE PATH "zlib, xz and libarchive sources")
    include("${nebula_root}/cmake/archive_deps.cmake")
    target_sources(galaxy_render_vk PRIVATE ${rt}/mod_import.cpp)
    target_link_libraries(galaxy_render_vk PUBLIC nebula_archive)
    # The host's stand-in importer (host_window_sdl.cpp) is for the systems without this one.
    target_compile_definitions(galaxy_render_vk PUBLIC NEBULA_MOD_IMPORT=1)
endif()
# TLS (BoringSSL) and gzip answers for the net services (luma_net.cpp, net 1.3), on every platform this builds; mods'
# WebP pictures (texture_pack_codecs.cpp).
include("${nebula_root}/third_party/boringssl.cmake")
include("${nebula_root}/third_party/zlib_inflate.cmake")
include("${nebula_root}/third_party/libwebp.cmake")
target_link_libraries(galaxy_render_vk PRIVATE nebula_bssl_ssl nebula_zinflate nebula_webpdec)
# RetroAchievements (runtime/src/retro_achievements*): rcheevos, and on Apple's systems NSURLSession for its requests.
include("${nebula_root}/third_party/rcheevos.cmake")
target_link_libraries(galaxy_render_vk PRIVATE nebula_rcheevos)
if(APPLE)
    target_sources(galaxy_render_vk PRIVATE ${rt}/retro_achievements_net_apple.mm)
    set_source_files_properties(${rt}/retro_achievements_net_apple.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_link_libraries(galaxy_render_vk PRIVATE "-framework Foundation")
endif()
# Save import (save_transfer.cpp) checks a GameData.bin with the game's own check (SaveFileFormat.hpp).
set_property(SOURCE ${rt}/save_transfer.cpp APPEND PROPERTY INCLUDE_DIRECTORIES "${nebula_root}/native/petari/include")
target_include_directories(galaxy_render_vk PUBLIC "${nebula_root}/runtime/src")
target_include_directories(galaxy_render_vk PUBLIC "${nebula_root}/runtime/include")
target_include_directories(galaxy_render_vk SYSTEM PRIVATE "${nebula_root}/third_party/openxr/include")
target_include_directories(galaxy_render_vk PRIVATE "${nebula_root}/third_party/smaa" "${nebula_root}/native/include" "${galaxy_utility_spirv_dir}")
# vk_mem_alloc.h leaves pointer nullability unannotated.
target_compile_options(galaxy_render_vk PRIVATE -Wno-nullability-completeness)
target_link_libraries(galaxy_render_vk PUBLIC nebula_vulkan_deps)
target_link_libraries(galaxy_render_vk PRIVATE nebula_shader_compiler)
if(TARGET adrenotools)
    target_link_libraries(galaxy_render_vk PRIVATE adrenotools)
    target_compile_definitions(galaxy_render_vk PRIVATE NEBULA_ADRENOTOOLS=1)
endif()
# AV1 movies: dav1d 1.5.1 built in-tree.
option(NEBULA_AV1 "Decode AV1 movies with dav1d" ON)
if(NEBULA_AV1)
    include("${nebula_root}/cmake/dav1d.cmake")
    target_link_libraries(galaxy_render_vk PRIVATE nebula_dav1d)
    target_compile_definitions(galaxy_render_vk PRIVATE NEBULA_AV1=1)
endif()

# AMD FSR 3 (cmake/fidelityfx_android.cmake).
include("${nebula_root}/cmake/fidelityfx_android.cmake")
nebula_fidelityfx_android("${NEBULA_VULKAN_HEADERS_DIR}/include" "${rt}/render/vk/ffx_portable.h" "${rt}/render/vk/ffx_vk_names.h")
if(TARGET nebula_fidelityfx_vk)
    target_link_libraries(galaxy_render_vk PRIVATE nebula_fidelityfx_vk)
    set_source_files_properties(${rt}/render/vk/temporal_upscaler_vk.cpp PROPERTIES
        COMPILE_OPTIONS "-include;${rt}/render/vk/ffx_portable.h")
endif()

# The shared shading (galaxy_pbr: the surfaces and suns) and the native water engine (galaxy_water), as the Windows
# renderers and Apple's (platform/apple/metal.cmake) have them.
# Linux runs the tests of what this build holds on its own GPUs: `cmake --build <build> --target nebula_sdl_tests`, then
# ctest. They are not part of the program's build. The shared lists (pbr_sources.cmake) add theirs through galaxy_test, as
# the main project's tests are made (cmake/unit_tests.cmake).
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    enable_testing()
    find_package(Threads REQUIRED)
    add_custom_target(nebula_sdl_tests)
    add_library(galaxy_test_own_folder OBJECT EXCLUDE_FROM_ALL "${nebula_root}/runtime/src/test_own_folder.cpp")
    target_include_directories(galaxy_test_own_folder PRIVATE "${nebula_root}/runtime/include" "${nebula_root}/native/include")
    target_compile_features(galaxy_test_own_folder PRIVATE cxx_std_20)
    target_link_libraries(galaxy_test_own_folder PRIVATE nebula_vulkan_deps)
    function(galaxy_test name)
        cmake_parse_arguments(arg "" "" "SOURCES;LIBS;ARGS" ${ARGN})
        add_executable(${name} EXCLUDE_FROM_ALL $<TARGET_OBJECTS:galaxy_test_own_folder> ${arg_SOURCES})
        # A Vulkan build's tests (nebula_vulkan_deps: NEBULA_GPU_VULKAN, the headers), with the game's headers.
        target_include_directories(${name} PRIVATE "${nebula_root}/runtime/include" "${nebula_root}/native/include")
        target_compile_features(${name} PRIVATE cxx_std_20)
        target_link_libraries(${name} PRIVATE ${arg_LIBS} nebula_vulkan_deps Threads::Threads ${CMAKE_DL_LIBS})
        add_test(NAME ${name} COMMAND ${name} ${arg_ARGS})
        add_dependencies(nebula_sdl_tests ${name})
    endfunction()
endif()
include("${nebula_root}/runtime/src/render/pbr/pbr_sources.cmake")
include("${nebula_root}/runtime/src/render/water/water_sources.cmake")
add_library(galaxy_water STATIC ${GALAXY_WATER_SOURCES})
target_include_directories(galaxy_water PUBLIC "${nebula_root}/runtime/include")
target_compile_features(galaxy_water PUBLIC cxx_std_20)
target_link_libraries(galaxy_render_vk PRIVATE galaxy_pbr galaxy_water)
# What the host hands the renderer on every SDL system (host_main.cpp): the pak's surfaces and suns at start
# (set_rt_surfaces, core/rt_records.cpp) and each stage's water pak as the game names the stage (set_rt_pak_reader and
# note_rt_fluid_stage, rt/rt_fluid_stage.cpp: the desktop tier's Fluid.nfld, for the tracer). On Android both are no-ops
# (rt/rt_fluid_stage.h: no tracer there), so nothing reads a stage's FluidMobile.nfld yet.
target_sources(galaxy_render_vk PRIVATE ${rt}/render/core/rt_records.cpp ${rt}/render/rt/rt_fluid_stage.cpp)
# Linux: the tracer, as the Windows Vulkan renderer has it (runtime/src/render/rt/rt_sources.cmake's galaxy_rt_common, the
# Vulkan back end and galaxy_rt_walk; platform/linux/check_sdl_sources.py holds this list to that one). NEBULA_RT_HOST makes
# the render core call the frame graph. The shaders: GALAXY_RT_SHADER_DIR_SPIRV, the folder of rt_shaders_spirv.h
# (tools/dev/compile_rt_shaders.py spirv, with a dxc that writes SPIR-V). A build without them holds none: ray tracing
# never starts and galaxy_rt_vk_context_tests fails on a device that can trace. A build that makes a package with ray
# tracing (NEBULA_REQUIRE_RT, a CMake or environment variable) stops without them. Android has no tracer (rt_active.h);
# Apple's has its own Metal back end (platform/apple/metal.cmake).
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(GALAXY_RT_SHADER_DIR_SPIRV "" CACHE PATH "Folder of rt_shaders_spirv.h (tools/dev/compile_rt_shaders.py spirv)")
    set(nebula_sdl_rt_dir "${rt}/render/rt")
    target_sources(galaxy_render_vk PRIVATE
        "${nebula_sdl_rt_dir}/rt_denoiser.cpp"
        "${nebula_sdl_rt_dir}/rt_nrd_library.cpp"
        "${nebula_sdl_rt_dir}/rt_nrd_pass.cpp"
        "${nebula_sdl_rt_dir}/rt_geometry.cpp"
        "${nebula_sdl_rt_dir}/rt_omm_upload.cpp"
        "${nebula_sdl_rt_dir}/rt_pose_pass.cpp"
        "${nebula_sdl_rt_dir}/vis_buffer.cpp"
        "${nebula_sdl_rt_dir}/rt_scene.cpp"
        "${nebula_sdl_rt_dir}/rt_transient_heap.cpp"
        "${nebula_sdl_rt_dir}/rt_program.cpp"
        "${nebula_sdl_rt_dir}/rt_water_device.cpp"
        "${nebula_sdl_rt_dir}/rt_water_scene.cpp"
        "${rt}/render/vk/rt_vk_backend.cpp"
        "${rt}/render/core/rt_walk.cpp"
        "${rt}/render/core/rt_glue.cpp"
        "${rt}/render/core/rt_emitters.cpp")
    target_compile_definitions(galaxy_render_vk PUBLIC NEBULA_RT_HOST=1)  # its headers ask for it: one answer in the whole program
    target_link_libraries(galaxy_render_vk PRIVATE ${CMAKE_DL_LIBS})  # rt_game_bridge.cpp finds the game module's record
    if(GALAXY_RT_SHADER_DIR_SPIRV)
        if(NOT EXISTS "${GALAXY_RT_SHADER_DIR_SPIRV}/rt_shaders_spirv.h")
            message(FATAL_ERROR "GALAXY_RT_SHADER_DIR_SPIRV (${GALAXY_RT_SHADER_DIR_SPIRV}) holds no rt_shaders_spirv.h")
        endif()
        target_include_directories(galaxy_render_vk PRIVATE "${GALAXY_RT_SHADER_DIR_SPIRV}")
        target_compile_definitions(galaxy_render_vk PRIVATE GALAXY_RT_SPIRV=1)
    elseif(NEBULA_REQUIRE_RT OR "$ENV{NEBULA_REQUIRE_RT}" MATCHES "^(ON|on|1|TRUE|true|YES|yes|Y|y)$")
        message(FATAL_ERROR "No GALAXY_RT_SHADER_DIR_SPIRV: this build makes a package with ray tracing (NEBULA_REQUIRE_RT), "
                            "and without the tracer's shaders the program would hold no ray tracer")
    else()
        message(WARNING "No GALAXY_RT_SHADER_DIR_SPIRV: the Vulkan renderer holds no tracer shaders, ray tracing will not "
                        "start and galaxy_rt_vk_context_tests fails on a ray-tracing device")
    endif()
endif()
# The ready header is taken only when it was made from these sources (cmake/rt_ready_headers.cmake).
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND GALAXY_RT_SHADER_DIR_SPIRV)
    include("${nebula_root}/cmake/rt_ready_headers.cmake")
    nebula_rt_ready_headers(spirv "${GALAXY_RT_SHADER_DIR_SPIRV}" "${nebula_root}")
endif()
if(COMMAND galaxy_test)
    # The Vulkan device's tracer features and every pass of the tracer made by the driver, none refused (a machine with no
    # Vulkan prints SKIPPED); the fatal signal's report (crash_log.cpp).
    galaxy_test(galaxy_rt_vk_context_tests SOURCES "${rt}/render/vk/rt_vk_context_tests.cpp" LIBS galaxy_render_vk)
    galaxy_test(galaxy_crash_log_tests SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/crash_log_tests.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/crash_log.cpp")
    # 1P gamepad + 2P mouse (co_star_mouse_sdl.h): a mouse's pointer and buttons are player 2's, a finger stays player 1's.
    galaxy_test(galaxy_co_star_mouse_sdl_tests SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/co_star_mouse_sdl_tests.cpp")
    # A sound stream the system takes back again and again (lost_streams.h, Android's), in SDL's own audio with its dummy
    # driver: the device's thread, SDL's log, the main thread and the clock.
    galaxy_test(galaxy_audio_device_sdl_tests SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/audio_device_sdl_tests.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/audio_device_sdl.cpp" "${rt}/speaker_law.cpp" "${rt}/audio_dsp.cpp" LIBS SDL3::SDL3)
    target_include_directories(galaxy_audio_device_sdl_tests PRIVATE "${nebula_root}/runtime/src")
    target_compile_definitions(galaxy_audio_device_sdl_tests PRIVATE NEBULA_LOST_STREAMS_TEST=1)
    # The motor value: a percent of strength, so full strength runs the motors at full (rumble_level_sdl.h).
    galaxy_test(galaxy_rumble_level_sdl_tests SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/rumble_level_sdl_tests.cpp")
    # A controller's light, motors and link (pad_hardware_sdl.h) on a controller SDL makes up: what it is told.
    galaxy_test(galaxy_pad_hardware_sdl_tests SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/pad_hardware_sdl_tests.cpp" LIBS SDL3::SDL3)
    # The Linux display clock's refresh grid from the presents, which the frame phase's step slots come from.
    galaxy_test(galaxy_present_grid_sdl_tests SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/present_grid_sdl_tests.cpp")
    # The render queue's place for the game and desktop Linux's newest picture's rule (render_queue.h), which this host
    # follows: a render thread slower than the steps presents every picture.
    galaxy_test(galaxy_render_queue_tests SOURCES "${rt}/render/render_queue_tests.cpp")
    # The stage interface of the HLSL front end's modules (shader_compile_vk.h): a pixel stage keeps every varying it
    # declares, so a pair that shares one Varyings has no output the pixel stage does not take (OutputNotConsumed).
    galaxy_test(galaxy_vk_stage_interface_tests SOURCES "${rt}/render/vk/stage_interface_tests.cpp"
        "${rt}/render/vk/shader_compile_vk.cpp" LIBS nebula_shader_compiler)
    foreach(test galaxy_co_star_mouse_sdl_tests galaxy_rumble_level_sdl_tests galaxy_pad_hardware_sdl_tests galaxy_present_grid_sdl_tests
            galaxy_vk_stage_interface_tests)
        target_compile_options(${test} PRIVATE -Wall -Wextra -Werror)
    endforeach()
endif()

# audio_device_sdl.cpp counts the sound streams Android takes back by this line of SDL's log: another SDL without it would
# open them without end again.
file(STRINGS "${NEBULA_SDL_DIR}/src/audio/aaudio/SDL_aaudio.c" nebula_sdl_stream_lost
    REGEX "SDL_LogError\\(SDL_LOG_CATEGORY_AUDIO, \"aaudio: Audio device triggered error")
if(NOT nebula_sdl_stream_lost)
    message(FATAL_ERROR "SDL (${NEBULA_SDL_DIR}) no longer says \"Audio device triggered error\": see kStreamLost in audio_device_sdl.cpp")
endif()

# SDL3: the window, Vulkan surface, audio, gamepads and touch. Android loads libSDL3.so from SDL's Java activity.
# Apple's build (platform/apple) asks for the static library instead (NEBULA_SDL_STATIC): an iPhone app carries no loose
# dylib, and SDL3::SDL3 is then the static one.
if(NOT NEBULA_SDL_STATIC)
    set(SDL_SHARED ON CACHE BOOL "" FORCE)
    set(SDL_STATIC OFF CACHE BOOL "" FORCE)
endif()
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
add_subdirectory("${NEBULA_SDL_DIR}" SDL3 EXCLUDE_FROM_ALL)
if(ANDROID)
    # luma_capture.cpp asks the player for a microphone or camera through SDL (SDL_RequestAndroidPermission, plan
    # 8.2 c): SDL's headers here; the function comes with libSDL3.so, which main links.
    target_link_libraries(galaxy_render_vk PRIVATE SDL3::Headers)
    # svc.display's second screens (display_backend_android.cpp, with the app's Displays.kt).
    target_sources(galaxy_render_vk PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/display_backend_android.cpp")
    target_compile_definitions(galaxy_render_vk PRIVATE NEBULA_DISPLAY_BACKEND=1)
    target_link_libraries(galaxy_render_vk PRIVATE android)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # luma_capture.cpp's Linux backend: SDL3's recording and camera.
    target_link_libraries(galaxy_render_vk PRIVATE SDL3::SDL3)
    target_compile_definitions(galaxy_render_vk PRIVATE NEBULA_CAPTURE_SDL=1)
    # svc.display's windows and second screens (display_backend_sdl.cpp).
    target_sources(galaxy_render_vk PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/display_backend_sdl.cpp")
    target_compile_definitions(galaxy_render_vk PRIVATE NEBULA_DISPLAY_BACKEND=1)
    # The same backend against the machine's own microphone and camera, without the game (capture_probe.cpp): built by hand,
    # `cmake --build <build> --target nebula_capture_probe`, on a machine that has them.
    add_executable(nebula_capture_probe EXCLUDE_FROM_ALL "${CMAKE_CURRENT_SOURCE_DIR}/capture_probe.cpp"
        "${nebula_root}/runtime/src/luma_capture.cpp")
    target_include_directories(nebula_capture_probe PRIVATE "${nebula_root}/native/include" "${nebula_root}/runtime/include")
    target_compile_features(nebula_capture_probe PRIVATE cxx_std_20)
    target_compile_definitions(nebula_capture_probe PRIVATE NEBULA_CAPTURE_SDL=1)
    target_link_libraries(nebula_capture_probe PRIVATE SDL3::SDL3)
    set_target_properties(nebula_capture_probe PROPERTIES BUILD_RPATH "$ORIGIN")
endif()

# The native game's host on SDL (native/host/host_main.cpp with NEBULA_HOST_SDL): libmain.so on Android (SDL's
# activity calls its SDL_main), an executable elsewhere.
set(host_sources
    "${nebula_root}/native/host/host_main.cpp"
    "${nebula_root}/runtime/src/hidden_start.cpp"
    "${nebula_root}/runtime/src/whole_lines.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/host_window_sdl.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/luma_system_sdl.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/audio_device_sdl.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/display_clock.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/thread_sampler.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/crash_log.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/native_game_host_sdl.cpp")
if(ANDROID)
    # A real Wii Remote on a DolphinBar (wiimote_hid.h over wiimote_link_android.cpp).
    list(APPEND host_sources
        "${CMAKE_CURRENT_SOURCE_DIR}/wiimote_link_android.cpp"
        ${rt}/wiimote_hid.cpp
        ${rt}/wiimote_protocol.cpp
        ${rt}/input/wiimote_input.cpp
        ${rt}/input/wiimote_motion_pointer.cpp)
    add_library(main SHARED ${host_sources})
    # aaudio, camera2ndk, mediandk: LumaCore's capture services (runtime/src/luma_capture.cpp).
    target_link_libraries(main PRIVATE android log nativewindow aaudio camera2ndk mediandk)
else()
    add_executable(main ${host_sources})
    set_target_properties(main PROPERTIES OUTPUT_NAME nebula)
endif()
target_sources(main PRIVATE ${galaxy_programs_spirv})
target_include_directories(main PRIVATE "${nebula_root}/native/include" "${nebula_root}/runtime/include")
target_compile_definitions(main PRIVATE NEBULA_HOST_RENDERER=1 NEBULA_HOST_SDL=1)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT ANDROID)
    target_compile_definitions(main PRIVATE NEBULA_DISPLAY_SDL=1)
endif()
target_include_directories(main PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(main PRIVATE galaxy_render_vk SDL3::SDL3)
if(TARGET adrenotools)
    add_dependencies(main hook_impl main_hook)
endif()
# Whether the system has a way to the internet: svc.system asks on every platform.
target_sources(main PRIVATE ${rt}/connectivity.cpp)
# The diagnostics report modes (diag_report.h): zlib from the archive libraries.
if(NOT IOS)
    target_sources(main PRIVATE ${rt}/diag_report.cpp ${rt}/diag_seal.cpp)
    target_compile_definitions(main PRIVATE NEBULA_DIAG_REPORTS=1)
    # The report's seal (diag_seal.cpp): BoringSSL's HPKE.
    target_link_libraries(main PRIVATE nebula_bssl_crypto)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT ANDROID)
    # The update check and install of the home screen (runtime/include/galaxy/update.h): libcurl is opened at run time.
    target_sources(main PRIVATE ${rt}/update/update.cpp ${rt}/update/update_crypto.cpp ${rt}/update/update_transport_curl.cpp
        ${rt}/update/update_install_linux.cpp ${rt}/update/update_probe_posix.cpp ${rt}/vendor_download.cpp ${rt}/mod_fetch.cpp)
    target_compile_definitions(main PRIVATE NEBULA_UPDATE_CHECK=1)
    target_compile_definitions(galaxy_render_vk PRIVATE NEBULA_UPDATE_CHECK=1)  # the settings' UPDATES rows
    target_link_libraries(main PRIVATE ${CMAKE_DL_LIBS})
    # The program finds libSDL3.so.0 in its own folder (RUNPATH $ORIGIN), where the package puts it, and names no
    # folder of the build machine. SDL's library is built beside the program, so a build folder runs as it is.
    set_target_properties(SDL3-shared PROPERTIES LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
    set_target_properties(main PROPERTIES BUILD_WITH_INSTALL_RPATH TRUE INSTALL_RPATH "$ORIGIN")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    # macOS: NSURLSession for the check, the signed app bundle replaced in place (update_install_macos.mm).
    target_sources(main PRIVATE ${rt}/update/update.cpp ${rt}/update/update_crypto.cpp ${rt}/update/update_transport_apple.mm
        ${rt}/update/update_install_macos.mm ${rt}/update/update_probe_posix.cpp ${rt}/vendor_download.cpp ${rt}/mod_fetch.cpp)
    target_compile_definitions(main PRIVATE NEBULA_UPDATE_CHECK=1)
    target_compile_definitions(galaxy_render_vk PRIVATE NEBULA_UPDATE_CHECK=1)
    target_link_libraries(main PRIVATE "-framework Security" "-framework CFNetwork")
endif()

# The launcher's mod and Mii import on Android (libnebula_mods.so): the game's own importers, in the launcher's process.
if(ANDROID)
    add_library(nebula_mods SHARED
        "${CMAKE_CURRENT_SOURCE_DIR}/mod_import_jni.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/mii_import_jni.cpp"
        ${rt}/mii_import.cpp
        ${rt}/mii_formats.cpp
        ${rt}/mod_import.cpp
        ${rt}/mod_check.cpp
        ${rt}/luma_game_store.cpp
        ${rt}/mods.cpp
        ${rt}/mod_consent.cpp
        ${rt}/mod_xml.cpp
        ${rt}/luma.cpp
        ${rt}/texture_categories.cpp
        ${rt}/dolphin_pack.cpp
        ${rt}/asset_store.cpp
        ${rt}/atomic_file.cpp)
    target_include_directories(nebula_mods PRIVATE "${nebula_root}/runtime/include" "${nebula_root}/native/include")
    target_link_libraries(nebula_mods PRIVATE nebula_archive log dl)
    target_link_options(nebula_mods PRIVATE "-Wl,--gc-sections")
endif()

# One header, one meaning in the whole program (tools/check_gpu_shared.py), over this build's own targets and at each build
# of the program: the Windows tree's test of that name (galaxy_gpu_shared_check) never sees this list. Linux only: Android's
# game is a library and the check asks for programs (its targets are these), Apple's build adds targets after this file.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(Python3 COMPONENTS Interpreter)
    include("${nebula_root}/cmake/gpu_shared_check.cmake" OPTIONAL RESULT_VARIABLE nebula_gpu_shared)
    if(Python3_Interpreter_FOUND AND nebula_gpu_shared)
        nebula_gpu_shared_targets("${CMAKE_BINARY_DIR}/gpu_shared_targets.tsv")
        add_custom_target(nebula_gpu_shared_check
            COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${nebula_root}/tools/check_gpu_shared.py"
                    --targets "${CMAKE_BINARY_DIR}/gpu_shared_targets.tsv" --root "${nebula_root}"
            VERBATIM)
        add_dependencies(main nebula_gpu_shared_check)
    else()
        message(STATUS "The headers' compile switches are not checked: no Python, or no cmake/gpu_shared_check.cmake")
    endif()
endif()

# Release builds optimise the host's own code across source files, as the Windows host does (CMakeLists.txt
# NEBULA_HOST_IPO): ThinLTO, so the render thread's small calls from file to file are inlined. Clang only: it fuses a
# multiply and an add only within one expression as written (-ffp-contract=on), so inlining across files changes no
# result; a compiler that fuses across statements could. CMake links a test library first and leaves the build plain
# where the toolchain cannot.
option(NEBULA_HOST_IPO "Optimize the host's code across source files in Release builds" ON)
if(NEBULA_HOST_IPO AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    include(CheckIPOSupported)
    check_ipo_supported(RESULT nebula_host_ipo_supported OUTPUT nebula_host_ipo_error LANGUAGES C CXX)
    if(nebula_host_ipo_supported)
        set_property(TARGET galaxy_render_vk main PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
    else()
        message(STATUS "Host IPO unavailable: ${nebula_host_ipo_error}")
    endif()
endif()
