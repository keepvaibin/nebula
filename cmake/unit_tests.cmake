# The unit tests every desktop system builds and runs: Windows in the root CMakeLists.txt (which adds its own tests of
# Windows code and of the renderers after these), Linux and the Mac in the tests' own project (tests/unit). The small
# libraries they link are cmake/runtime_libs.cmake's; the archive libraries and BoringSSL come from the including build.
#
# galaxy_test(name SOURCES ... [LIBS ...] [ARGS ...]): an executable from SOURCES linked with LIBS, registered with
# ctest (run with ARGS). The tests compile warning-free with every warning the compiler gives an error. Each has a data
# folder of its own (galaxy_test_own_folder): none can write over the settings and saves of whoever runs it.
include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/runtime_libs.cmake")

enable_testing()
# test_own_folder.cpp compiled once, its object linked into every test: in a static library a test that names nothing of it
# would go without its initialiser.
add_library(galaxy_test_own_folder OBJECT "${galaxy_root}/runtime/src/test_own_folder.cpp")
target_include_directories(galaxy_test_own_folder PRIVATE "${galaxy_root}/runtime/include")
target_compile_features(galaxy_test_own_folder PRIVATE cxx_std_20)
target_link_libraries(galaxy_test_own_folder PRIVATE galaxy_runtime_abi)
if(MSVC)
    target_compile_options(galaxy_test_own_folder PRIVATE /W4 ${NEBULA_WARNINGS_AS_ERRORS} /permissive- /EHsc)
endif()
function(galaxy_test name)
    cmake_parse_arguments(arg "" "" "SOURCES;LIBS;ARGS" ${ARGN})
    add_executable(${name} $<TARGET_OBJECTS:galaxy_test_own_folder> ${arg_SOURCES})
    target_include_directories(${name} PRIVATE "${galaxy_root}/runtime/include")
    target_compile_features(${name} PRIVATE cxx_std_20)
    target_link_libraries(${name} PRIVATE galaxy_runtime_abi ${arg_LIBS})
    if(MSVC)
        target_compile_options(${name} PRIVATE /W4 ${NEBULA_WARNINGS_AS_ERRORS} /permissive- /EHsc)
    endif()
    if(NOT WIN32)
        find_package(Threads REQUIRED)
        target_link_libraries(${name} PRIVATE Threads::Threads)
    endif()
    add_test(NAME ${name} COMMAND ${name} ${arg_ARGS} ${${name}_ARGS})
endfunction()

# The settings' walk from rows to files waits for the disk after every change: five minutes in one process on GitHub's
# runners. Its two walks are parts of their own, which tools/ci_unit_parts.py runs side by side; the test of the program's
# own name (CMakeLists.txt) runs the rest, and the last one refuses a list of parts that is not the whole.
if(TARGET galaxy_render)
    set(galaxy_settings_transaction_tests_ARGS rest)
    set(settings_parts rest)
    foreach(walk values pairs)
        foreach(part RANGE 1 4)
            add_test(NAME galaxy_settings_transaction_${walk}_${part}_tests COMMAND galaxy_settings_transaction_tests ${walk} ${part} 4)
            list(APPEND settings_parts ${walk} ${part} 4)
        endforeach()
    endforeach()
    add_test(NAME galaxy_settings_transaction_parts_tests COMMAND galaxy_settings_transaction_tests parts ${settings_parts})
endif()

set(rt "${galaxy_rt}")
set(render_src "${galaxy_rt}/render")

# The unit tests' wait for another thread (galaxy/test_wait.h): the event itself, a deadline that only reports (N-1073).
galaxy_test(galaxy_test_wait_tests SOURCES ${rt}/test_wait_tests.cpp)
galaxy_test(galaxy_test_own_folder_tests SOURCES ${rt}/test_own_folder_tests.cpp)
if(NOT WIN32 AND NOT ANDROID)
    # The fatal signal's report (platform/sdl/crash_log.cpp): signal-safe, and written for a stack overflow (P-017, P-280).
    galaxy_test(galaxy_crash_log_tests SOURCES "${galaxy_root}/platform/sdl/crash_log_tests.cpp"
        "${galaxy_root}/platform/sdl/crash_log.cpp")
endif()
# The SDL host's waits (galaxy/host_wait.h, P-281): the event pump's block a wake ends, the display clock's sleep. A
# scene's load that waits for its pipelines (galaxy/load_wait.h).
galaxy_test(galaxy_host_wait_tests SOURCES ${rt}/host_wait_tests.cpp)
# The game's own frame rates by the step rate (galaxy/game_step.h own_frame_rate; Android's vote and display mode).
galaxy_test(galaxy_game_step_tests SOURCES ${rt}/game_step_tests.cpp)
# The process's output: every line whole, whichever threads write.
galaxy_test(galaxy_frame_due_tests SOURCES ${rt}/frame_due_tests.cpp)
galaxy_test(galaxy_start_watch_tests SOURCES ${rt}/start_watch_tests.cpp)
# The waits the watchdog names (galaxy/thread_wait.h, report 152).
galaxy_test(galaxy_thread_wait_tests SOURCES ${rt}/thread_wait_tests.cpp)
# Where the game thread is, for the same line (galaxy/thread_stack.h).
galaxy_test(galaxy_thread_stack_tests SOURCES ${rt}/thread_stack_tests.cpp)
# A first start's own choice told once (P-364).
galaxy_test(galaxy_first_start_note_tests SOURCES ${rt}/first_start_note_tests.cpp)
galaxy_test(galaxy_whole_lines_tests SOURCES ${rt}/whole_lines_tests.cpp ${rt}/whole_lines.cpp)
# Its writer's thread: no caller waits on a stuck output; order kept; flush bounded.
galaxy_test(galaxy_line_writer_tests SOURCES ${rt}/line_writer_tests.cpp)
# The pacing measures (file 00 4.3) on synthetic runs, and the recorder that feeds them.
galaxy_test(galaxy_pacing_tests SOURCES ${rt}/pacing_tests.cpp ${rt}/pacing.cpp ${rt}/pacing_recorder.cpp)
# The process's worker threads (worker_pool.h, P-040): every item of every pass once, none past its count, passes after
# the threads slept, callers past the slots, the urgent lane on the pool a four-processor hold makes (N-3014).
galaxy_test(galaxy_worker_pool_tests SOURCES ${rt}/worker_pool_tests.cpp)
target_include_directories(galaxy_pacing_tests PRIVATE "${galaxy_root}/native/include")  # the frame list (list_still.h)
# The frame threads' CPU time by thread (the pacing line's old figure; Windows reads no thread's CPU time there), and the
# hint session over a stand-in for Android's calls (perf_hint.h HintSession), on every platform.
galaxy_test(galaxy_perf_hint_tests SOURCES ${rt}/perf_hint_tests.cpp ${rt}/perf_hint.cpp)
# The frame threads' processor time spent working, between their marks (perf_hint_work_cpu: the cost the speed measure judges),
# on every platform.
galaxy_test(galaxy_work_cpu_tests SOURCES ${rt}/work_cpu_tests.cpp ${rt}/perf_hint.cpp)
# The frame timeline (--diagnostics timeline): its clock, threads and file on every platform.
galaxy_test(galaxy_frame_timeline_tests SOURCES ${rt}/frame_timeline_tests.cpp)
# One game per settings folder, and what a second start hands to the running one (one_game.h): real processes by fork, so
# Linux and the Mac (one_game_posix.cpp is both's; until 12-18 the Mac ran no test of it). Windows has its own in the host.
if(NOT WIN32 AND NOT ANDROID)
    galaxy_test(galaxy_one_game_tests SOURCES ${rt}/one_game_tests.cpp ${rt}/one_game_posix.cpp LIBS galaxy_atomic_file)
