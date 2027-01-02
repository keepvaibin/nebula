# The game's unit tests: the game's own code compiled with the game module's flags (smg_game_common's compile options,
# definitions and include folders; not its link options, which build a module without a C runtime), as programs ctest
# runs. Included by native/CMakeLists.txt. `cmake --build <game build> --target native_tests` builds them (the target
# all does too) and `ctest --test-dir <game build>` runs them.
enable_testing()
add_custom_target(native_tests)

# native_test(name SOURCES ...): a test program from the test's sources and the game files it tests. Each links
# test_support.c, which stands in for the host's panic.
function(native_test name)
    cmake_parse_arguments(arg "" "" "SOURCES" ${ARGN})
    add_executable(${name} ${arg_SOURCES} "${CMAKE_CURRENT_LIST_DIR}/test_support.c")
    target_compile_options(${name} PRIVATE $<TARGET_PROPERTY:smg_game_common,INTERFACE_COMPILE_OPTIONS>)
    target_compile_definitions(${name} PRIVATE $<TARGET_PROPERTY:smg_game_common,INTERFACE_COMPILE_DEFINITIONS>)
    target_include_directories(${name} PRIVATE $<TARGET_PROPERTY:smg_game_common,INTERFACE_INCLUDE_DIRECTORIES>)
    set_target_properties(${name} PROPERTIES C_STANDARD 11 C_EXTENSIONS ON CXX_STANDARD 17 CXX_EXTENSIONS ON)
    if(NOT WIN32 AND NOT ANDROID)
        target_link_libraries(${name} PRIVATE pthread m)
    endif()
    if(NEBULA_SANITIZE)
        # The sanitizers' runtime, for the code compiled with them (smg_game_common's compile options).
        target_link_options(${name} PRIVATE -fsanitize=${NEBULA_SANITIZE})
    endif()
    add_test(NAME ${name} COMMAND ${name})
    add_dependencies(native_tests ${name})
    # A new profile builds a test's own files again, as it does the game's (native/CMakeLists.txt): an object of the old
    # profile beside new ones stops the ThinLTO link ("ProfileSummary: IDs have conflicting values").
    if(NEBULA_PGO)
        foreach(source IN LISTS arg_SOURCES ITEMS "${CMAKE_CURRENT_LIST_DIR}/test_support.c")
            get_property(needs SOURCE "${source}" PROPERTY OBJECT_DEPENDS)
            if(NOT game_profile IN_LIST needs)
                set_property(SOURCE "${source}" APPEND PROPERTY OBJECT_DEPENDS "${game_profile}")
            endif()
        endforeach()
    endif()
endfunction()