endif()
# A frame thread's work as wall time between its marks (P-069), on every platform.
galaxy_test(galaxy_busy_window_tests SOURCES ${rt}/busy_window_tests.cpp)

# Files and saves.
galaxy_test(galaxy_atomic_file_tests SOURCES ${rt}/atomic_file_tests.cpp LIBS galaxy_atomic_file)
galaxy_test(galaxy_save_files_tests SOURCES ${rt}/save_files_tests.cpp LIBS galaxy_save_files)
# The bounded call of a process's last work (galaxy/bounded_call.h, header only).
galaxy_test(galaxy_bounded_call_tests SOURCES ${rt}/bounded_call_tests.cpp)
galaxy_test(galaxy_save_format_tests SOURCES ${rt}/save_format_tests.cpp)
target_include_directories(galaxy_save_format_tests PRIVATE "${galaxy_root}/native/petari/include")
# The player's flat copy behind a wall (Game/Render/SilhouetteNear.hpp, header only): his soles stand before the floor.
galaxy_test(galaxy_silhouette_near_tests SOURCES ${rt}/silhouette_near_tests.cpp)
target_include_directories(galaxy_silhouette_near_tests PRIVATE "${galaxy_root}/native/petari/include")
galaxy_test(galaxy_launch_args_tests SOURCES ${rt}/launch_args_tests.cpp)
# The host's reading of the game's message text (native/host/message_text.h, header only): a tag skipped by its length,
# never past the text's end (P-275).
galaxy_test(galaxy_message_text_tests SOURCES "${galaxy_root}/native/host/message_text_tests.cpp")
target_include_directories(galaxy_message_text_tests PRIVATE "${galaxy_root}/native/host")
# The guard's word scan (native/host/luma_guard_words.h) on stacks laid out as luma_guard_call lays them out (M-027).
galaxy_test(galaxy_luma_guard_words_tests SOURCES "${galaxy_root}/native/host/luma_guard_words_tests.cpp")
target_include_directories(galaxy_luma_guard_words_tests PRIVATE "${galaxy_root}/native/host" "${galaxy_root}/native/include")
# The guard's need walk (native/include/luma_guard_walk.h), its growing table of mods' code (luma_guard_spans.h), its
# reading of a mod's unwind tables (luma_guard_unwind.h) and the kernel's sets of needed mods (LumaNeeds.hpp), M-001.
galaxy_test(galaxy_luma_guard_walk_tests SOURCES "${galaxy_root}/native/host/luma_guard_walk_tests.cpp")
target_include_directories(galaxy_luma_guard_walk_tests PRIVATE "${galaxy_root}/native/host" "${galaxy_root}/native/include"
                                                               "${galaxy_root}/native/petari/include")
galaxy_test(galaxy_save_transfer_tests SOURCES ${rt}/save_transfer_tests.cpp LIBS galaxy_save_transfer galaxy_mii_formats)
galaxy_test(galaxy_asset_store_tests SOURCES ${rt}/asset_store_tests.cpp ${rt}/luma_game_store.cpp LIBS galaxy_asset_store)
target_include_directories(galaxy_asset_store_tests PRIVATE "${galaxy_root}/crates/nebula-import/include")
# The host's reads that do not wait (asset_read_async, G6.5): many in flight, in order on one file, a missing file, a full
# queue refused; the status's release and acquire under the thread sanitizer where the Linux set runs it.
galaxy_test(galaxy_async_read_tests SOURCES ${rt}/async_read_tests.cpp LIBS galaxy_asset_store)
# D-07: an older install's store and saves under the current layout.
galaxy_test(galaxy_install_migration_tests SOURCES ${rt}/install_migration_tests.cpp LIBS galaxy_save_files galaxy_asset_store)
# The game's calendar (native/petari), compiled against a host the test provides.
galaxy_test(galaxy_native_calendar_tests SOURCES ${rt}/native_calendar_tests.cpp
    "${galaxy_root}/native/petari/src/Game/System/NebulaCalendar.cpp")
target_include_directories(galaxy_native_calendar_tests PRIVATE "${galaxy_root}/native/include"
    "${galaxy_root}/native/petari/include")
galaxy_test(galaxy_mii_import_tests SOURCES ${rt}/mii_import_tests.cpp ${rt}/mii_import.cpp
    LIBS galaxy_atomic_file galaxy_mii_formats)
galaxy_test(galaxy_crash_report_tests SOURCES ${rt}/crash_report_tests.cpp ${rt}/crash_report.cpp)

# Settings, achievements, statistics and input.
galaxy_test(galaxy_runtime_settings_tests SOURCES ${rt}/runtime_settings_tests.cpp LIBS galaxy_runtime_settings)
# A mod's session save (save.session): where the game's save requests go.
galaxy_test(galaxy_launch_payload_tests SOURCES ${rt}/launch_payload_tests.cpp)
# One-click install links: the addresses taken, and every other refused (galaxy/mod_link.h); their download over a stand-in server.
galaxy_test(galaxy_mod_link_tests SOURCES ${rt}/mod_link_tests.cpp)
galaxy_test(galaxy_mod_fetch_tests SOURCES ${rt}/mod_fetch_tests.cpp ${rt}/mod_fetch.cpp ${rt}/game_module.cpp ${rt}/mod_xml.cpp ${rt}/mods.cpp
    ${rt}/mod_consent.cpp ${rt}/luma.cpp ${rt}/mod_import.cpp ${rt}/texture_categories.cpp ${rt}/dolphin_pack.cpp ${rt}/asset_store.cpp
    LIBS galaxy_atomic_file nebula_archive)
galaxy_test(galaxy_session_saves_tests SOURCES ${rt}/session_saves_tests.cpp)
target_include_directories(galaxy_session_saves_tests PRIVATE "${galaxy_root}/native/include")
galaxy_test(galaxy_achievements_tests SOURCES ${rt}/achievements_tests.cpp LIBS galaxy_runtime_settings)
galaxy_test(galaxy_retro_achievements_tests SOURCES ${rt}/retro_achievements_tests.cpp LIBS galaxy_retro galaxy_atomic_file)
galaxy_test(galaxy_achievement_hook_tests SOURCES ${rt}/achievement_hook_tests.cpp LIBS galaxy_runtime_settings)
galaxy_test(galaxy_recomp_achievements_tests SOURCES ${rt}/recomp_achievements_tests.cpp LIBS galaxy_runtime_settings)
galaxy_test(galaxy_live_pause_tests SOURCES ${rt}/live_pause_tests.cpp LIBS galaxy_runtime_settings)
galaxy_test(galaxy_stats_tests SOURCES ${rt}/stats_tests.cpp LIBS galaxy_runtime_settings)
galaxy_test(galaxy_controls_tests SOURCES ${rt}/controls_tests.cpp LIBS galaxy_runtime_settings galaxy_native_input)
galaxy_test(galaxy_mod_actions_tests SOURCES ${rt}/input/mod_actions_tests.cpp LIBS galaxy_runtime_settings)
galaxy_test(galaxy_rich_text_tests SOURCES ${rt}/ui/rich_text_tests.cpp LIBS galaxy_runtime_settings)
# Mods' programs loaded at the start and while the game runs (Dev Mode's shader reload), read from another thread.
galaxy_test(galaxy_mod_shaders_tests SOURCES ${render_src}/mod_shaders.cpp ${render_src}/mod_shaders_tests.cpp)
galaxy_test(galaxy_mod_shader_build_tests SOURCES ${render_src}/mod_shaders.cpp ${render_src}/mod_shader_build.cpp
    ${render_src}/mod_shader_build_tests.cpp ${rt}/atomic_file.cpp)
galaxy_test(galaxy_keyboard_layout_tests SOURCES ${rt}/input/keyboard_layout_tests.cpp LIBS galaxy_runtime_settings)
galaxy_test(galaxy_keyboard_state_tests SOURCES ${rt}/input/keyboard_state_tests.cpp)
# A key event of a host whose keys are physical places (SDL) against the default layout: W A S D, Space and Control.
galaxy_test(galaxy_key_event_tests SOURCES ${rt}/input/key_event_tests.cpp LIBS galaxy_runtime_settings)
galaxy_test(galaxy_raw_mouse_tests SOURCES ${rt}/input/raw_mouse_tests.cpp)
galaxy_test(galaxy_mouse_look_hold_tests SOURCES ${rt}/input/mouse_look_hold_tests.cpp)
galaxy_test(galaxy_rumble_route_tests SOURCES ${rt}/input/rumble_route_tests.cpp ${rt}/input/rumble_route.cpp)
# A sound output the system refuses or takes away: the clock pulls meanwhile and it is tried again (kept_output.h).
galaxy_test(galaxy_kept_output_tests SOURCES ${rt}/kept_output_tests.cpp)
# The attached controllers read again at once when one comes or goes, else once a second (device_presence.h).
galaxy_test(galaxy_device_presence_tests SOURCES ${rt}/input/device_presence_tests.cpp)
# A stick's inner and outer dead zones and response curve, and the trigger threshold's range (stick_shape.h).
galaxy_test(galaxy_stick_shape_tests SOURCES ${rt}/input/stick_shape_tests.cpp LIBS galaxy_native_input)
# Each player's light: the player colours in co-star mode, the neutral otherwise (haptics_bus.h).
galaxy_test(galaxy_haptics_bus_tests SOURCES ${rt}/input/haptics_bus_tests.cpp)
galaxy_test(galaxy_wiimote_motion_tests SOURCES ${rt}/input/wiimote_motion_tests.cpp ${rt}/input/wiimote_motion.cpp)
galaxy_test(galaxy_wiimote_motion_pointer_tests SOURCES ${rt}/input/wiimote_motion_pointer_tests.cpp
    LIBS galaxy_native_input)
galaxy_test(galaxy_mouse_projection_tests SOURCES ${rt}/input/mouse_projection_tests.cpp LIBS galaxy_native_input)
galaxy_test(galaxy_pad_controller_tests SOURCES ${rt}/pad_controller_tests.cpp
    LIBS galaxy_runtime_settings galaxy_native_input)
galaxy_test(galaxy_native_input_tests SOURCES ${rt}/native_input_tests.cpp LIBS galaxy_native_input)
galaxy_test(galaxy_wiimote_speaker_tests SOURCES ${rt}/wiimote_speaker_tests.cpp LIBS galaxy_native_input)
galaxy_test(galaxy_wiimote_setup_tests SOURCES ${rt}/wiimote_setup_tests.cpp LIBS galaxy_native_input)
galaxy_test(galaxy_wiimote_hid_tests SOURCES ${rt}/wiimote_hid_tests.cpp LIBS galaxy_native_input)
galaxy_test(galaxy_switch_controller_tests SOURCES ${rt}/switch_controller_tests.cpp LIBS galaxy_native_input)
# What waits to be written to a HID controller: refused, replaced, lost and sent again (hid_output_queue.h, GH/101).
galaxy_test(galaxy_hid_output_queue_tests SOURCES ${rt}/hid_output_queue_tests.cpp LIBS galaxy_native_input)
# A controller that sends 1000 reports a second: none of its presses lost, and on Windows the worker that reads it leaves the sound
# device alone (the real worker, over a pipe, beside the real output, silent).
if(WIN32)
    galaxy_test(galaxy_controller_hid_tests SOURCES ${rt}/controller_hid_tests.cpp ${rt}/controller_hid.cpp ${rt}/switch2_ble_win.cpp
        ${rt}/input/rumble_route.cpp ${rt}/audio_device_wasapi.cpp
        LIBS galaxy_runtime_settings galaxy_native_input galaxy_audio_mixer cfgmgr32 hid ole32 setupapi windowsapp winusb Xinput9_1_0)
    # It measures the reader's thread and the sound's in milliseconds, so it has the machine to itself: beside 15 other tests it once
    # failed on a full PC (12-28).
    set_tests_properties(galaxy_controller_hid_tests PROPERTIES RUN_SERIAL TRUE)
else()
    galaxy_test(galaxy_controller_hid_tests SOURCES ${rt}/controller_hid_tests.cpp LIBS galaxy_native_input)
endif()
galaxy_test(galaxy_co_star_tests SOURCES ${rt}/input/co_star_tests.cpp ${rt}/input/co_star.cpp
    LIBS galaxy_runtime_settings galaxy_native_input)
galaxy_test(galaxy_host_pointer_events_tests SOURCES ${rt}/host_pointer_events_tests.cpp
    LIBS galaxy_host_pointer_events)