set(game_src "${petari}/src/Game")
# The math library.
native_test(native_math_tests SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/math/tests/math_tests.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/math/src/nebula_math.c")
# Text strings, UI names, formatted names and the name index.
native_test(native_text_string_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/text_string_tests.cpp" "${game_src}/Util/TextString.cpp")
native_test(native_name_text_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/name_text_tests.cpp")
# The loader's checks of a cooked layout, layout animation and layout texture file (P-230): each file built to break a
# check is refused; a layout of 70,000 panes with long names alike in their first 16 characters finds its panes (P-218).
native_test(native_ui_data_check_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/ui_data_check_tests.cpp" "${game_src}/Ui/UiDataCheck.cpp"
    "${game_src}/System/NebulaFormat.c")
# Windows Setup's uninstall questions (installer/native/uninstall_choice.h, header only): run on every platform.
# A layout's language panes past the 128th child, the A button's pictures by name (R10.3; P-200, P-210), square layout units (R10.4; P-197).
native_test(native_layout_pick_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/layout_pick_tests.cpp")
# A button icon in a shadow text box is the shadow, not a second icon in its colours (Game/Ui/IconInk.hpp mapIconColours).
native_test(native_icon_colour_map_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/icon_colour_map_tests.cpp")
native_test(native_uninstall_choice_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/uninstall_choice_tests.cpp")
# Windows Setup's update channels (installer/native/release_channel.h, header only): run on every platform.
native_test(native_release_channel_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/release_channel_tests.cpp")
# The host's choice of game module by CPU level (host/cpu_level_x86.h, header only): x86-64-v3 or the x86-64-v2 build.
native_test(native_cpu_level_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/cpu_level_tests.cpp")
native_test(native_formatted_name_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/formatted_name_tests.cpp"
    "${game_src}/Util/StringUtil.cpp" "${game_src}/Util/TextString.cpp" "${game_src}/Util/TextRunBuffer.cpp"
    "${game_src}/System/NebulaFormat.c")
native_test(native_name_index_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/name_index_tests.cpp" "${game_src}/Util/HashUtil.cpp")
# The game's arenas, on the host's address services as the host gives them.
native_test(native_arena_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/arena_tests.cpp" "${CMAKE_CURRENT_LIST_DIR}/arena_test_host.c"
    "${game_src}/System/NebulaArena.cpp")
# The kernel's weak references to game objects (LumaWeak.cpp, N-4003), against a kernel the test provides; built with the
# game's compiler, as the kernel is (its tables use the compiler's atomics).
native_test(native_luma_weak_tests SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/../runtime/src/luma_weak_tests.cpp"
    "${game_src}/System/LumaWeak.cpp")
# The test program has the C runtime (its stack probes): its own large frames (the model check, the threads) are
# allowed; LumaWeak.cpp keeps the module's limit.
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/../runtime/src/luma_weak_tests.cpp" PROPERTIES
    COMPILE_OPTIONS "-Wno-frame-larger-than")
# The tables of draws that swap one map's image, registered once per distinct swap (R2.4, header only).
native_test(native_swap_tables_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/swap_tables_tests.cpp")
# The switch's table of FRAME-MODEL 2.7.3: step 4's groups, defaults, a setting (R3.2a, R4.0, header only).
native_test(native_render_path_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/render_path_tests.cpp")
# The fixed index patterns of FRAME-MODEL 2.12: each list against the indices written at every draw (R4.0, header only).
native_test(native_index_pattern_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/index_pattern_tests.cpp")
# The shadow volume's one draw (R4.3, P-143): the wrapping depth-fail count against the two saturating passes.
native_test(native_stencil_volume_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/stencil_volume_tests.cpp")
# What the game draws on a computer (W4, nebula_view_policy.h) and the game's code that follows it, read as text: the draw
# volume's near plane, distance models, mirror culling, the Hor+ margin and the depth-fail volumes.
native_test(native_view_policy_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/view_policy_tests.cpp")
target_compile_definitions(native_view_policy_tests PRIVATE NATIVE_GAME_SRC="${game_src}")
# The shape program's widened line (R4.5) against TypedDraw::widen's corners as the widened program moved them.
native_test(native_widen_line_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/widen_line_tests.cpp")
# The corner displays' edges, the layouts' fit rules, the ring wipe's shape and the player's choices as the host packs them;
# a window frame's coordinates (all header only).
native_test(native_hud_frame_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/hud_frame_tests.cpp")
native_test(native_window_coords_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/window_coords_tests.cpp")
# Where the air gauge stands on the picture (Game/Screen/SubMeterPlace.hpp, header only).
native_test(native_sub_meter_place_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/sub_meter_place_tests.cpp")
native_test(native_panel_fit_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/panel_fit_tests.cpp")
native_test(native_row_buttons_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/row_buttons_tests.cpp")
native_test(native_mods_page_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/mods_page_tests.cpp")
# The measures of the picker's grid of cards (header only).
native_test(native_card_grid_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/card_grid_tests.cpp")
# The settings menu: its rows, page buttons, answers and scroll bar, and its colours' contrast (header only).
native_test(native_settings_layout_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/settings_layout_tests.cpp")
# The benchmark's run panel: its frame-time line and the bars of a frame's parts (header only).
native_test(native_run_graph_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/run_graph_tests.cpp")
# The benchmark results' summary: where its graphs and figures stand on every shape of screen, and what the graphs draw.
native_test(native_benchmark_summary_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/benchmark_summary_tests.cpp")
# Which release's own code the game follows, by the disc's letter (header only).
native_test(native_region_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/region_tests.cpp")
# What draw.native's trace takes of a mod's shape, and its 1.0 structures kept (header only).
native_test(native_traced_mesh_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/traced_mesh_tests.cpp")
# A corner panel's key hints: an action of the panel's own mod, or of the mod a kit draws it for (MODQA-023, header only).
native_test(native_panel_keys_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/panel_keys_tests.cpp")
# A pack member's kinds by the name its stage files place, "<mod id>/<name>" (MODQA-045, header only).
native_test(native_alias_names_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/alias_names_tests.cpp")
# A mod's ABOUT page styled: Rich Text's marks laid out as text and boxes (MODQA-032, header only).
native_test(native_rich_page_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/rich_page_tests.cpp")
# The particle shapes' corners (R4.4) against the old eye-space matrices through the camera's inverse.
native_test(native_particle_shape_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/particle_shape_tests.cpp")
# The light a particle takes from its area's lights: white spray is white (header only).
native_test(native_particle_substance_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/particle_substance_tests.cpp")
# The fur's strand field (W4): 256 x 256 with every level, round smooth strands in the console's number and kinds.
native_test(native_fur_map_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/fur_map_tests.cpp" "${game_src}/Util/FurMap.cpp")
# The full-screen blur's layers (W4, Hor+): the same zoom across as a share of the width on every screen, centred.
native_test(native_full_screen_blur_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/full_screen_blur_tests.cpp")
# The big bubble's material: its environment map is looked up by the normal in eye space, whichever way the camera looks.
native_test(native_big_bubble_draw_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/big_bubble_draw_tests.cpp"
    "${game_src}/MapObj/BigBubbleDrawer.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/math/src/nebula_math.c")

# The blur as it is drawn: the game's own code into a frame list, whose draws the test follows.
native_test(native_full_screen_blur_draw_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/full_screen_blur_draw_tests.cpp"
    "${game_src}/Screen/FullScreenBlur.cpp" "${game_src}/Util/DirectDraw.cpp" "${game_src}/Render/FrameList.cpp"
    "${game_src}/Render/Material.cpp" "${game_src}/Render/MaterialSources.cpp" "${game_src}/Render/Transform.cpp"
    "${game_src}/Render/TypedDraw.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/math/src/nebula_math.c"
    "${game_src}/System/NebulaHostHandles.cpp")
# The screen effects' hand-over to the enhanced and traced pictures' lens (W4b): the original look keeps every copy, the
# others none; each number in the lens's terms, header only.
native_test(native_screen_lens_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/screen_lens_tests.cpp")
# The mirror view's oblique near plane (W4b): the clip plane as the near plane, the w row unchanged.
native_test(native_oblique_clip_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/oblique_clip_tests.cpp")
# The looks' choices in place of the console's draws (W4b): the traced ice draws no screen-box reflection.
native_test(native_look_choices_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/look_choices_tests.cpp")
# Blue-noise ranks and the dark mask's cut-off over them (W4): even at every count, the console's share at every step.
native_test(native_blue_noise_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/blue_noise_tests.cpp" "${game_src}/Util/BlueNoise.cpp")
# The renderer's numbers for the game's textures: kept as the table grows; a table the heap cannot hold panics (P-255).
native_test(native_render_texture_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/render_texture_tests.cpp" "${game_src}/Render/RenderTexture.cpp")
# Work done once by the first thread that asks (P-183: the creator index), header only.
native_test(native_once_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/once_tests.cpp")
# A material's sources (R3.2c, FRAME-MODEL 2.11): each setter marks a change, reads and the same value mark nothing, a
# coordinate matrix's calc reports whether it made the matrix again.
# On the game's arenas: a material's slots and matrices lie in its own arena (P-343).
native_test(native_material_sources_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/material_sources_tests.cpp"
    "${game_src}/Render/MaterialSources.cpp" "${game_src}/Render/Transform.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/math/src/nebula_math.c"
    "${CMAKE_CURRENT_LIST_DIR}/arena_test_host.c" "${CMAKE_CURRENT_LIST_DIR}/arena_test_tables.cpp" "${game_src}/System/NebulaArena.cpp")
# The plain module's sensor pairs: the sweep keeps every pair and its order (P-039), and is timed against the walk.
native_test(native_sensor_hit_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/sensor_hit_tests.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/arena_test_host.c" "${CMAKE_CURRENT_LIST_DIR}/arena_test_tables.cpp"
    "${game_src}/LiveActor/SensorHitChecker.cpp" "${game_src}/LiveActor/HitSensor.cpp" "${game_src}/System/NebulaArena.cpp")
target_compile_definitions(native_sensor_hit_tests PRIVATE NEBULA_PLAIN_MODULE=1)
# The binder keeps every plane a bind meets (P-166), on the game's arenas.
native_test(native_binder_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/binder_tests.cpp" "${CMAKE_CURRENT_LIST_DIR}/arena_test_host.c"
    "${CMAKE_CURRENT_LIST_DIR}/arena_test_tables.cpp" "${game_src}/LiveActor/Binder.cpp" "${game_src}/System/NebulaArena.cpp")
# The same in the plain module, which checks a still actor's place once (P-138).
native_test(native_binder_plain_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/binder_tests.cpp" "${CMAKE_CURRENT_LIST_DIR}/arena_test_host.c"
    "${CMAKE_CURRENT_LIST_DIR}/arena_test_tables.cpp" "${game_src}/LiveActor/Binder.cpp" "${game_src}/System/NebulaArena.cpp")
target_compile_definitions(native_binder_plain_tests PRIVATE NEBULA_PLAIN_MODULE=1)
# The plain module's gravity bounds hold every point a gravity takes (P-139).
native_test(native_gravity_bound_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/gravity_bound_tests.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/arena_test_host.c" "${CMAKE_CURRENT_LIST_DIR}/arena_test_tables.cpp"
    "${game_src}/Gravity/PlanetGravity.cpp" "${game_src}/Gravity/PointGravity.cpp" "${game_src}/Gravity/SegmentGravity.cpp"
    "${game_src}/Gravity/DiskGravity.cpp" "${game_src}/Gravity/DiskTorusGravity.cpp" "${game_src}/Gravity/ConeGravity.cpp"
    "${game_src}/Gravity/CubeGravity.cpp" "${game_src}/Gravity/ParallelGravity.cpp" "${game_src}/Gravity/WireGravity.cpp"
    "${game_src}/Util/MathUtil.cpp" "${game_src}/Util/MtxUtil.cpp" "${game_src}/System/NebulaArena.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/math/src/nebula_math.c")
target_compile_definitions(native_gravity_bound_tests PRIVATE NEBULA_PLAIN_MODULE=1)
# The reference volume the rules' "seen" asks holds every offered shape's picture (G5.1, header only).
native_test(native_reference_volume_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/reference_volume_tests.cpp")
# Coconuts come back once their place is off the player's screen, on every shape of screen, never on it: the nut's own code
# and the game's own clipping in a small world (clipping_world.hpp).
native_test(native_coconut_comeback_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/coconut_comeback_tests.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/clipping_world.cpp" "${game_src}/MapObj/CocoNut.cpp" "${game_src}/LiveActor/ClippingJudge.cpp"
    "${game_src}/LiveActor/ClippingActorInfo.cpp" "${game_src}/LiveActor/ClippingActorHolder.cpp"
    "${game_src}/LiveActor/ClippingGroupHolder.cpp" "${game_src}/LiveActor/Spine.cpp")
# Seven rules that send a thing home only while nobody sees it, each cut from its file as it stands there (cut_functions.py).
set(home_rules MapObj/MeteorStrikeLauncher.cpp|MeteorStrikeLauncher::create Enemy/BasaBasa.cpp|BasaBasa::tryClippingAndResetPos
    Enemy/BegomanSpring.cpp|BegomanSpring::control Enemy/Gesso.cpp|Gesso::clipAndInitPos Enemy/Meramera.cpp|Meramera::tryRecovery
    MapObj/SpaceShipStep.cpp|SpaceShipStep::updateResetToInitPosCheck NPC/StrayTico.cpp|StrayTico::updateWarp)
set(home_rule_files ${home_rules})
list(TRANSFORM home_rule_files REPLACE "^([^|]+)\\|.*$" "${game_src}/\\1")
set(home_rules_cut "${CMAKE_CURRENT_BINARY_DIR}/home_rules/home_rules_cut.inc")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/home_rules")
add_custom_command(OUTPUT "${home_rules_cut}"
    COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_LIST_DIR}/cut_functions.py" "${home_rules_cut}" "${game_src}" ${home_rules}
    DEPENDS "${CMAKE_CURRENT_LIST_DIR}/cut_functions.py" ${home_rule_files} VERBATIM)
native_test(native_home_rules_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/home_rules_tests.cpp" "${home_rules_cut}"
    "${CMAKE_CURRENT_LIST_DIR}/clipping_world.cpp" "${game_src}/LiveActor/ClippingJudge.cpp"
    "${game_src}/LiveActor/ClippingActorInfo.cpp" "${game_src}/LiveActor/ClippingActorHolder.cpp"
    "${game_src}/LiveActor/ClippingGroupHolder.cpp" "${game_src}/LiveActor/Spine.cpp")
target_include_directories(native_home_rules_tests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/home_rules")
# Past its level's distance a thing in view stops and stays drawn: a model, and the members of a group that draws nothing.
native_test(native_drawn_parts_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/drawn_parts_tests.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/clipping_world.cpp" "${game_src}/LiveActor/ClippingJudge.cpp"
    "${game_src}/LiveActor/ClippingActorInfo.cpp" "${game_src}/LiveActor/ClippingActorHolder.cpp"
    "${game_src}/LiveActor/ClippingGroupHolder.cpp" "${game_src}/LiveActor/Spine.cpp")
# svc.viewport: every view's player counts in the view cubes (ViewGroupViews.hpp).
native_test(native_view_group_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/view_group_tests.cpp")
# svc.viewport 1.1: a view's shape, border and stacking (Game/System/ViewShape.hpp, header only).
native_test(native_view_shape_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/view_shape_tests.cpp")
# svc.viewport: what only another view of the split screen sees runs and is drawn.
native_test(native_view_clipping_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/view_clipping_tests.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/clipping_world.cpp" "${game_src}/LiveActor/ClippingJudge.cpp"
    "${game_src}/LiveActor/ClippingActorInfo.cpp" "${game_src}/LiveActor/ClippingActorHolder.cpp"
    "${game_src}/LiveActor/ClippingGroupHolder.cpp" "${game_src}/LiveActor/Spine.cpp")
# The picture's shape on every display (DisplayShape.hpp, LayoutAspect::canvasFor, Ui::edgeOffset, Ui::cinemaBar): at 4:3,
# 3:2, 16:10, 16:9, 21:9, 32:9, 5:4, an iPad and a phone held upright the canvas covers the picture, edges are flush, the
# 3D view and the 2D agree, pointers come back to the pixel and pane effects stay on their panes; and the game's code that
# draws, places and reads the shape calls those functions (read as text).
native_test(native_display_shape_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/display_shape_tests.cpp")
target_compile_definitions(native_display_shape_tests PRIVATE NATIVE_GAME_SRC="${game_src}")
# A camera's axes square, unit and roll-continuous; the twisted passage's rail coordinate; the subjective look's limits;
# the picture's near plane inside the camera's wall ball (A1.6, Game/System/CameraFrame.hpp, header only).
native_test(native_camera_frame_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/camera_frame_tests.cpp")
# The steps of a camera cut have no picture of their own (Game/Camera/CutHold.hpp, header only).
native_test(native_cut_hold_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/cut_hold_tests.cpp")
# MR::blendMtxRotate and MR::blendMtx turn at an even rate on the sphere (A1.3, NebulaQuatSlerp).
native_test(native_quat_blend_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/quat_blend_tests.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/arena_test_host.c" "${CMAKE_CURRENT_LIST_DIR}/arena_test_tables.cpp"
    "${game_src}/Util/MathUtil.cpp" "${game_src}/Util/MtxUtil.cpp" "${game_src}/System/NebulaArena.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/math/src/nebula_math.c")
target_compile_definitions(native_quat_blend_tests PRIVATE NEBULA_PLAIN_MODULE=1)
# Player 1's pointer trail and tether at the picture's moment: heads with the pointer, tails held (A2.6, header only).
native_test(native_pointer_trail_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/pointer_trail_tests.cpp")
# The choices a step made from its one camera hold for every picture between two steps (G5.3, header only).
native_test(native_picture_choice_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/picture_choice_tests.cpp")
# The step's small searches against the walks they replace: a pool's first dead member (P-137), a joint's subtree (P-238)
# and the ocean ring's nearest center point (P-240), header only.
native_test(native_small_walk_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/small_walk_tests.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/math/src/nebula_math.c")
# The plain module's collision parts by place give every part the keeper's tests take, in order (P-129).
native_test(native_collision_index_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/collision_index_tests.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/arena_test_host.c" "${CMAKE_CURRENT_LIST_DIR}/arena_test_tables.cpp"
    "${game_src}/Map/CollisionPartIndex.cpp" "${game_src}/System/NebulaArena.cpp")
target_compile_definitions(native_collision_index_tests PRIVATE NEBULA_PLAIN_MODULE=1 NEBULA_COLLISION_INDEX_VERIFY=1)
# Where a sound is heard from: its pitch by its movement, its place and what hides it.
native_test(native_sound_audience_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/sound_audience_tests.cpp" "${game_src}/Sound/SoundAudience.cpp"
    "${game_src}/Sound/SoundAudience3D.cpp" "${CMAKE_CURRENT_LIST_DIR}/arena_test_host.c"
    "${CMAKE_CURRENT_LIST_DIR}/arena_test_tables.cpp" "${game_src}/System/NebulaArena.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/math/src/nebula_math.c")
# The frame-list writer, against the list the renderer reads.
native_test(native_frame_list_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/frame_list_tests.cpp" "${game_src}/Render/FrameList.cpp")
# G3.6 part 2c: the category runs recorded by their own writers and joined hold what one writer's list does; deferred
# runs recorded on threads (the plain module's workers) hold what the same runs one after another do.
native_test(native_frame_chunks_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/frame_chunks_tests.cpp" "${game_src}/Render/FrameList.cpp")
target_compile_definitions(native_frame_chunks_tests PRIVATE NEBULA_PLAIN_MODULE=1)
# The cutscene skip's bound, in steps of play (header only).
native_test(native_cutscene_skip_bound_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/cutscene_skip_bound_tests.cpp")
native_test(native_cutscene_skip_hold_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/cutscene_skip_hold_tests.cpp")
# The load's slices by a fixed count of work (P-260, header only).
native_test(native_load_slice_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/load_slice_tests.cpp")
# The scene query's ray: the direction through a screen point and the sphere it meets first (P-294, header only).
native_test(native_scene_point_ray_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/scene_point_ray_tests.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/math/src/nebula_math.c")
# The frame counter's text and its place in the safe area (SHOW FPS, header only).
native_test(native_frame_counter_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/frame_counter_tests.cpp")
# Where the screenshot's card stands beside the achievement's (header only).
native_test(native_toast_stack_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/toast_stack_tests.cpp")
# A note's sends as typed records against the mix words they were (P-221), and the filter values as floats (P-222).
native_test(native_sound_send_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/sound_send_tests.cpp" "${game_src}/Sound/IIRCutoff.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/math/src/nebula_math.c")
# The sound lookups by map (P-223): a wave bank's ids as its groups come and go, and the static sequences' map.
native_test(native_sound_lookup_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/sound_lookup_tests.cpp" "${game_src}/Sound/WaveBank.cpp")
# Checked sound data and handles (P-224, P-227, P-228): the load checks of every cooked sound part with faults planted in each,
# a handle's takeover, and ids, groups, scenarios, music settings and track numbers against their tables.
native_test(native_sound_data_check_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/sound_data_check_tests.cpp" "${game_src}/Sound/SoundDataCheck.cpp"
    "${game_src}/Speaker/SpkTable.cpp" "${game_src}/Speaker/SpkWave.cpp" "${game_src}/AudioLib/AudBgmSetting.cpp")
# The musical effects from the game's call to their notes: each of the disc's 40 phrases sounds, with a file that says 0 call
# entries as with a whole one, every note at its phrase's volume from its start; a phrase without room says so.
native_test(native_me_phrase_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/me_phrase_tests.cpp" "${game_src}/RhythmLib/AudMePlayer.cpp"
    "${game_src}/Sound/MeLink.cpp" "${game_src}/Sound/MeTrack.cpp" "${game_src}/Sound/RhythmSystem.cpp" "${game_src}/Sound/ChordInfo.cpp"
    "${game_src}/Sound/SoundCommand.cpp" "${game_src}/Sound/SoundDataCheck.cpp" "${game_src}/Sound/SoundLoss.cpp" "${game_src}/Sound/SoundMemory.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/arena_test_host.c" "${CMAKE_CURRENT_LIST_DIR}/arena_test_tables.cpp" "${game_src}/System/NebulaArena.cpp")
# A stream's end by the step clock (P-226): the step a stream that does not loop ends on follows from its rate, pitch and
# pauses only; a stop ends after its release's steps.
native_test(native_stream_clock_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/stream_clock_tests.cpp")
# A movie's cues by the frames its place passed (P-203, header only).
native_test(native_movie_cue_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/movie_cue_tests.cpp")
# Sizes the 2D screens take from their content: digits, places past the widest, a picture shrunk (P-208, P-211;
# header only).
native_test(native_screen_counts_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/screen_counts_tests.cpp")
# MR::sort (G3.7): the same input sorts to the same order whatever sorts ran before (no pivot shuffle shared by every
# sort); header only.
native_test(native_sort_util_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/sort_util_tests.cpp")
# What a cache of the list being written is keyed by, and when a material instance gets its id (G3.6 part 2b-ii): the list's
# id (a second writer's list in the same frame has its own), instance ids given when the material is made, not drawn.
native_test(native_list_key_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/list_key_tests.cpp" "${game_src}/Render/FrameList.cpp"
    "${game_src}/Render/Material.cpp" "${game_src}/Render/MaterialSources.cpp" "${game_src}/Render/Transform.cpp"
    "${game_src}/Render/TypedDraw.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/math/src/nebula_math.c"
    "${game_src}/System/NebulaHostHandles.cpp")
# A category's run (P-265): by index, its adds and removes made at its end in the order made.
native_test(native_category_list_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/category_list_tests.cpp"
    "${game_src}/NameObj/NameObjCategoryList.cpp")
# A stream's samples read ahead (P-225): a file nothing mapped, read by a slow reader thread, plays every sample right from
# the ring with none late; a stopped drive's blocks play as silence, counted; refused and failed reads.
native_test(native_stream_ring_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/stream_ring_tests.cpp" "${game_src}/Sound/StreamRing.cpp")
# A message file (NMSG version 3, MessageHolder.hpp MessageFile) on the file the cook writes (P-202): its runs, and the
# files attach refuses.
native_test(native_message_runs_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/message_runs_tests.cpp")
# A mod's text replacements (Game/Util/TextReplaceMatch.hpp): words in each script, capitals, order, tags and ruby kept,
# the player's names in the game's languages.
native_test(native_text_replace_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/text_replace_tests.cpp")
# Its cases' strings make frames past the game's limit: a test program may, with the probes a large frame needs.
target_compile_options(native_text_replace_tests PRIVATE -Wno-frame-larger-than $<$<PLATFORM_ID:Windows>:-mstack-arg-probe>)
# The replacements' kept results, on the game's arenas: a source's memory used again, and what a long play holds.
native_test(native_text_store_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/text_store_tests.cpp" "${CMAKE_CURRENT_LIST_DIR}/arena_test_host.c"
    "${game_src}/System/NebulaTextReplace.cpp" "${game_src}/Util/TextRunBuffer.cpp" "${game_src}/Util/TextString.cpp" "${game_src}/System/NebulaArena.cpp")
set(outline_font_sources "${game_src}/Ui/OutlineFont.cpp" "${game_src}/Ui/GlyphInk.cpp" "${game_src}/Util/Table.cpp"
    "${game_src}/Util/HashUtil.cpp" "${game_src}/Util/MemoryUtil.cpp" "${game_src}/System/NebulaFormat.c")
# A character past U+FFFF from the font the cook writes (NFNT version 3, P-187): the font's lookup, its reader and the
# picture font's widening.
native_test(native_font_code_points_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/font_code_points_tests.cpp" "${game_src}/Ui/ResFont.cpp"
    "${game_src}/Ui/ResFontBase.cpp" "${game_src}/Ui/Font.cpp" "${game_src}/Ui/CharStrmReader.cpp" ${outline_font_sources})
# The game's text drawn from outlines (NFNT version 4): the files read whole or refused, and a game font's fit to them.
native_test(native_outline_font_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/outline_font_tests.cpp" "${game_src}/Ui/ResFont.cpp"
    "${game_src}/Ui/ResFontBase.cpp" "${game_src}/Ui/Font.cpp" "${game_src}/Ui/CharStrmReader.cpp" ${outline_font_sources})
# The button icons as shapes: every controller's and key's made whole, inside its cell, showing what it names.
native_test(native_icon_shapes_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/icon_shapes_tests.cpp" "${game_src}/Screen/IconShapes.cpp"
    "${game_src}/System/NebulaFormat.c")
# The accessibility settings' rules: crouch, spin, the balloons' size and who speaks (header only).
native_test(native_play_aids_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/play_aids_tests.cpp")
# Where the D-pad and stick move a menu's highlight (header only).
native_test(native_menu_focus_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/menu_focus_tests.cpp")
# What a particle shows between two game frames, and what it is made of (header only).
native_test(native_particle_motion_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/particle_motion_tests.cpp")
# svc.state: the handle ledger and the checkpoint bytes (headers only).
native_test(native_state_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/state_tests.cpp")
# The places of a Mii face's levels (header only).
native_test(native_mii_face_levels_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/mii_face_levels_tests.cpp")
# A Mii's face arithmetic over every value: expressions and changes alter only what they name (header only).
native_test(native_mii_face_math_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/mii_face_math_tests.cpp")
# svc.mii's part looks: the values it takes, what a part draws as, the service's layout and minor (headers only).
native_test(native_mii_part_look_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/mii_part_look_tests.cpp")
# The benchmark run screen's part names (header only).
native_test(native_run_parts_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/run_parts_tests.cpp")
# The pointer's touch ids from a counter, one a target (P-237, header only).
native_test(native_star_pointer_touch_ids_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/star_pointer_touch_ids_tests.cpp")
# A window over a ring, each slot once on a ring shorter than the window (P-237: FootPrint's fade, header only).
native_test(native_ring_window_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/ring_window_tests.cpp")
# The story events by id (P-189): read from the story progress table once at load; a table lacking one the code names
# is refused.
native_test(native_story_event_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/story_event_tests.cpp"
    "${game_src}/System/StoryEvent.cpp" "${game_src}/Util/Table.cpp" "${game_src}/Util/HashUtil.cpp"
    "${game_src}/Util/MemoryUtil.cpp" "${game_src}/System/NebulaFormat.c")
# P-204 (G8.4): two joint names whose hashes share their low 16 bits each find their own sound box.
native_test(native_name_match_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/name_match_tests.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/name_match_stubs.cpp" "${game_src}/GameAudio/AudSeKeeper.cpp" "${game_src}/Util/HashUtil.cpp")
# The scale an effect is asked for with holds while its emitter follows its host's (a Star Bit's twinkle did not), and the
# twinkle's size, length and fade: the game's own effect and particle files over stand-ins for the rest.
native_test(native_effect_scale_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/effect_scale_tests.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/effect_scale_stubs.cpp" "${game_src}/Util/EffectUtil.cpp" "${game_src}/Effect/MultiEmitterCallBack.cpp"
    "${game_src}/Effect/MultiEmitterAccess.cpp" "${game_src}/Effect/ParticleEmitter.cpp" "${game_src}/Particle/EmitterCore.cpp"
    "${game_src}/Particle/EmitterDynamics.cpp" "${game_src}/Particle/ExtraShape.cpp" "${game_src}/Particle/ParticleMath.cpp")
# The mod log's store: what it keeps, counts and says as a notice, from many threads too (tests/mods/modlog).
native_test(native_mod_log_store_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/../../tests/mods/modlog/store_test.cpp")
# P-232's faults in the save, and its records (G8.1a, G8.1b): the event values, a record's or an old chunk's read and the
# file's load, a file's room, two archive names with one hash, and two event flags with one save hash.
native_test(native_save_faults_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/save_faults_tests.cpp"
    "${game_src}/System/GameEventValueChecker.cpp" "${game_src}/System/BinaryDataChunkHolder.cpp"
    "${game_src}/System/GameEventFlagTable.cpp" "${game_src}/System/GameEventFlag.cpp"
    "${game_src}/System/GameEventFlagStorage.cpp" "${game_src}/Util/BitArray.cpp" "${game_src}/Util/HashUtil.cpp"
    "${game_src}/Util/MemoryUtil.cpp" "${game_src}/Util/StringUtil.cpp" "${game_src}/Util/TextString.cpp"
    "${game_src}/Util/TextRunBuffer.cpp" "${game_src}/System/NebulaFormat.c")
# The save as records (G8.1b): the galaxy record bounded by its room, and a version 4 Nebula.sav written at the step's
# base (data/save-v4, made by make_save_v4.cpp there) converted once to version 5 with every value equal. Console saves
# only through the importer (G8.1c): a Wii and a Switch GameData.bin (data/console-saves, made by make_console_saves.cpp
# at the same base) each converted once, by the import and at the start, every value equal.
native_test(native_save_records_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/save_records_tests.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/save_world.cpp" "${game_src}/System/SaveDataHandler.cpp" "${game_src}/System/UserFile.cpp"
    "${game_src}/System/GameDataHolder.cpp" "${game_src}/System/ConfigDataHolder.cpp" "${game_src}/System/ConfigDataMii.cpp"
    "${game_src}/System/ConfigDataMisc.cpp" "${game_src}/System/GameDataPlayerStatus.cpp"
    "${game_src}/System/StarPieceAlmsStorage.cpp" "${game_src}/System/GameEventValueChecker.cpp"
    "${game_src}/System/GameEventFlagStorage.cpp" "${game_src}/System/GameEventFlagTable.cpp"
    "${game_src}/System/GameEventFlag.cpp" "${game_src}/System/GameDataGalaxyStorage.cpp"
    "${game_src}/System/SpinDriverPathStorage.cpp" "${game_src}/System/LumaSaveChunk.cpp" "${game_src}/System/ModGalaxyChunk.cpp"
    "${game_src}/System/BinaryDataChunkHolder.cpp" "${game_src}/System/BinaryDataContentAccessor.cpp"
    "${game_src}/System/SaveDataFileAccessor.cpp" "${game_src}/Util/BitArray.cpp" "${game_src}/Util/HashUtil.cpp"
    "${game_src}/Util/MemoryUtil.cpp" "${game_src}/Util/StringUtil.cpp" "${game_src}/Util/TextString.cpp"
    "${game_src}/Util/TextRunBuffer.cpp" "${game_src}/System/NebulaFormat.c")
target_compile_definitions(native_save_records_tests PRIVATE
    NEBULA_SAVE_V4_FIXTURE="${CMAKE_CURRENT_LIST_DIR}/data/save-v4/Nebula.sav"
    NEBULA_CONSOLE_WII_FIXTURE="${CMAKE_CURRENT_LIST_DIR}/data/console-saves/Wii.GameData.sav"
    NEBULA_CONSOLE_SWITCH_FIXTURE="${CMAKE_CURRENT_LIST_DIR}/data/console-saves/Switch.GameData.sav")
# The record's tilt in the game's terms: the drivers' lean through the Star Ball's own steering, and a pointer's
# measures (P-282; the host's tilt.cpp, header only besides).
native_test(native_star_ball_tilt_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/star_ball_tilt_tests.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../runtime/src/tilt.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/math/src/nebula_math.c")
target_include_directories(native_star_ball_tilt_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../runtime/include")
# The Star Pointer's speed for the game's rules, the same on every screen shape (P-244).
native_test(native_star_pointer_rules_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/star_pointer_rules_tests.cpp"
    "${game_src}/Screen/StarPointerController.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/math/src/nebula_math.c")
# The kernel's growing table: entries never move, and a reader on another thread reads what the writer published.
native_test(native_grow_table_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/grow_table_tests.cpp")
# The main camera's cuts as draw.view counts them (Game/System/LumaMainCameraCuts.hpp, header only).
native_test(native_main_camera_cut_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/main_camera_cut_tests.cpp")
# A mod's cooked table checked cell by cell before it is read (Game/System/LumaTable.hpp, header only; M-088).
native_test(native_luma_table_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/luma_table_tests.cpp")
# A mod's text read as code points by the draw and ui services (Game/System/LumaTextPoints.hpp, header only; P-374).
native_test(native_luma_text_points_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/luma_text_points_tests.cpp")
# Switch RomFS extras (R1-R4): Assist Mode, Picture Book Chapter 10, OST Soundtrack table, and Help / Action Guide.
native_test(native_assist_mode_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/assist_mode_tests.cpp")
native_test(native_picture_book_ch10_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/picture_book_ch10_tests.cpp")
native_test(native_ost_table_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/ost_table_tests.cpp"
    "${game_src}/Screen/SoundtrackTable.cpp")
native_test(native_action_guide_tests SOURCES "${CMAKE_CURRENT_LIST_DIR}/action_guide_tests.cpp")

# The actors that draw for themselves (P-194): each file defining draw() const classed, each class's row fixed
# (tools/verify/self_draw_inventory.py), and the check's own planted faults refused.
add_test(NAME native_self_draw_inventory_check
    COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_LIST_DIR}/../../tools/verify/self_draw_inventory.py"
            "${CMAKE_CURRENT_LIST_DIR}/../..")
add_test(NAME native_self_draw_inventory_self_test
    COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_LIST_DIR}/../../tools/verify/self_draw_inventory.py" --self-test)
# What brings a thing back asks on every step whether its place is off the player's screen, and a group's members stay
# drawn in view as a model does (tools/verify/come_back_rules.py: every rule on what is seen has its line); the check's
# own planted faults refused.
add_test(NAME native_come_back_rules_check
    COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_LIST_DIR}/../../tools/verify/come_back_rules.py"
            "${CMAKE_CURRENT_LIST_DIR}/../..")
add_test(NAME native_come_back_rules_self_test
    COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_LIST_DIR}/../../tools/verify/come_back_rules.py" --self-test)

# The game's headers build from their own folder and the SDK a package carries (native/include/luma*) builds alone, as C11
# and C++20 with every warning an error (tools/check_sdk_headers.py), and the check's own planted faults refused.
add_test(NAME native_sdk_headers_check
    COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_LIST_DIR}/../../tools/check_sdk_headers.py"
            "${CMAKE_CURRENT_LIST_DIR}/../.." --cc "${CMAKE_C_COMPILER}")
add_test(NAME native_sdk_headers_self_test
    COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_LIST_DIR}/../../tools/check_sdk_headers.py" --self-test
            --cc "${CMAKE_C_COMPILER}")
# Every function Nebula's own game headers declare is named by some code (native/tools/unused_helpers.py): no helper or
# declaration outlives its last caller. The check's own planted faults refused.
add_test(NAME native_unused_helpers_check
    COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_LIST_DIR}/../tools/unused_helpers.py" --tree "${CMAKE_CURRENT_LIST_DIR}/../..")
add_test(NAME native_unused_helpers_self_test
    COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_LIST_DIR}/../tools/unused_helpers.py" --self-test)

# Windows 7 SP1 x64: the game modules import nothing Windows 7 lacks (tools/check_win7_imports.py). Not in a sanitizer
# build, whose modules import the sanitizer's runtime by design and never ship; the release build runs the check.
if(WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8 AND NOT NEBULA_SANITIZE)
    set(native_win7_modules "$<TARGET_FILE:smg_game>")
    if(TARGET smg_game_plain)
        list(APPEND native_win7_modules "$<TARGET_FILE:smg_game_plain>")
    endif()
    add_test(NAME native_win7_imports_check
        COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_LIST_DIR}/../../tools/check_win7_imports.py"
                ${native_win7_modules})
endif()
# Every test of this folder is named by tools/gate/unit-tests.tsv, the list the gate counts unit/game against
# (tools/gate/unit_list.py). On Linux and the Mac as well: what they build is in that list too.
add_test(NAME native_unit_list_check
    COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_LIST_DIR}/../../tools/gate/unit_list.py" --check unit/game
            --build "${CMAKE_BINARY_DIR}" --ctest "${CMAKE_CTEST_COMMAND}")
# Every test built with the game's arenas (NebulaArena.cpp, which defines operator new/delete as in the module) under
# the sanitizers, found by its own sources (a list kept by hand here missed native_quat_blend_tests, whose thread
# sanitizer build then did not link): on Windows the sanitizer runtime's own operators give way (N-1062); on Linux the
# address sanitizer's are weak and give way by themselves, the thread sanitizer's are not (its C++ runtime,
# tsan_new_delete.cpp), so the program is linked without that runtime and the arena's operators are the program's, as in
# the module (P-012). The last lines of this file: a test added below them would not be found.
if(NEBULA_SANITIZE)
    get_property(every_test DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
    set(arena_tests "")
    foreach(one_test IN LISTS every_test)
        get_target_property(one_source_list ${one_test} SOURCES)
        if(NOT one_source_list MATCHES "/System/NebulaArena\\.cpp")
            continue()
        endif()
        list(APPEND arena_tests ${one_test})
        if(WIN32)
            target_link_options(${one_test} PRIVATE LINKER:/force:multiple)
        elseif(NEBULA_SANITIZE MATCHES "thread")
            target_link_options(${one_test} PRIVATE -fno-sanitize-link-c++-runtime)
        endif()
    endforeach()
    if(NOT arena_tests)
        message(FATAL_ERROR "native/tests: no test was found built with the game's arenas (System/NebulaArena.cpp)")
    endif()
    list(LENGTH arena_tests arena_test_count)
    message(STATUS "native/tests: ${arena_test_count} tests built with the game's arenas: ${arena_tests}")
endif()