# Sound, movies and timing.
galaxy_test(galaxy_audio_mixer_tests SOURCES ${rt}/audio_mixer_tests.cpp LIBS galaxy_audio_mixer)
galaxy_test(galaxy_speaker_law_tests SOURCES ${rt}/speaker_law_tests.cpp LIBS galaxy_audio_mixer)
# GH/84: the sound made ahead of a device that may ask for 64 frames at a time (ahead_output.h): stalls, bursts, drift.
galaxy_test(galaxy_ahead_output_tests SOURCES ${rt}/ahead_output_tests.cpp)
# The game's output ends while its device still asks for sound: every call reaches the device it runs on (native_audio.cpp).
galaxy_test(galaxy_native_audio_tests SOURCES ${rt}/native_audio_tests.cpp ${rt}/native_audio.cpp LIBS galaxy_audio_mixer)
# AD2/AU7: the output's true-peak limiter (audio_limiter.h): under -1 dBTP, never clipped.
galaxy_test(galaxy_audio_limiter_tests SOURCES ${rt}/audio_limiter_tests.cpp)
if(WIN32)
    # AU1: a stuck driver's open of the sound endpoint is bounded; the clock pulls meanwhile (audio_device_wasapi.cpp).
    galaxy_test(galaxy_audio_device_tests SOURCES ${rt}/audio_device_tests.cpp ${rt}/audio_device_wasapi.cpp
        LIBS galaxy_audio_mixer ole32)
endif()
galaxy_test(galaxy_movie_video_tests SOURCES ${rt}/movie_video_tests.cpp ${rt}/movie_video.cpp)
galaxy_test(galaxy_power_policy_tests SOURCES ${rt}/power_policy_tests.cpp)
galaxy_test(galaxy_frame_phase_tests SOURCES ${rt}/frame_phase_tests.cpp ${rt}/frame_phase.cpp)
# What the game tells the ray tracer (native/petari/include/Game/Util/RtSignals.h): the game side's record rules (RtRecord.hpp, the
# code the game module runs) and the bridge that finds the module's export and reads it whole, against a stand-in module.
galaxy_test(galaxy_rt_game_bridge_tests SOURCES ${rt}/rt_game_bridge_tests.cpp ${rt}/rt_game_bridge.cpp LIBS ${CMAKE_DL_LIBS})
galaxy_test(galaxy_precise_wait_tests SOURCES ${rt}/precise_wait_tests.cpp)

# Mods.
galaxy_test(galaxy_luma_tests SOURCES ${rt}/luma_tests.cpp ${rt}/luma.cpp)
galaxy_test(galaxy_dev_session_tests SOURCES ${rt}/dev_session_tests.cpp ${rt}/dev_session.cpp ${rt}/luma.cpp LIBS galaxy_atomic_file)
galaxy_test(galaxy_luma_net_reach_tests SOURCES ${rt}/luma_net_reach_tests.cpp ${rt}/luma_net_reach.cpp)
# A swap chain's size where the surface sets none (Wayland): follows the window (galaxy/render/vk/swapchain_extent.h).
galaxy_test(galaxy_vk_swapchain_extent_tests SOURCES ${rt}/render/vk/swapchain_extent_tests.cpp)
# The known-crashing implicit Vulkan layers turned off in this process alone (galaxy/render/vk/vk_layers.h).
galaxy_test(galaxy_vk_layers_tests SOURCES ${rt}/render/vk/vk_layers_tests.cpp ${rt}/render/vk/vk_layers.cpp ${rt}/strict_json.cpp)
# The devices the system took away: an unplugged camera SDL still lists while open ends with LUMA_E_IO (galaxy/capture_removals.h).
galaxy_test(galaxy_capture_removals_tests SOURCES ${rt}/capture_removals_tests.cpp)
# Where crash dumps and reports go: the data folder for a player's program, the Linux SDL host's too (galaxy/crash_folder.h).
galaxy_test(galaxy_crash_folder_tests SOURCES ${rt}/crash_folder_tests.cpp LIBS galaxy_atomic_file)
# The camera's hand-over from a closed opener to the next (galaxy/capture_handover.h, M-012 on Linux).
galaxy_test(galaxy_capture_handover_tests SOURCES ${rt}/capture_handover_tests.cpp)
# The refresh period the pacing recorder judges a timed swap chain's presents by: the window system's rate where present timing
# gives none (galaxy/render/vk/present_refresh.h, P-363 on NVIDIA's Linux driver).
galaxy_test(galaxy_vk_present_refresh_tests SOURCES ${rt}/render/vk/present_refresh_tests.cpp)
# The pictures in flight on a FIFO swap chain held by present wait: more, up to three, while a wait costs a refresh.
galaxy_test(galaxy_present_in_flight_tests SOURCES ${rt}/render/present_in_flight_tests.cpp)
# The rate the pictures are paced to, from the display mode's and its timed vblanks, and the clock that times them: 75 Hz of
# vblanks on a 165 Hz monitor are never the monitor's (galaxy/render/display_rate.h, header only).
galaxy_test(galaxy_display_rate_tests SOURCES ${render_src}/display_rate_tests.cpp)
# Whole launches on simulated monitors, fixed and variable, by every renderer's rules: they end at the monitor's rate or the
# player's limit whatever the start ran at (the guard against a pacing loop that feeds on the game's own output).
galaxy_test(galaxy_present_pacing_tests SOURCES ${render_src}/present_pacing_tests.cpp ${render_src}/frame_schedule.cpp
            ${render_src}/present_slots.cpp ${rt}/frame_phase.cpp)
# The desktop SDL host's displays and the window's choice and placement (galaxy/render/desktop_display.h).
galaxy_test(galaxy_desktop_display_tests SOURCES ${render_src}/desktop_display_tests.cpp)
# Mod support in a build, and the settings pages it takes away (galaxy/mod_support.h).
galaxy_test(galaxy_mod_support_tests SOURCES ${rt}/mod_support_tests.cpp)
galaxy_test(galaxy_mods_tests SOURCES ${rt}/mods_tests.cpp ${rt}/game_module.cpp ${rt}/mod_xml.cpp ${rt}/mods.cpp ${rt}/mod_consent.cpp ${rt}/luma.cpp
    ${rt}/mod_import.cpp ${rt}/texture_categories.cpp ${rt}/dolphin_pack.cpp ${rt}/asset_store.cpp LIBS galaxy_atomic_file nebula_archive
    ARGS "${galaxy_root}/tests/hostile")
# The consent store (docs/modding/concepts/permissions.md): answers, digests and their round trip through the mod settings.
galaxy_test(galaxy_mod_consent_tests SOURCES ${rt}/mod_consent_tests.cpp ${rt}/mod_consent.cpp ${rt}/mods.cpp ${rt}/mod_xml.cpp
    ${rt}/luma.cpp ${rt}/mod_import.cpp ${rt}/texture_categories.cpp ${rt}/dolphin_pack.cpp ${rt}/asset_store.cpp
    LIBS galaxy_atomic_file nebula_archive)
# Paths no code page holds, a Windows account or mod file in Japanese, Korean or with an emoji, read as UTF-8 (INST-02).
galaxy_test(galaxy_unicode_paths_tests SOURCES ${rt}/unicode_paths_tests.cpp ${rt}/mod_consent.cpp ${rt}/mods.cpp ${rt}/mod_xml.cpp
    ${rt}/luma.cpp ${rt}/mod_import.cpp ${rt}/texture_categories.cpp ${rt}/dolphin_pack.cpp ${rt}/asset_store.cpp
    LIBS galaxy_atomic_file nebula_archive)
# Console mods the tests read as files (runtime/tests).
target_compile_definitions(galaxy_mods_tests PRIVATE MODS_FIXTURES_DIR="${galaxy_root}/runtime/tests")
# svc.xr's host side against the tests' stand-in OpenXR runtime (render/xr/xr_bridge_tests.cpp).
if(WIN32 AND TARGET nebula_vulkan_headers)
    add_library(galaxy_xr_test_runtime MODULE "${galaxy_root}/tools/test_driver/extension/xr_fake_runtime.cpp")
    target_compile_features(galaxy_xr_test_runtime PRIVATE cxx_std_20)
    target_include_directories(galaxy_xr_test_runtime SYSTEM PRIVATE "${galaxy_root}/third_party/openxr/include")
    target_link_libraries(galaxy_xr_test_runtime PRIVATE nebula_vulkan_headers dxgi)
    galaxy_test(galaxy_xr_bridge_tests SOURCES ${render_src}/xr/xr_bridge_tests.cpp ${render_src}/xr/xr_bridge.cpp
        ${rt}/strict_json.cpp LIBS nebula_vulkan_headers d3d11 d3d12 dxgi advapi32)
    target_include_directories(galaxy_xr_bridge_tests SYSTEM PRIVATE "${galaxy_root}/third_party/openxr/include")
    target_include_directories(galaxy_xr_bridge_tests PRIVATE "${galaxy_root}/native/include")
    target_compile_definitions(galaxy_xr_bridge_tests PRIVATE "XR_TEST_RUNTIME_DLL=L\"$<TARGET_FILE:galaxy_xr_test_runtime>\"")
    add_dependencies(galaxy_xr_bridge_tests galaxy_xr_test_runtime)
endif()
# svc.display's host side without a window or a device.
galaxy_test(galaxy_display_outputs_tests SOURCES ${render_src}/display_outputs_tests.cpp ${render_src}/display_outputs.cpp)
target_include_directories(galaxy_display_outputs_tests PRIVATE "${galaxy_root}/native/include")
if(WIN32)
    galaxy_test(galaxy_display_windows_tests SOURCES ${render_src}/display_windows_tests.cpp LIBS user32)
    target_include_directories(galaxy_display_windows_tests PRIVATE "${galaxy_root}/native/include")
endif()
galaxy_test(galaxy_display_budget_tests SOURCES ${render_src}/display_budget_tests.cpp)
# What the Metal pictures and Apple's windows work out without a screen.
galaxy_test(galaxy_display_apple_shape_tests SOURCES ${render_src}/display_apple_shape_tests.cpp)
target_include_directories(galaxy_display_apple_shape_tests PRIVATE "${galaxy_root}/native/include")
# draw.post's registry (mod_post.cpp) without a device.
galaxy_test(galaxy_mod_post_tests SOURCES ${render_src}/mod_post_tests.cpp ${render_src}/mod_post.cpp)

# Menus, the benchmark and reports.
# The menu's import and export writers waited for at the game's end (header-only; INST-05).
galaxy_test(galaxy_background_writers_tests SOURCES ${rt}/ui/background_writers_tests.cpp)
galaxy_test(galaxy_home_menu_model_tests SOURCES ${rt}/home_menu_model_tests.cpp)
galaxy_test(galaxy_launcher_model_tests SOURCES ${rt}/ui/launcher_model_tests.cpp)
galaxy_test(galaxy_settings_lock_tests SOURCES ${rt}/ui/settings_lock_tests.cpp)
galaxy_test(galaxy_card_grid_tests SOURCES ${rt}/ui/card_grid_tests.cpp)
galaxy_test(galaxy_settings_diff_tests SOURCES ${rt}/ui/settings_diff_tests.cpp)
galaxy_test(galaxy_resolution_fit_tests SOURCES ${render_src}/resolution_fit_tests.cpp)
galaxy_test(galaxy_benchmark_recommend_tests SOURCES ${rt}/benchmark_recommend_tests.cpp ${rt}/benchmark_recommend.cpp
    ${rt}/strict_json.cpp)
galaxy_test(galaxy_benchmark_stats_tests SOURCES ${rt}/benchmark_stats_tests.cpp ${rt}/benchmark_stats.cpp ${rt}/strict_json.cpp)
# The run panel's line and bars, and two results side by side.
galaxy_test(galaxy_benchmark_live_tests SOURCES ${rt}/benchmark_live_tests.cpp)
# Where the run panel's pieces go and where its graph lands (the game's NebulaRunPanel.hpp and NebulaRunGraph.hpp).
galaxy_test(galaxy_benchmark_panel_tests SOURCES ${rt}/ui/benchmark_panel_tests.cpp)
target_include_directories(galaxy_benchmark_panel_tests PRIVATE "${galaxy_root}/native/include" "${galaxy_root}/native/petari/include")
target_compile_definitions(galaxy_benchmark_panel_tests PRIVATE NEBULA_GAME_SCREEN="${galaxy_root}/native/petari")
galaxy_test(galaxy_benchmark_compare_tests SOURCES ${rt}/benchmark_compare_tests.cpp ${rt}/benchmark_compare.cpp
    ${rt}/benchmark_results.cpp ${rt}/benchmark_stats.cpp ${rt}/strict_json.cpp ${rt}/atomic_file.cpp)
target_compile_definitions(galaxy_benchmark_compare_tests PRIVATE
    NEBULA_BENCHMARK_FIXTURE="${galaxy_root}/tools/telemetry/testdata/benchmark.json"
    NEBULA_BENCHMARK_PLAYED_FIXTURE="${galaxy_root}/tools/telemetry/testdata/benchmark_played.json")
if(WIN32)
    target_link_libraries(galaxy_benchmark_compare_tests PRIVATE shell32)
endif()
# The benchmark's measures (benchmark.h, render/gpu_pass_times.h) and the faults planted for each of their checks.
galaxy_test(galaxy_benchmark_tests SOURCES ${rt}/benchmark_tests.cpp ${rt}/benchmark_stats.cpp ${rt}/strict_json.cpp
    ${render_src}/gpu_pass_times.cpp)
# Whether the device is online, as its system says, for the menu's Send to developer.
galaxy_test(galaxy_connectivity_tests SOURCES ${rt}/connectivity_tests.cpp ${rt}/connectivity.cpp)
if(APPLE)
    target_link_libraries(galaxy_connectivity_tests PRIVATE "-framework Network")
endif()
galaxy_test(galaxy_diag_report_tests SOURCES ${rt}/diag_report_tests.cpp ${rt}/diag_report.cpp ${rt}/diag_seal.cpp ${rt}/strict_json.cpp
    ${render_src}/gpu_pass_times.cpp LIBS galaxy_atomic_file nebula_archive nebula_bssl_crypto)
target_compile_definitions(galaxy_diag_report_tests PRIVATE
    NEBULA_BENCHMARK_FIXTURE="${galaxy_root}/tools/telemetry/testdata/benchmark.json"
    NEBULA_BENCHMARK_PLAYED_FIXTURE="${galaxy_root}/tools/telemetry/testdata/benchmark_played.json")
galaxy_test(galaxy_settings_model_tests SOURCES ${rt}/ui/settings_model_tests.cpp ${rt}/ui/settings_model.cpp)
galaxy_test(galaxy_settings_save_model_tests SOURCES ${rt}/ui/settings_save_model_tests.cpp ${rt}/ui/settings_save_model.cpp)
galaxy_test(galaxy_settings_access_page_tests SOURCES ${rt}/ui/settings_access_page_tests.cpp
    ${rt}/ui/settings_access_page.cpp ${rt}/ui/settings_model.cpp)
# The display's safe area inside the picture, and a controller's battery from its reports (both header-only).
galaxy_test(galaxy_safe_area_tests SOURCES ${rt}/ui/safe_area_tests.cpp)
galaxy_test(galaxy_pad_battery_tests SOURCES ${rt}/pad_battery_tests.cpp)
# The accessibility settings' colour filter and spin button (both header-only), and the filter's numbers in the shader.
galaxy_test(galaxy_colour_assist_tests SOURCES ${rt}/render/colour_assist_tests.cpp
    ARGS ${galaxy_root}/runtime/src/render/post_process.hlsl)
galaxy_test(galaxy_spin_hold_tests SOURCES ${rt}/input/spin_hold_tests.cpp)
galaxy_test(galaxy_settings_general_page_tests SOURCES ${rt}/ui/settings_general_page_tests.cpp
    ${rt}/ui/settings_general_page.cpp ${rt}/ui/settings_retro_page.cpp
    ${rt}/ui/settings_model.cpp)
galaxy_test(galaxy_settings_display_page_tests SOURCES ${rt}/ui/settings_display_page_tests.cpp
    ${rt}/ui/settings_display_page.cpp ${rt}/ui/settings_model.cpp)
galaxy_test(galaxy_settings_advanced_page_tests SOURCES ${rt}/ui/settings_advanced_page_tests.cpp
    ${rt}/ui/settings_advanced_page.cpp ${rt}/ui/settings_model.cpp ${render_src}/galaxy_select.cpp)
galaxy_test(galaxy_settings_system_page_tests SOURCES ${rt}/ui/settings_system_page_tests.cpp
    ${rt}/ui/settings_system_page.cpp ${rt}/ui/settings_model.cpp ${render_src}/renderer_choice.cpp)
galaxy_test(galaxy_renderer_choice_tests SOURCES ${render_src}/renderer_choice_tests.cpp ${render_src}/renderer_choice.cpp)
galaxy_test(galaxy_apple_gpu_features_tests SOURCES ${render_src}/apple_gpu_features_tests.cpp)
galaxy_test(galaxy_settings_benchmark_page_tests SOURCES ${rt}/ui/settings_benchmark_page_tests.cpp
    ${rt}/ui/settings_benchmark_page.cpp ${rt}/benchmark_compare.cpp ${rt}/benchmark_results.cpp ${rt}/benchmark_stats.cpp
    ${rt}/strict_json.cpp ${rt}/atomic_file.cpp)
if(WIN32)
    # The crash watcher (native/host/crash_watch.cpp): the test program is its own watcher process.
    galaxy_test(galaxy_crash_watch_tests SOURCES "${galaxy_root}/native/host/crash_watch.cpp"
        "${galaxy_root}/native/host/crash_watch_tests.cpp")
    target_link_libraries(galaxy_settings_benchmark_page_tests PRIVATE shell32)
endif()
galaxy_test(galaxy_discord_presence_tests SOURCES ${rt}/discord_presence_tests.cpp ${rt}/discord_presence.cpp ${rt}/strict_json.cpp ${rt}/luma_presence.cpp)
target_include_directories(galaxy_discord_presence_tests PRIVATE "${galaxy_root}/native/include")

# The renderer's parts that need no device.
galaxy_test(galaxy_frame_interpolation_tests SOURCES ${render_src}/frame_interpolation_tests.cpp
    ${render_src}/frame_interpolation.cpp ${render_src}/affine.cpp)
galaxy_test(galaxy_present_slots_tests SOURCES ${render_src}/present_slots_tests.cpp ${render_src}/present_slots.cpp)
# Which display reports pace a swap chain, present timing's judged (G10.14c, galaxy/render/present_reports.h, header only).
galaxy_test(galaxy_present_reports_tests SOURCES ${render_src}/present_reports_tests.cpp)
# The platform overlay over the picture (G10.12, galaxy/render/touch_overlay.h, header only).
galaxy_test(galaxy_touch_overlay_tests SOURCES ${render_src}/touch_overlay_tests.cpp)
# When each picture between two game frames is shown, on simulated displays (I-016).
galaxy_test(galaxy_frame_schedule_tests SOURCES ${render_src}/frame_schedule_tests.cpp ${render_src}/frame_schedule.cpp
            ${render_src}/present_slots.cpp ${rt}/frame_phase.cpp)
# The fade's blue-noise tile in its shader is the header's (materials/fade_pattern.hlsl, read as text).
target_compile_definitions(galaxy_frame_schedule_tests PRIVATE
    GALAXY_RENDER_SOURCES="${galaxy_root}/runtime/src/render/"
    GALAXY_FADE_PATTERN_HLSL="${galaxy_root}/runtime/src/render/materials/fade_pattern.hlsl")
# HDR10 with frame generation on the three renderers (W4), read from their sources.
galaxy_test(galaxy_hdr_frame_generation_tests SOURCES ${render_src}/hdr_frame_generation_tests.cpp)
target_compile_definitions(galaxy_hdr_frame_generation_tests PRIVATE
    GALAXY_RENDERER_D3D12_CPP="${galaxy_root}/runtime/src/render/renderer_d3d12.cpp"
    GALAXY_RENDERER_VK_CPP="${galaxy_root}/runtime/src/render/vk/renderer_vk.cpp"
    GALAXY_RENDERER_VK_FRAME_CPP="${galaxy_root}/runtime/src/render/vk/renderer_vk_frame.cpp"
    GALAXY_RENDERER_MTL_MM="${galaxy_root}/runtime/src/render/mtl/renderer_mtl.mm"
    GALAXY_FSR_GENERATION_CORE_INL="${galaxy_root}/runtime/src/render/fsr_frame_generation_core.inl"
    GALAXY_FSR_GENERATION_VK_CPP="${galaxy_root}/runtime/src/render/vk/fsr_frame_generation_vk.cpp")
# AMD's frame generation across a cut, against AMD's headers and none of its libraries.
set(ffx_headers "")
if(TARGET nebula_fidelityfx)
    get_target_property(ffx_headers nebula_fidelityfx INTERFACE_SYSTEM_INCLUDE_DIRECTORIES)
endif()
if(ffx_headers)
    galaxy_test(galaxy_fsr_generation_tests SOURCES ${render_src}/fsr_generation_tests.cpp)
    target_include_directories(galaxy_fsr_generation_tests SYSTEM PRIVATE ${ffx_headers})
    target_compile_definitions(galaxy_fsr_generation_tests PRIVATE
        GALAXY_RENDERER_D3D12_CPP="${galaxy_root}/runtime/src/render/renderer_d3d12.cpp"
        GALAXY_RENDERER_VK_CPP="${galaxy_root}/runtime/src/render/vk/renderer_vk.cpp"
        GALAXY_RENDERER_VK_FRAME_CPP="${galaxy_root}/runtime/src/render/vk/renderer_vk_frame.cpp"
        GALAXY_FSR_GENERATION_VK_CPP="${galaxy_root}/runtime/src/render/vk/fsr_frame_generation_vk.cpp")
endif()
# The GPU's time by pass, one copy for the four renderers (P-022).
galaxy_test(galaxy_gpu_pass_times_tests SOURCES ${render_src}/gpu_pass_times_tests.cpp ${render_src}/gpu_pass_times.cpp)
# The temporal upscaler's hold on generated frames ends (header-only).
galaxy_test(galaxy_temporal_hold_tests SOURCES ${render_src}/temporal_hold_tests.cpp)
# The scene camera adapts by the frames in a run of fixed steps, by the clock otherwise (header-only; P-387).
galaxy_test(galaxy_scene_camera_clock_tests SOURCES ${render_src}/scene_camera_clock_tests.cpp)
# The renderers' video memory read: at most every 100 ms, at once when the budget moved (P-011).
galaxy_test(galaxy_video_memory_reading_tests SOURCES ${render_src}/video_memory_reading_tests.cpp)
# The game thread's place in the render queue (header-only).
galaxy_test(galaxy_render_queue_tests SOURCES ${render_src}/render_queue_tests.cpp)
# The vsync grid the Android and Apple display clocks run the game's frames on (header-only).
galaxy_test(galaxy_vsync_grid_tests SOURCES ${rt}/vsync_grid_tests.cpp)
# The draw walker's plans for a list (header-only).
galaxy_test(galaxy_walk_plan_tests SOURCES ${render_src}/core/walk_plan_tests.cpp)
target_include_directories(galaxy_walk_plan_tests PRIVATE "${galaxy_root}/runtime/src" "${galaxy_root}/native/include")
# Frame lists recorded from tours (--diagnostics frame-plans): their plans must not change unseen (P-044).
target_compile_definitions(galaxy_walk_plan_tests PRIVATE WALK_PLAN_FIXTURES="${galaxy_root}/runtime/src/render/core/testdata/frame-plans")
# A model's section table as the game and the host read it (nebula_model.h, header-only; FRAME-MODEL 2.8).
# Texture lists that live as long as their table (texture_lists.h, header-only; FRAME-MODEL 2.10).
galaxy_test(galaxy_texture_lists_tests SOURCES ${render_src}/core/texture_lists_tests.cpp)
target_include_directories(galaxy_texture_lists_tests PRIVATE "${galaxy_root}/runtime/src")
# The pictures without their dither in what the raster draws beside the traced picture (clean_pictures.h, header-only).
galaxy_test(galaxy_clean_pictures_tests SOURCES ${render_src}/core/clean_pictures_tests.cpp)
target_include_directories(galaxy_clean_pictures_tests PRIVATE "${galaxy_root}/runtime/src")
# What a renderer gives up while frames in flight read it, destroyed after its slot's fence (retire_ring.h, header-only).
galaxy_test(galaxy_retire_ring_tests SOURCES ${render_src}/core/retire_ring_tests.cpp)
target_include_directories(galaxy_retire_ring_tests PRIVATE "${galaxy_root}/runtime/src")
# Step 3's engine on the render thread: a form's block from CBLK and CROW with the instance's, the ambient pair's and the
# draw's values equals today's fill and edits; between two steps today's mix (material_block.h, FRAME-MODEL 2.11).
galaxy_test(galaxy_material_block_tests SOURCES ${render_src}/core/material_block_tests.cpp ${render_src}/frame_interpolation.cpp
    ${render_src}/affine.cpp)
target_include_directories(galaxy_material_block_tests PRIVATE "${galaxy_root}/runtime/src" "${galaxy_root}/native/include")
# The walker builds every sampler through take_made_levels and keys its caches by the look (draw_walker.cpp, read as text).
target_compile_definitions(galaxy_material_block_tests PRIVATE
    GALAXY_DRAW_WALKER_CPP="${galaxy_root}/runtime/src/render/core/draw_walker.cpp")
galaxy_test(galaxy_model_sections_tests SOURCES ${render_src}/core/model_sections_tests.cpp)
target_include_directories(galaxy_model_sections_tests PRIVATE "${galaxy_root}/native/include")
# A frame list let go of with release and taken back with acquire (nebula_frame_list.h, P-005): two threads, here so
# the Linux thread sanitizer job runs it (the root list is Windows' alone).
galaxy_test(galaxy_frame_list_release_tests SOURCES ${render_src}/core/frame_list_release_tests.cpp)
target_include_directories(galaxy_frame_list_release_tests PRIVATE "${galaxy_root}/native/include")
# What a recorded draw pass may leave out (pass_cull.h, header-only; G2.8): out of the view at every t of the pair.
galaxy_test(galaxy_pass_cull_tests SOURCES ${render_src}/core/pass_cull_tests.cpp)
target_include_directories(galaxy_pass_cull_tests PRIVATE "${galaxy_root}/runtime/src")
# FSR 3's memory type on Vulkan: a device whose device-local memory is all host-visible (lavapipe) has one (P-366).
galaxy_test(galaxy_ffx_memory_type_tests SOURCES ${render_src}/vk/ffx_memory_type_tests.cpp)
# A texture's image and its host copies, given up for staged copies where any call is refused (render/vk/host_copy_image.h,
# report 130).
galaxy_test(galaxy_vk_host_copy_image_tests SOURCES ${render_src}/vk/host_copy_image_tests.cpp)
# Set 0's constant buffers on Vulkan: one no draw named since a reset is the renderer's stand-in, never null.
galaxy_test(galaxy_constants_standin_tests SOURCES ${render_src}/core/constants_standin_tests.cpp)
# The dynamic state of each part of a graphics pipeline library: a fading draw's stencil reference is the fragment part's.
# A stop that goes on without a pipeline worker the driver holds (render/core/pipeline_crew.h).
galaxy_test(galaxy_pipeline_crew_tests SOURCES ${render_src}/core/pipeline_crew_tests.cpp)
galaxy_test(galaxy_pipeline_part_state_tests SOURCES ${render_src}/core/pipeline_part_state_tests.cpp)
# The pipeline cache files' headers (header-only; both backends' caches).
galaxy_test(galaxy_pipeline_cache_file_tests SOURCES ${render_src}/core/pipeline_cache_file_tests.cpp)
target_include_directories(galaxy_pipeline_cache_file_tests PRIVATE "${galaxy_root}/runtime/src")

# The core frame model's contract: World Snapshot, Picture Request, the shot and its reset once per shot (F3, F5,
# galaxy/render/frame_snapshot.h).
galaxy_test(galaxy_frame_snapshot_tests SOURCES ${render_src}/frame_snapshot_tests.cpp ${render_src}/frame_snapshot.cpp
    ${render_src}/frame_interpolation.cpp ${render_src}/affine.cpp)
# F5 in the walk: the upscaler's and the tracer's histories reset once a shot, never on each 240 Hz picture of a cut's
# step (render/core/temporal_continuity.h), and the walker resets only on that word (draw_walker.cpp, read as text).
galaxy_test(galaxy_temporal_continuity_tests SOURCES ${render_src}/core/temporal_continuity_tests.cpp
    ${render_src}/frame_snapshot.cpp ${render_src}/frame_interpolation.cpp ${render_src}/affine.cpp)
target_include_directories(galaxy_temporal_continuity_tests PRIVATE "${galaxy_root}/runtime/src")
target_compile_definitions(galaxy_temporal_continuity_tests PRIVATE
    GALAXY_DRAW_WALKER_CPP="${galaxy_root}/runtime/src/render/core/draw_walker.cpp")
# Which Streamline plugins a start loads: DLSS Frame Generation and its swap chain proxy only when it is chosen
# (render/streamline_plugins.h).
galaxy_test(galaxy_streamline_plugins_tests SOURCES ${render_src}/streamline_plugins_tests.cpp)
# Which upscaler and denoiser drew the last frames, as the settings name them (render/upscaler_status.h).
galaxy_test(galaxy_upscaler_status_tests SOURCES ${render_src}/upscaler_status_tests.cpp)
# Streamline's end while the game's thread and the settings still call its plugins (render/streamline_teardown.h).
galaxy_test(galaxy_streamline_teardown_tests SOURCES ${render_src}/streamline_teardown_tests.cpp)
target_compile_definitions(galaxy_streamline_teardown_tests PRIVATE
    GALAXY_STREAMLINE_D3D12_CPP="${galaxy_root}/runtime/src/render/streamline_bridge.cpp"
    GALAXY_STREAMLINE_VK_CPP="${galaxy_root}/runtime/src/render/vk/streamline_vk.cpp")
# What DLSS is told of the camera, frame to frame, and how long its images hold (render/streamline_common.h; Windows' headers).
if(WIN32)
    galaxy_test(galaxy_streamline_constants_tests SOURCES ${render_src}/streamline_constants_tests.cpp)
    target_include_directories(galaxy_streamline_constants_tests PRIVATE "${galaxy_root}/third_party/streamline/include")
    target_compile_definitions(galaxy_streamline_constants_tests PRIVATE
        GALAXY_STREAMLINE_D3D12_CPP="${galaxy_root}/runtime/src/render/streamline_bridge.cpp"
        GALAXY_STREAMLINE_VK_CPP="${galaxy_root}/runtime/src/render/vk/streamline_vk.cpp")
endif()
# Direct3D 12's present choices: the swap queue follows ALLOW_TEARING (PW2) and the presents' proof keeps the game's
# steps (PW1), as Vulkan's do (renderer_d3d12.h and .cpp, read as text).
galaxy_test(galaxy_present_choice_tests SOURCES ${render_src}/core/present_choice_tests.cpp)
target_compile_definitions(galaxy_present_choice_tests PRIVATE
    GALAXY_RENDERER_D3D12_H="${galaxy_root}/runtime/include/galaxy/render/renderer_d3d12.h"
    GALAXY_RENDERER_D3D12_CPP="${galaxy_root}/runtime/src/render/renderer_d3d12.cpp")
# AD1/AD4/AD5/AD6/AD7: the native sound path's signal processing (galaxy/audio_dsp.h), through the output's limiter.
galaxy_test(galaxy_audio_dsp_tests SOURCES ${rt}/audio_dsp_tests.cpp ${rt}/audio_dsp.cpp)
# The mixer's Native profile runs the DSP (audio_dsp.cpp): its tests take the source until galaxy_audio_mixer lists it
# (cmake/runtime_libs.cmake, the integration patch W2-AD-build-lists); a library member already defined is never pulled.
target_sources(galaxy_audio_mixer_tests PRIVATE ${rt}/audio_dsp.cpp)
target_sources(galaxy_speaker_law_tests PRIVATE ${rt}/audio_dsp.cpp)
# MV1-MV5: a movie's colour, upscale and blue-noise quantization, and the frame each picture shows against the sound (galaxy/render/movie_upscale.h).
galaxy_test(galaxy_movie_upscale_tests SOURCES ${render_src}/movie_upscale_tests.cpp ${render_src}/movie_upscale.cpp)

# What the written materials draw, from their own files on Windows' software device (material_shader_harness.h).
if(WIN32)
    # The Direct3D 11 replay binds only what a draw changes (d3d11/bound_state.h).
    galaxy_test(galaxy_d3d11_bound_state_tests SOURCES ${render_src}/core/d3d11_bound_state_tests.cpp)
    target_include_directories(galaxy_d3d11_bound_state_tests PRIVATE "${galaxy_root}/runtime/src")
    galaxy_test(galaxy_material_shader_tests SOURCES ${render_src}/material_shader_tests.cpp ${render_src}/movie_upscale.cpp)
    target_compile_definitions(galaxy_material_shader_tests PRIVATE
        GALAXY_MATERIALS_DIR="${galaxy_root}/runtime/src/render/materials")
    target_link_libraries(galaxy_material_shader_tests PRIVATE d3d11 d3dcompiler)
    # The same materials drawn as shapes: the shape program's vertex stage joined with their colour stages.
    galaxy_test(galaxy_shape_material_tests SOURCES ${render_src}/shape_material_tests.cpp)
    target_compile_definitions(galaxy_shape_material_tests PRIVATE
        GALAXY_MATERIALS_DIR="${galaxy_root}/runtime/src/render/materials")
    target_include_directories(galaxy_shape_material_tests PRIVATE "${galaxy_root}/native/include")
    target_link_libraries(galaxy_shape_material_tests PRIVATE d3d11 d3dcompiler)
endif()

# RtEmitterList::bin, the emitters' screen tiles (audit 05 section 4.3): the sort it replaced as the reference on random
# scenes and edges, no allocation once warm, and the Observatory's load under 0.3 ms. Timed, so it runs alone.
galaxy_test(galaxy_rt_emitters_tests SOURCES ${render_src}/core/rt_emitters_tests.cpp ${render_src}/core/rt_emitters.cpp)
target_include_directories(galaxy_rt_emitters_tests PRIVATE "${galaxy_root}/runtime/src")
set_tests_properties(galaxy_rt_emitters_tests PROPERTIES RUN_SERIAL TRUE)

# pairing.cpp reads the scene camera's cut with classify_camera_step (F3, galaxy/render/frame_snapshot.h): the pairing
# test, defined in CMakeLists.txt after this file is read, links the snapshot's code too.
function(galaxy_core_pairing_snapshot)
    if(TARGET galaxy_core_pairing_tests)
        target_sources(galaxy_core_pairing_tests PRIVATE ${render_src}/frame_snapshot.cpp)
    endif()
endfunction()
cmake_language(DEFER CALL galaxy_core_pairing_snapshot)
