cmake_minimum_required(VERSION 3.24)
project(Nebula VERSION 2.1.0 LANGUAGES C CXX)
# What the host computes for the game (a stick's position above all) is the same bits on every CPU: no multiply and
# add is fused into one rounding. Clang fuses them by default on CPUs with a fused multiply-add (arm64, and x86-64 at
# AVX2): a tablet's stick then differed from a computer's by one ulp, and its replay from the computer's (N-1064). The
# game module is built the same way (native/CMakeLists.txt). MSVC fuses none at /fp:precise without /fp:contract.
if(MSVC)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/clang:-ffp-contract=off>)
    endif()
else()
    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-ffp-contract=off>)
endif()

# The programs' debug information (crash dumps, the profiler): one PDB per program (/Zi), or inside each object (/Z7)
# when a compiler cache sits in front of the compiler (the push workflow's sccache), which cannot cache a shared PDB.
# The linker makes the same PDB either way.
if(CMAKE_CXX_COMPILER_LAUNCHER OR "$ENV{CMAKE_CXX_COMPILER_LAUNCHER}")
    set(NEBULA_MSVC_DEBUG_INFO /Z7)
else()
    set(NEBULA_MSVC_DEBUG_INFO /Zi)
endif()
include(cmake/nebula_options.cmake)
include(cmake/nebula_version.cmake)
nebula_version_define()

# Coverage builds (the gate's long run, tools/gate/coverage.py, N-1042): every program, library and test counts the lines
# and functions it runs (clang's source-based coverage), each process writing them where LLVM_PROFILE_FILE says when it
# ends (the host writes its counts itself: native/host/host_main.cpp). Clang-cl only; no optimizing across source files,
# and warnings stay warnings (clang names some that Microsoft's compiler does not; the gate's MSVC build keeps /WX).
option(NEBULA_COVERAGE "Count the lines and functions every program runs (clang-cl)" OFF)
if(NEBULA_COVERAGE)
    if(NOT (MSVC AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang"))
        message(FATAL_ERROR "NEBULA_COVERAGE needs clang-cl")
    endif()
    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-fprofile-instr-generate> $<$<COMPILE_LANGUAGE:C,CXX>:-fcoverage-mapping>)
    add_compile_definitions(NEBULA_COVERAGE=1)
    # The profile runtime from the compiler's own resource folder.
    execute_process(COMMAND "${CMAKE_CXX_COMPILER}" /clang:-print-resource-dir OUTPUT_VARIABLE nebula_clang_resources
                    OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE nebula_clang_resources_result)
    set(nebula_profile_runtime "${nebula_clang_resources}/lib/windows/clang_rt.profile-x86_64.lib")
    if(NOT nebula_clang_resources_result EQUAL 0 OR NOT EXISTS "${nebula_profile_runtime}")
        message(FATAL_ERROR "NEBULA_COVERAGE: no ${nebula_profile_runtime}")
    endif()
    link_libraries("${nebula_profile_runtime}")
endif()
# /WX beside /W4 in the targets below, except in a coverage build.
set(NEBULA_WARNINGS_AS_ERRORS $<$<NOT:$<BOOL:${NEBULA_COVERAGE}>>:/WX>)

# One build: a release and a test run use the same binaries (tools/release_check.ps1 checks the sources and the release).
# The standard library's bounds checks (array, vector, span, string_view subscripts and the like) in every host build: an
# index past the end stops the program at once, never reading or writing a neighbouring member.
if(MSVC)
    add_compile_definitions(_MSVC_STL_HARDENING=1)
endif()

# The Windows build: Nebula (D3D12) and, with NEBULA_VULKAN, NebulaVk. The game module is
# native/CMakeLists.txt; Android and Linux build from platform/sdl.
if(NOT WIN32)
    message(FATAL_ERROR "This build targets Windows x64; other platforms build from platform/sdl.")
endif()
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Nebula requires a 64-bit build.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# The mods importer's archive libraries (zlib, liblzma, libarchive), built once per build tree.
# The DirectX 12 Agility SDK's headers before the Windows SDK's, for every target (cmake/agility_sdk.cmake).
include(cmake/agility_sdk.cmake)
include(cmake/archive_deps.cmake)
# TLS (BoringSSL) and gzip answers for the net services (runtime/src/luma_net.cpp, net 1.3).
include(third_party/boringssl.cmake)
include(third_party/zlib_inflate.cmake)
include(third_party/libwebp.cmake)

# NVIDIA's runtime binaries (Streamline, DLSS) never enter the source tree: players install them themselves.
file(GLOB_RECURSE GALAXY_VENDOR_BINARIES "${CMAKE_SOURCE_DIR}/runtime/*nvngx*.dll"
     "${CMAKE_SOURCE_DIR}/runtime/*sl.*.dll" "${CMAKE_SOURCE_DIR}/third_party/*nvngx*.dll"
     "${CMAKE_SOURCE_DIR}/third_party/*sl.*.dll")
if(GALAXY_VENDOR_BINARIES)
    message(FATAL_ERROR "NVIDIA runtime binaries must not be in the source tree: ${GALAXY_VENDOR_BINARIES}")
endif()

if(MSVC)
    foreach(lang C CXX)
        string(REGEX REPLACE "(^| )/Ob[0-9]" "\\1/Ob3" CMAKE_${lang}_FLAGS_RELEASE "${CMAKE_${lang}_FLAGS_RELEASE}")
    endforeach()
    # Sources and narrow literals are UTF-8 whatever the build machine's code page.
    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/utf-8>)
    # The host's CPU level, whatever machine builds it. The package carries the host twice, like the game module
    # (native/build.ps1): AVX2 (x86-64-v3), and SSE4.2 (x86-64-v2, which Setup requires) from a second build tree
    # configured with NEBULA_HOST_BASELINE, named <program>-x86-64-v2.exe beside it. The AVX2 program's entry point
    # starts the SSE4.2 one where the CPU lacks x86-64-v3 (nebula_host_cpu_entry, native/host/host_entry_win32.cpp).
    option(NEBULA_HOST_BASELINE "Build the SSE4.2 host the AVX2 host starts on CPUs without x86-64-v3 (<program>-x86-64-v2.exe)" OFF)
    set(GALAXY_NATIVE_ISA "AVX2" CACHE STRING "Host CPU target: SSE2, SSE4.2, or AVX2")
    set_property(CACHE GALAXY_NATIVE_ISA PROPERTY STRINGS SSE2 SSE4.2 AVX2)
    string(TOUPPER "${GALAXY_NATIVE_ISA}" GALAXY_NATIVE_ISA)
    # AUTO: the value a build folder configured before the two builds holds (it chose AVX2 on an AVX2 build machine).
    if(GALAXY_NATIVE_ISA STREQUAL "AUTO")
        set(GALAXY_NATIVE_ISA "AVX2")
    endif()
    if(NEBULA_HOST_BASELINE)
        set(GALAXY_NATIVE_ISA "SSE4.2")
    endif()
    if(NOT GALAXY_NATIVE_ISA MATCHES "^(SSE2|SSE4\\.2|AVX2)$")
        message(FATAL_ERROR "GALAXY_NATIVE_ISA must be SSE2, SSE4.2, or AVX2")
    endif()
    message(STATUS "Nebula host CPU target: ${GALAXY_NATIVE_ISA}")
    # clang-cl takes the GCC spelling.
    if(GALAXY_NATIVE_ISA STREQUAL "AVX2")
        if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
            add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-mavx2>)
        else()
            add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/arch:AVX2>)
        endif()
    elseif(GALAXY_NATIVE_ISA STREQUAL "SSE4.2")
        if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
            add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-msse4.2> $<$<COMPILE_LANGUAGE:C,CXX>:-mpopcnt>)
        else()
            add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/arch:SSE4.2>)
        endif()
    endif()
endif()

# The host libraries' Release code: no RTTI; a function with a buffer checks its stack before it returns, and an indirect call goes to
# a function only (D-43). These libraries read strangers' files: mods, their archives and pictures, saves, the net's answers. The
# renderers' own code (galaxy_render and its back ends) is built without both; what they open of a stranger's (mods' pictures)
# is a library of its own with both (galaxy_picture_codecs).
function(galaxy_host_options target)
    if(MSVC)
        # A source file's name in the program (__FILE__) starts at the repository: no build machine's folders in what players get.
        file(TO_NATIVE_PATH "${CMAKE_SOURCE_DIR}/" source_folder)
        target_compile_options(${target} PRIVATE "$<$<CXX_COMPILER_ID:MSVC>:/d1trimfile:${source_folder}>")
        target_compile_options(${target} PRIVATE /GS /guard:cf /GR- /Oi $<$<CXX_COMPILER_ID:MSVC>:/favor:INTEL64>)
    endif()
endfunction()

# A host program's link: the table its libraries' indirect calls are checked by (galaxy_host_options). Not /CETCOMPAT: the guard that takes
# the game out of a mod's fault goes on at another place of the stack (native/host/luma_guard.cpp), which a shadow stack ends the
# program for.
function(nebula_host_guard_link target)
    if(MSVC)
        target_link_options(${target} PRIVATE /guard:cf)
    endif()
endfunction()

# Libraries only a movie (Media Foundation, D3D11 for its decoder) and a download (WinHTTP) call: loaded at that first
# call instead of before main. A library a back end does not import is
# skipped by the linker (LNK4199). Direct3D 12 and the Windows Runtime (Bluetooth LE controllers, switch2_ble_win.cpp) are
# delay-loaded so that the programs start on Windows 7, which has neither: renderer_d3d12.cpp says no card runs Direct3D 12
# there before its first call (the start goes on with the next renderer), and switch2_ble_win.cpp calls the Windows
# Runtime only where it is.
function(nebula_host_delay_loads target)
    if(MSVC)
        # And the FidelityFX libraries' SetThreadDescription, looked up (the file's comment; dxgi.dll is for their
        # CreateDXGIFactory2).
        target_sources(${target} PRIVATE native/host/windows7_imports_win32.cpp)
        target_link_options(${target} PRIVATE /DELAYLOAD:MF.dll /DELAYLOAD:MFPlat.dll /DELAYLOAD:MFReadWrite.dll /DELAYLOAD:d3d11.dll
            /DELAYLOAD:winhttp.dll /DELAYLOAD:d3d12.dll /DELAYLOAD:dxgi.dll /DELAYLOAD:api-ms-win-core-winrt-l1-1-0.dll
            /DELAYLOAD:api-ms-win-core-winrt-error-l1-1-1.dll /IGNORE:4199)
        target_link_libraries(${target} PRIVATE delayimp)
    endif()
endfunction()

# The Windows x64 host's two builds (GALAXY_NATIVE_ISA above). The AVX2 program enters at nebula_host_entry, compiled
# without the AVX2 option and without buffer security checks, which tests the CPU before the C runtime starts and runs
# <program>-x86-64-v2.exe where the CPU lacks x86-64-v3. The SSE4.2 tree names its program so; it needs no test.
# Every x64 host links the file: its nebula_run_sibling is also the Direct3D 12 host's hand-off to NebulaD11.
# Every Windows host is a window program: a start from Explorer, a shortcut or the starter opens no console window
# (host_main.cpp use_console). main stays the program's own entry, past the C runtime's start (mainCRTStartup).
function(nebula_host_cpu_entry target)
    if(MSVC)
        target_link_options(${target} PRIVATE /SUBSYSTEM:WINDOWS)
        nebula_host_guard_link(${target})
    endif()
    if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|x86_64)$")
        if(MSVC)
            target_link_options(${target} PRIVATE /ENTRY:mainCRTStartup)
        endif()
        return()
    endif()
    if(NOT TARGET nebula_host_entry)
        add_library(nebula_host_entry OBJECT native/host/host_entry_win32.cpp)
        target_include_directories(nebula_host_entry PRIVATE runtime/include)
        get_target_property(entry_options nebula_host_entry COMPILE_OPTIONS)
        list(FILTER entry_options EXCLUDE REGEX "arch:AVX2|-mavx2")
        list(APPEND entry_options /GS- ${NEBULA_MSVC_DEBUG_INFO})
        set_property(TARGET nebula_host_entry PROPERTY COMPILE_OPTIONS "${entry_options}")
    endif()
    target_link_libraries(${target} PRIVATE nebula_host_entry)
    if(NEBULA_HOST_BASELINE)
        set_target_properties(${target} PROPERTIES OUTPUT_NAME "${target}-x86-64-v2")
        get_target_property(link_options ${target} LINK_OPTIONS)
        list(TRANSFORM link_options REPLACE "^/PDBALTPATH:.*$" "/PDBALTPATH:${target}-x86-64-v2.pdb")
        set_property(TARGET ${target} PROPERTY LINK_OPTIONS "${link_options}")
        target_link_options(${target} PRIVATE /ENTRY:mainCRTStartup)
    elseif(GALAXY_NATIVE_ISA STREQUAL "AVX2")
        target_link_options(${target} PRIVATE /ENTRY:nebula_host_entry)
    else()
        target_link_options(${target} PRIVATE /ENTRY:mainCRTStartup)
    endif()
endfunction()

include_directories("${CMAKE_CURRENT_LIST_DIR}/native/include")

# The runtime's small libraries (shared with the unit tests' own project, tests/unit).
include(cmake/runtime_libs.cmake)

add_library(galaxy_native_host STATIC
    runtime/src/game_paths.cpp
    runtime/src/hidden_start.cpp
    runtime/src/whole_lines.cpp
    runtime/src/input/host_input.cpp
    runtime/src/input/controls_engine.cpp
    runtime/src/input/live_controls_engine.cpp
    runtime/src/input/co_star.cpp
    runtime/src/input/extension_devices.cpp
    runtime/src/input/key_positions_win32.cpp
    runtime/src/input/raw_mouse_win32.cpp
    runtime/src/input/rumble_route.cpp
    runtime/src/native_audio.cpp
    runtime/src/audio_device_wasapi.cpp
    runtime/src/mii_import.cpp
    runtime/src/mod_xml.cpp
    runtime/src/luma.cpp
    runtime/src/dev_session.cpp
    runtime/src/mod_log.cpp
    runtime/src/mod_check.cpp
    runtime/src/luma_game_store.cpp
    runtime/src/mod_screens.cpp
    runtime/src/mod_start_check.cpp
    runtime/src/luma_system.cpp
    runtime/src/luma_system_win32.cpp
    runtime/src/luma_mods.cpp
    runtime/src/luma_fs.cpp
    runtime/src/luma_net.cpp
    runtime/src/luma_net_reach.cpp
    runtime/src/luma_presence.cpp
    runtime/src/luma_assets.cpp
    runtime/src/luma_audio.cpp
    runtime/src/luma_capture.cpp
    runtime/src/luma_input.cpp
    runtime/src/mod_plugins.cpp
    runtime/src/game_module.cpp
    runtime/src/rt_game_bridge.cpp
    native/host/luma_guard.cpp
    native/host/crash_watch.cpp
    runtime/src/mods.cpp
    runtime/src/mod_consent.cpp
    runtime/src/texture_categories.cpp
    runtime/src/dolphin_pack.cpp
    runtime/src/mod_import.cpp
    runtime/src/mod_fetch.cpp
    runtime/src/vendor_download.cpp
    runtime/src/connectivity.cpp
    runtime/src/diag_report.cpp
    runtime/src/strict_json.cpp
    runtime/src/diag_seal.cpp
    runtime/src/crash_report.cpp
    runtime/src/discord_presence.cpp
    runtime/src/controller_hid.cpp
    runtime/src/switch2_ble_win.cpp
    runtime/src/wiimote_hid.cpp
    runtime/src/wiimote_link_win32.cpp
    # The home screen's update check (galaxy/update.h) over WinHTTP; Nebula Setup installs.
    runtime/src/update/update.cpp
    runtime/src/update/update_crypto.cpp
    runtime/src/update/update_transport_winhttp.cpp
    runtime/src/update/update_install_windows.cpp)
target_link_libraries(galaxy_native_host
    PUBLIC
        galaxy_runtime_abi
        galaxy_asset_store
        galaxy_runtime_settings
        galaxy_retro
        galaxy_native_input
        galaxy_audio_mixer
        galaxy_atomic_file
        galaxy_mii_formats
        nebula_archive
        nebula_bssl_ssl
        nebula_zinflate
        shell32
        bcrypt
        runtimeobject
        hid
        ole32
        setupapi
        cfgmgr32
        xinput9_1_0
)
galaxy_host_options(galaxy_native_host)
# The host's diagnostics report modes (diag_report.h).
target_compile_definitions(galaxy_native_host PUBLIC NEBULA_DIAG_REPORTS=1 NEBULA_UPDATE_CHECK=1)

# The same passes for the Vulkan renderer, compiled on the device (cmake/post_shader_sources.cmake).
include(cmake/post_shader_sources.cmake)
set(galaxy_post_embed_cpp "${CMAKE_CURRENT_BINARY_DIR}/generated/post_shader_embed.cpp")
galaxy_embed_post_sources("${galaxy_post_embed_cpp}" "${CMAKE_CURRENT_SOURCE_DIR}")

# Presentation post-processing passes (runtime/src/render/post_process.hlsl with
# the vendored SMAA and FidelityFX FSR 1 sources) are compiled by fxc at build
# time into bytecode headers, so the runtime never compiles them at startup.
find_program(GALAXY_FXC fxc
    HINTS "$ENV{WindowsSdkVerBinPath}x64" "$ENV{WindowsSdkBinPath}x64"
    REQUIRED)
set(galaxy_post_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/post_shaders")
file(MAKE_DIRECTORY "${galaxy_post_dir}")
set(galaxy_post_hlsl "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src/render/post_process.hlsl")
set(galaxy_smaa_hlsl "${CMAKE_CURRENT_SOURCE_DIR}/third_party/smaa/SMAA.hlsl")
set(galaxy_ffx_a_h "${CMAKE_CURRENT_SOURCE_DIR}/third_party/fidelityfx-fsr1/ffx_a.h")
set(galaxy_ffx_fsr1_h "${CMAKE_CURRENT_SOURCE_DIR}/third_party/fidelityfx-fsr1/ffx_fsr1.h")
foreach(galaxy_post_input
        "${galaxy_post_hlsl}" "${galaxy_smaa_hlsl}" "${galaxy_ffx_a_h}" "${galaxy_ffx_fsr1_h}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${galaxy_post_input}")
endforeach()
file(READ "${galaxy_post_hlsl}" galaxy_post_src)
file(READ "${galaxy_smaa_hlsl}" galaxy_smaa_src)
file(READ "${galaxy_ffx_a_h}" galaxy_ffx_a_src)
file(READ "${galaxy_ffx_fsr1_h}" galaxy_ffx_fsr1_src)
set(galaxy_post_headers "")
# One composed source and one bytecode header (g_<name>) per pass variant;
# `preset` is an SMAA_PRESET_* macro or "-", `library` smaa, fsr or none.
function(galaxy_post_shader name pass preset library stage entry)
    set(text "#define ${pass} 1\n")
    if(NOT preset STREQUAL "-")
        string(APPEND text "#define ${preset} 1\n")
    endif()
    string(APPEND text "#define POST_SECTION 1\n${galaxy_post_src}\n")
    if(library STREQUAL "smaa")
        string(APPEND text "${galaxy_smaa_src}\n")
    elseif(library STREQUAL "fsr")
        string(APPEND text "${galaxy_ffx_a_src}\n#undef POST_SECTION\n#define POST_SECTION 2\n"
            "${galaxy_post_src}\n${galaxy_ffx_fsr1_src}\n")
    endif()
    string(APPEND text "#undef POST_SECTION\n#define POST_SECTION 3\n${galaxy_post_src}\n")
    set(source "${galaxy_post_dir}/${name}.hlsl")
    file(WRITE "${source}.tmp" "${text}")
    configure_file("${source}.tmp" "${source}" COPYONLY)
    set(header "${galaxy_post_dir}/${name}.h")
    add_custom_command(OUTPUT "${header}"
        COMMAND "${GALAXY_FXC}" /nologo /T ${stage} /E ${entry} /O3 /Ges
            /Vn g_${name} /Fh "${header}" "${source}"
        DEPENDS "${source}"
        VERBATIM)
    set(galaxy_post_headers ${galaxy_post_headers} "${header}" PARENT_SCOPE)
endfunction()
galaxy_post_shader(post_fullscreen_vs PASS_RESAMPLE - none vs_5_0 VSMain)
galaxy_post_shader(post_resample_ps PASS_RESAMPLE - none ps_5_0 PSMain)
galaxy_post_shader(post_copy_ps PASS_COPY - none ps_5_0 PSMain)
galaxy_post_shader(post_fxaa_ps PASS_FXAA - none ps_5_0 PSMain)
galaxy_post_shader(post_fsr_easu_ps PASS_FSR_EASU - fsr ps_5_0 PSMain)
galaxy_post_shader(post_fsr_easu_half_ps PASS_FSR_EASU_HALF - fsr ps_5_0 PSMain)
galaxy_post_shader(post_fsr_rcas_ps PASS_FSR_RCAS - fsr ps_5_0 PSMain)
galaxy_post_shader(post_fsr_rcas_scaled_ps PASS_FSR_RCAS_SCALED - fsr ps_5_0 PSMain)
galaxy_post_shader(post_smaa_edges_vs PASS_SMAA_EDGES SMAA_PRESET_HIGH smaa vs_5_0 VSMain)
galaxy_post_shader(post_smaa_blend_vs PASS_SMAA_BLEND SMAA_PRESET_HIGH smaa vs_5_0 VSMain)
galaxy_post_shader(post_smaa_blend_ps PASS_SMAA_BLEND SMAA_PRESET_HIGH smaa ps_5_0 PSMain)
galaxy_post_shader(post_smaa_blend_keep_ps PASS_SMAA_BLEND_KEEP SMAA_PRESET_HIGH smaa ps_5_0 PSMain)
foreach(galaxy_smaa_preset LOW MEDIUM HIGH ULTRA)
    string(TOLOWER "${galaxy_smaa_preset}" galaxy_smaa_suffix)
    galaxy_post_shader(post_smaa_edges_ps_${galaxy_smaa_suffix}
        PASS_SMAA_EDGES SMAA_PRESET_${galaxy_smaa_preset} smaa ps_5_0 PSMain)
    galaxy_post_shader(post_smaa_weights_vs_${galaxy_smaa_suffix}
        PASS_SMAA_WEIGHTS SMAA_PRESET_${galaxy_smaa_preset} smaa vs_5_0 VSMain)
    galaxy_post_shader(post_smaa_weights_ps_${galaxy_smaa_suffix}
        PASS_SMAA_WEIGHTS SMAA_PRESET_${galaxy_smaa_preset} smaa ps_5_0 PSMain)
endforeach()

# Ambient occlusion (runtime/src/render/ambient_occlusion.hlsl), compiled by fxc like the post passes.
set(galaxy_ao_hlsl "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src/render/ambient_occlusion.hlsl")
set(galaxy_ao_headers "")
foreach(galaxy_ao_pass distance_cs:DepthCS:cs_5_0 occlusion_cs:AoCS:cs_5_0 ssao_cs:SsaoCS:cs_5_0 denoise_cs:DenoiseCS:cs_5_0
        apply_vs:ApplyVS:vs_5_0 apply_ps:ApplyPS:ps_5_0)
    string(REPLACE ":" ";" galaxy_ao_pair "${galaxy_ao_pass}")
    list(GET galaxy_ao_pair 0 galaxy_ao_name)
    list(GET galaxy_ao_pair 1 galaxy_ao_entry)
    list(GET galaxy_ao_pair 2 galaxy_ao_profile)
    set(galaxy_ao_header "${galaxy_post_dir}/ao_${galaxy_ao_name}.h")
    set(galaxy_ao_stage /DAO_GRAPHICS=1)
    if(galaxy_ao_profile MATCHES "^cs_")
        set(galaxy_ao_stage /DAO_COMPUTE=1)
    endif()
    add_custom_command(OUTPUT "${galaxy_ao_header}"
        COMMAND "${GALAXY_FXC}" /nologo /T ${galaxy_ao_profile} /E ${galaxy_ao_entry} /O3 /Ges ${galaxy_ao_stage}
            /DAO_PASS_${galaxy_ao_name}=1 /Vn g_ao_${galaxy_ao_name} /Fh "${galaxy_ao_header}" "${galaxy_ao_hlsl}"
        DEPENDS "${galaxy_ao_hlsl}"
        VERBATIM)
    list(APPEND galaxy_ao_headers "${galaxy_ao_header}")
endforeach()

# The wide scene's camera (runtime/src/render/scene_camera.hlsl), compiled by fxc like the post passes.
set(galaxy_camera_hlsl "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src/render/scene_camera.hlsl")
set(galaxy_camera_headers "")
foreach(galaxy_camera_pass meter_cs:MeterCS:cs_5_0:CAMERA_METER vs:CameraVS:vs_5_0:CAMERA_PLAIN ps:CameraPS:ps_5_0:CAMERA_PLAIN
        samples_ps:CameraPS:ps_5_0:CAMERA_SAMPLES resolve_ps:CameraResolvePS:ps_5_0:CAMERA_RESOLVE
        widen_ps:WidenPS:ps_5_0:CAMERA_PLAIN)
    string(REPLACE ":" ";" galaxy_camera_pair "${galaxy_camera_pass}")
    list(GET galaxy_camera_pair 0 galaxy_camera_name)
    list(GET galaxy_camera_pair 1 galaxy_camera_entry)
    list(GET galaxy_camera_pair 2 galaxy_camera_profile)
    list(GET galaxy_camera_pair 3 galaxy_camera_define)
    set(galaxy_camera_header "${galaxy_post_dir}/camera_${galaxy_camera_name}.h")
    add_custom_command(OUTPUT "${galaxy_camera_header}"
        COMMAND "${GALAXY_FXC}" /nologo /T ${galaxy_camera_profile} /E ${galaxy_camera_entry} /O3 /Ges
            /D${galaxy_camera_define}=1 /Vn g_camera_${galaxy_camera_name} /Fh "${galaxy_camera_header}" "${galaxy_camera_hlsl}"
        DEPENDS "${galaxy_camera_hlsl}"
        VERBATIM)
    list(APPEND galaxy_camera_headers "${galaxy_camera_header}")
endforeach()

# The compose pass (runtime/src/render/compose_rows.hlsl): a picture's rows from the list's joints and its cameras.
set(galaxy_compose_hlsl "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src/render/compose_rows.hlsl")
set(galaxy_compose_headers "${galaxy_post_dir}/compose_cs.h")
add_custom_command(OUTPUT "${galaxy_post_dir}/compose_cs.h"
    COMMAND "${GALAXY_FXC}" /nologo /T cs_5_0 /E ComposeCS /O3 /Ges /Vn g_compose_cs /Fh "${galaxy_post_dir}/compose_cs.h"
        "${galaxy_compose_hlsl}"
    DEPENDS "${galaxy_compose_hlsl}"
    VERBATIM)

# The game's bloom (runtime/src/render/game_bloom.hlsl), compiled by fxc like the post passes.
set(galaxy_bloom_hlsl "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src/render/game_bloom.hlsl")
set(galaxy_bloom_headers "")
foreach(galaxy_bloom_pass down_cs:DownCS:cs_5_0 box_cs:BoxCS:cs_5_0 blur_cs:BlurCS:cs_5_0
        composite_vs:CompositeVS:vs_5_0 composite_ps:CompositePS:ps_5_0 composite_add_ps:CompositeAddPS:ps_5_0)
    string(REPLACE ":" ";" galaxy_bloom_pair "${galaxy_bloom_pass}")
    list(GET galaxy_bloom_pair 0 galaxy_bloom_name)
    list(GET galaxy_bloom_pair 1 galaxy_bloom_entry)
    list(GET galaxy_bloom_pair 2 galaxy_bloom_profile)
    set(galaxy_bloom_header "${galaxy_post_dir}/bloom_${galaxy_bloom_name}.h")
    add_custom_command(OUTPUT "${galaxy_bloom_header}"
        COMMAND "${GALAXY_FXC}" /nologo /T ${galaxy_bloom_profile} /E ${galaxy_bloom_entry} /O3 /Ges
            /Vn g_bloom_${galaxy_bloom_name} /Fh "${galaxy_bloom_header}" "${galaxy_bloom_hlsl}"
        DEPENDS "${galaxy_bloom_hlsl}"
        VERBATIM)
    list(APPEND galaxy_bloom_headers "${galaxy_bloom_header}")
endforeach()

# dxc (the Windows SDK's), for the shaders compiled at build.
find_program(GALAXY_DXC dxc
    HINTS "$ENV{WindowsSdkVerBinPath}x64" "$ENV{WindowsSdkBinPath}x64"
    NO_DEFAULT_PATH)
if(NOT GALAXY_DXC)
    find_program(GALAXY_DXC dxc REQUIRED)
endif()

# The programs, compiled by dxc at build into one file (cmake/native_materials.cmake).
include(cmake/native_materials.cmake)
galaxy_program_blob(galaxy_programs_dxil dxil)

# The renderer's utility shaders, compiled at build (E-19): the player's machine compiles nothing.
add_executable(galaxy_utility_shaders tools/dev/utility_shaders.cpp runtime/src/render/renderer_common.cpp)
target_include_directories(galaxy_utility_shaders PRIVATE runtime/include)
target_compile_features(galaxy_utility_shaders PRIVATE cxx_std_20)
target_link_libraries(galaxy_utility_shaders PRIVATE d3dcompiler)
set(galaxy_utility_shader_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/utility_shaders")
file(MAKE_DIRECTORY "${galaxy_utility_shader_dir}")
add_custom_command(OUTPUT "${galaxy_utility_shader_dir}/utility_shaders_dxbc.h"
    COMMAND galaxy_utility_shaders "${galaxy_utility_shader_dir}/utility_shaders_dxbc.h"
    DEPENDS galaxy_utility_shaders VERBATIM)

# Mods' pictures (PNG, JPEG, DDS, WebP) are strangers' files. One build of what opens them serves every renderer, with the
# host's guards: its header (picture_codecs.h) names no GPU type, and a header that does is refused (NEBULA_GPU_NONE, gpu_api.h).
add_library(galaxy_picture_codecs STATIC runtime/src/render/texture_pack_codecs.cpp
    runtime/src/render/texture_pack_cache.cpp)
target_compile_definitions(galaxy_picture_codecs PRIVATE NEBULA_GPU_NONE=1)
target_link_libraries(galaxy_picture_codecs PUBLIC galaxy_runtime_abi PRIVATE nebula_webpdec galaxy_atomic_file)
galaxy_host_options(galaxy_picture_codecs)
galaxy_host_options(nebula_webpdec)

add_library(galaxy_render STATIC
    runtime/src/render/utility_shaders.cpp
    "${galaxy_utility_shader_dir}/utility_shaders_dxbc.h"
    runtime/src/render/render_api.cpp
    runtime/src/render/render_config.cpp
    runtime/src/render/device_memory.cpp
    runtime/src/render/renderer_choice.cpp
    runtime/src/render/renderer_check_win32.cpp
runtime/src/render/host_window_win32.cpp
    runtime/src/ui/menu_steps.cpp
    runtime/src/ui/native_settings.cpp
    runtime/src/ui/launcher.cpp
    runtime/src/ui/settings_model.cpp
    runtime/src/ui/settings_system_page.cpp
    runtime/src/ui/settings_benchmark_page.cpp
    runtime/src/ui/benchmark_menu.cpp
    runtime/src/ui/hdr_calibration.cpp
    runtime/src/ui/settings_advanced_page.cpp
    runtime/src/ui/settings_display_page.cpp
    runtime/src/ui/settings_access_page.cpp
    runtime/src/ui/settings_general_page.cpp
    runtime/src/ui/settings_retro_page.cpp
    runtime/src/ui/settings_graphics_page.cpp
    runtime/src/ui/settings_save_model.cpp
    runtime/src/ui/settings_transaction.cpp
    runtime/src/render/vblank_clock_win32.cpp
    runtime/src/render/renderer_d3d12.cpp
    runtime/src/render/renderer_d3d12_display.cpp
    runtime/src/render/renderer_common.cpp
    runtime/src/render/screenshot.cpp
    runtime/src/render/gpu_upload_ring.cpp
    runtime/src/render/release_worker.cpp
    runtime/src/render/galaxy_select.cpp
    runtime/src/benchmark_recommend.cpp
    runtime/src/benchmark.cpp
    runtime/src/benchmark_stats.cpp
    runtime/src/benchmark_results.cpp
    runtime/src/benchmark_compare.cpp
    runtime/src/render/window_owner.cpp
    runtime/src/render/texture_store.cpp
    runtime/src/render/texture_pack.cpp
    runtime/src/render/movie_playback.cpp
    runtime/src/render/movie_upscale.cpp
    runtime/src/render/frame_snapshot.cpp
    runtime/src/movie_video.cpp
    runtime/src/render/gpu_texture_backend_d3d12.cpp
    runtime/src/render/gpu_placed_textures.cpp
    runtime/src/render/frame_pass.cpp
    runtime/src/render/mod_shaders.cpp
    runtime/src/render/mod_shader_build.cpp
    runtime/src/render/mod_shader_compile_d3d12.cpp
    runtime/src/render/mod_post.cpp
    runtime/src/render/display_outputs.cpp
    runtime/src/render/display_backend_win32.cpp
    runtime/src/render/xr/xr_bridge.cpp
    runtime/src/render/mod_post_d3d12.cpp
    runtime/src/render/post_process.cpp
    runtime/src/render/post_process_settings.cpp
    ${galaxy_post_headers}
    runtime/src/render/ambient_occlusion.cpp
    ${galaxy_ao_headers}
    runtime/src/render/scene_camera.cpp
    ${galaxy_camera_headers}
    runtime/src/render/compose_rows_d3d12.cpp
    ${galaxy_compose_headers}
    runtime/src/render/game_bloom.cpp
    ${galaxy_bloom_headers}
    runtime/src/render/temporal_upscaler.cpp
    runtime/src/render/xess_library.cpp
    runtime/src/render/xess_upscaler.cpp
    runtime/src/render/streamline_bridge.cpp
    runtime/src/render/vendor_latency.cpp
    runtime/src/render/vendor_latency_d3d12.cpp
    runtime/src/render/fsr_frame_generation.cpp
    runtime/src/render/frame_interpolation.cpp
    runtime/src/render/display_modes.cpp
    runtime/src/render/os_hdr.cpp
    runtime/src/render/render_core.cpp
    runtime/src/render/frame_schedule.cpp
    runtime/src/render/gpu_drains.cpp
    runtime/src/render/present_slots.cpp
    runtime/src/render/gpu_pass_times.cpp
    runtime/src/render/affine.cpp
    runtime/src/render/core/compose_plan.cpp
    runtime/src/render/core/draw_walker.cpp
    runtime/src/render/core/display_walk.cpp
    runtime/src/render/core/pairing.cpp
    runtime/src/render/core/pipelines.cpp
    runtime/src/render/core/program_table.cpp
    runtime/src/render/core/registries.cpp
    runtime/src/render/core/pipelines_d3d12.cpp
    runtime/src/frame_telemetry.cpp
    runtime/src/perf_hint.cpp
    runtime/src/pacing.cpp
    runtime/src/pacing_recorder.cpp
)
target_compile_definitions(galaxy_render PRIVATE NEBULA_DISPLAY_BACKEND=1)
target_include_directories(galaxy_render PUBLIC runtime/src)
target_include_directories(galaxy_render PRIVATE "${galaxy_utility_shader_dir}" runtime/src/render)
# AMD FSR 3 (cmake/fidelityfx.cmake).
include(cmake/fidelityfx.cmake)
target_link_libraries(galaxy_render PRIVATE nebula_fidelityfx)
# The renderer check reads the Vulkan headers in every Windows build (cmake/vulkan_headers.cmake).
include(cmake/vulkan_headers.cmake)
target_link_libraries(galaxy_render PRIVATE nebula_vulkan_headers)
# OpenXR 1.1.65 headers (svc.xr, render/xr/xr_bridge.cpp): the runtime is loaded at run time, nothing is linked.
target_include_directories(galaxy_render SYSTEM PRIVATE third_party/openxr/include)
target_link_libraries(galaxy_render PUBLIC galaxy_asset_store)
# Intel XeSS headers (Intel Simplified Software License, third_party/xess): the runtime loads the signed library from a vendor folder at run time.
target_include_directories(galaxy_render SYSTEM PRIVATE third_party/xess/include)
# NVIDIA Streamline 2.14.1 headers (MIT, third_party/streamline) for DLSS: the
# runtime loads the signed binaries from the user's vendor folder at run time.
# Empty builds the runtime without DLSS.
set(GALAXY_STREAMLINE_SDK "${CMAKE_SOURCE_DIR}/third_party/streamline" CACHE PATH "Streamline SDK 2.14.1 directory (headers in include/)")
if(GALAXY_STREAMLINE_SDK)
    target_include_directories(galaxy_render SYSTEM PRIVATE "${GALAXY_STREAMLINE_SDK}/include")
    target_compile_definitions(galaxy_render PRIVATE GALAXY_WITH_STREAMLINE=1)
endif()
# HD movie replacements decode through Media Foundation (movie_playback.cpp).
target_link_libraries(galaxy_render PRIVATE mfplat mfreadwrite mfuuid d3d11)
# The game window's cloak until its first picture (window_owner.cpp).
target_link_libraries(galaxy_render PRIVATE dwmapi)
target_link_libraries(galaxy_render PRIVATE galaxy_picture_codecs)
target_link_libraries(galaxy_render
    PUBLIC
        galaxy_save_transfer
        galaxy_native_host
        galaxy_runtime_abi
        galaxy_runtime_settings
        galaxy_host_pointer_events
        d3d12
        dxgi
)
target_compile_definitions(
    galaxy_render
    PRIVATE
        GALAXY_WITH_STREAMLINE_BRIDGE=$<BOOL:${GALAXY_WITH_STREAMLINE_BRIDGE}>
)
target_include_directories(galaxy_render
    PRIVATE
        "${galaxy_post_dir}"
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/smaa"
        "${CMAKE_CURRENT_SOURCE_DIR}/native/include"
)
if(MSVC)
    target_compile_options(galaxy_render PRIVATE /GS- /GR- /Oi $<$<CXX_COMPILER_ID:MSVC>:/favor:INTEL64>)
endif()

# The native game's windowed host (native/host): runs the game module that native/CMakeLists.txt builds with clang
# (smg_game.dll, beside the executable or --module) on Nebula's renderer.
add_executable(Nebula native/host/host_main.cpp runtime/src/frame_phase.cpp)
if(WIN32)
    enable_language(RC)
endif()
include(cmake/nebula_file_details.cmake)
nebula_file_details(Nebula Nebula.exe "Nebula" ICON "${CMAKE_CURRENT_SOURCE_DIR}/installer/assets/nebula.ico" DPI_MANIFEST)
target_sources(Nebula PRIVATE ${galaxy_programs_dxil})
target_include_directories(Nebula PRIVATE native/include runtime/include)
target_compile_definitions(Nebula PRIVATE NEBULA_HOST_RENDERER=1 NEBULA_HOST_D3D12=1 _CRT_SECURE_NO_WARNINGS)
target_compile_features(Nebula PRIVATE cxx_std_20)
target_link_libraries(Nebula PRIVATE galaxy_render galaxy_save_files galaxy_asset_store dwmapi)
nebula_agility_runtime(Nebula)
if(MSVC)
    # The program's identity and the Windows versions it supports, merged into the linker's manifest (which names the
    # execution level, asInvoker); the DPI and path settings are nebula_game.manifest's.
    target_sources(Nebula PRIVATE native/host/nebula_host.manifest)
    # Symbols for crash dumps and the thread profiler; code generation is unchanged.
    target_compile_options(Nebula PRIVATE ${NEBULA_MSVC_DEBUG_INFO})
    target_link_options(Nebula PRIVATE /DEBUG /OPT:REF /OPT:ICF /PDBALTPATH:Nebula.pdb)
endif()
nebula_host_cpu_entry(Nebula)
nebula_host_delay_loads(Nebula)

option(NEBULA_HOST_IPO "Optimize the host libraries across source files in Release builds" ON)
# Settings > ADVANCED (any galaxy, the Grand Stars) in every run: test builds only. A release shows it in dev mode only.
option(NEBULA_TEST_TOOLS "Show the testing tools in Settings without dev mode (test builds, never a release)" OFF)
if(NEBULA_TEST_TOOLS)
    add_compile_definitions(NEBULA_TEST_TOOLS=1)
endif()
set(nebula_host_ipo_effective OFF)
if(NEBULA_HOST_IPO AND NOT NEBULA_COVERAGE)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT nebula_host_ipo_supported OUTPUT nebula_host_ipo_error LANGUAGES CXX)
    if(nebula_host_ipo_supported)
        foreach(target galaxy_native_host galaxy_render galaxy_picture_codecs galaxy_native_input galaxy_host_pointer_events
                galaxy_runtime_settings galaxy_atomic_file galaxy_audio_mixer galaxy_mii_formats)
            set_property(TARGET ${target} PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
        endforeach()
        set(nebula_host_ipo_effective ON)
    else()
        message(STATUS "Host IPO unavailable: ${nebula_host_ipo_error}")
    endif()
endif()
message(STATUS "Host Release IPO: ${nebula_host_ipo_effective}")

# The unit tests every desktop system runs (cmake/unit_tests.cmake); the tests of Windows code and of the renderers
# follow.
include(cmake/unit_tests.cmake)
# The tools' own checks: the program tools (tools/dev/dev_tools_test.py, P-308), and the text table holding every text
# the host hands the menu, in every language (tools/nebula_text.py --check, P-160), and the check that its English reads
# plainly (tools/nebula_text_prose_test.py).
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_test(NAME galaxy_dev_tools_tests
    COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/dev/dev_tools_test.py")
if(WIN32)  # the edit-to-run build (tools/dev/fast_build.py)
    add_test(NAME galaxy_fast_build_tests
        COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/dev/fast_build_test.py")
endif()
add_test(NAME galaxy_text_check COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/nebula_text.py" --check)
add_test(NAME galaxy_text_prose_tests
    COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/nebula_text_prose_test.py")

set(rt runtime/src)
set(render_src runtime/src/render)
# The native water engine's core (runtime/src/render/water; audit 03 §4-§6 and §11): the bodies' boundary-clipped
# surfaces, the waves' CPU reference, the per-frame planners, the NFLD v1 stage pak's loader and the async compute
# plan. No GPU code; its shaders are runtime/shaders/water. The sources are listed by water_sources.cmake.
include(${render_src}/water/water_sources.cmake)
add_library(galaxy_water STATIC ${GALAXY_WATER_SOURCES})
target_include_directories(galaxy_water PUBLIC runtime/include)
target_compile_features(galaxy_water PUBLIC cxx_std_20)
if(MSVC)
    target_compile_options(galaxy_water PRIVATE /W4 ${NEBULA_WARNINGS_AS_ERRORS} /permissive- /EHsc)
endif()
# Its tests: T1 (Beach Bowl's rim), T4 (the player zone), T15 (IceStep), T17 (the stagger), T18 (R1), NFLD golden
# parity with the cook, the compute plan's invariants, the TLAS snap and the ring BLAS slots, each with its planted
# fault refused.
galaxy_test(galaxy_water_tests SOURCES ${GALAXY_WATER_TEST_SOURCES} LIBS galaxy_water)
# The shader guard reads the water's and the clear layer's shaders from the source tree.
target_compile_definitions(galaxy_water_tests PRIVATE GALAXY_WATER_SHADER_ROOT="${GALAXY_WATER_SHADER_ROOT}")
# One water contact followed from the pass to the surface, without the game (water_probe_d3d12.cpp): built when asked for.
if(WIN32)
    add_executable(galaxy_water_probe EXCLUDE_FROM_ALL ${render_src}/water/water_probe_d3d12.cpp)
    target_link_libraries(galaxy_water_probe PRIVATE galaxy_water d3d12 dxgi)
    if(MSVC)
        target_compile_options(galaxy_water_probe PRIVATE /W4 /permissive- /EHsc)
    endif()
endif()
# The update core of the desktop hosts (runtime/src/update), with a stand-in transport and platform, and the notice's
# answers through the launcher (launcher.cpp).
galaxy_test(galaxy_update_tests SOURCES ${rt}/update/update.cpp ${rt}/update/update_crypto.cpp ${rt}/ui/launcher.cpp ${rt}/update/update_tests.cpp
    LIBS galaxy_atomic_file shell32 ARGS "${CMAKE_CURRENT_SOURCE_DIR}/installer/release-public-key.xml")
target_compile_definitions(galaxy_update_tests PRIVATE NEBULA_UPDATE_CHECK=1)
# The net services through a kernel of the test's own: redirects between two servers, a pipe's rights, the address rules.
galaxy_test(galaxy_luma_fs_tests SOURCES ${rt}/luma_fs_tests.cpp LIBS galaxy_native_host)
galaxy_test(galaxy_luma_capture_tests SOURCES ${rt}/luma_capture_tests.cpp LIBS galaxy_native_host)
galaxy_test(galaxy_luma_input_tests SOURCES ${rt}/luma_input_tests.cpp LIBS galaxy_native_host)
# A raw device's reports and its end, closed by its mod from inside its own event (C-13).
galaxy_test(galaxy_raw_reports_tests SOURCES ${rt}/raw_reports_tests.cpp)
target_include_directories(galaxy_raw_reports_tests PRIVATE native/include)
# The import and save threads of the menu: each of their steps runs and answers whatever the one before it threw (C-14).
galaxy_test(galaxy_guarded_steps_tests SOURCES ${rt}/guarded_steps_tests.cpp)
galaxy_test(galaxy_luma_net_tests SOURCES ${rt}/luma_net_tests.cpp LIBS galaxy_native_host)
target_compile_definitions(galaxy_luma_net_tests PRIVATE NET_CERTIFICATES="${CMAKE_CURRENT_SOURCE_DIR}/tests/mods/net/mods/net-http/certs")
# What the validator is given by the game.
galaxy_test(galaxy_mod_check_tests SOURCES ${rt}/mod_check_tests.cpp LIBS galaxy_native_host)
target_include_directories(galaxy_mod_check_tests PRIVATE ${rt})
# A mod's reload through the host's loader, with a real library and a stand-in for the game module.
add_library(galaxy_mod_reload_test_mod MODULE ${rt}/mod_reload_test_mod.cpp)
galaxy_test(galaxy_mod_reload_tests SOURCES ${rt}/mod_reload_tests.cpp LIBS galaxy_native_host)
target_compile_definitions(galaxy_mod_reload_tests PRIVATE TEST_MOD_LIBRARY="$<TARGET_FILE:galaxy_mod_reload_test_mod>")
add_dependencies(galaxy_mod_reload_tests galaxy_mod_reload_test_mod)
galaxy_test(galaxy_live_controls_engine_tests SOURCES ${rt}/input/live_controls_engine_tests.cpp LIBS galaxy_native_host)
galaxy_test(galaxy_input_hotplug_tests SOURCES ${rt}/input/input_hotplug_tests.cpp LIBS galaxy_native_host)
# A controller's feel settings: read, written, held to their ranges, stepped by the page, the trigger threshold its own.
galaxy_test(galaxy_stick_feel_tests SOURCES ${rt}/input/stick_feel_tests.cpp LIBS galaxy_native_host)
galaxy_test(galaxy_raw_mouse_win32_tests SOURCES ${rt}/input/raw_mouse_win32_tests.cpp LIBS galaxy_native_host)
galaxy_test(galaxy_key_positions_win32_tests SOURCES ${rt}/input/key_positions_win32_tests.cpp
    ${rt}/input/key_positions_win32.cpp LIBS user32)
galaxy_test(galaxy_windows_power_tests SOURCES ${rt}/windows_power_tests.cpp)
galaxy_test(galaxy_windows_child_tests SOURCES ${rt}/windows_child_tests.cpp)
# A library's path of any length (windows_paths.h library_path): one 300 and one 255 characters deep, its import beside it (the probe
# and its dependency, windows_paths_probe.cpp), loads (RTQA-019).
add_library(galaxy_paths_probe_dep SHARED ${rt}/windows_paths_probe.cpp)
target_compile_definitions(galaxy_paths_probe_dep PRIVATE GALAXY_PATHS_PROBE_DEP)
add_library(galaxy_paths_probe SHARED ${rt}/windows_paths_probe.cpp)
target_link_libraries(galaxy_paths_probe PRIVATE galaxy_paths_probe_dep)
galaxy_test(galaxy_windows_paths_tests SOURCES ${rt}/windows_paths_tests.cpp
    ARGS "$<TARGET_FILE:galaxy_paths_probe>" "$<TARGET_FILE:galaxy_paths_probe_dep>")
add_dependencies(galaxy_windows_paths_tests galaxy_paths_probe)
# Windows Setup's file helpers (installer/native common.cpp and archive.cpp, P-121), compiled as Setup compiles them
# (installer/build-native-setup.ps1) with a stand-in build_info.h: a tree deleted with a file held leaks no handle, an
# archive's entry is extracted past MAX_PATH, a file's hash is streamed whole at the 1 MiB read's edges.
set(setup_test_gen "${CMAKE_CURRENT_BINARY_DIR}/setup-tests")
file(CONFIGURE OUTPUT "${setup_test_gen}/build_info.h" CONTENT [=[
#pragma once
namespace nebula::build {
inline constexpr const wchar_t kVersion[] = L"0.0.0-test";
inline constexpr const wchar_t kFileVersion[] = L"0.0.0.0";
inline constexpr const wchar_t kCommit[] = L"test";
inline constexpr const wchar_t kRepository[] = L"test/test";
inline constexpr const wchar_t kReleasePublicKeyXml[] = L"";
inline constexpr unsigned kStoreVersion = 0;
inline constexpr long long kRoomNeeded = 1;
}
]=])
add_library(nebula_setup_test_miniz STATIC third_party/miniz/miniz.c)
target_include_directories(nebula_setup_test_miniz PUBLIC third_party/miniz)
if(MSVC)
    target_compile_options(nebula_setup_test_miniz PRIVATE /W0)
endif()
galaxy_test(galaxy_setup_helpers_tests SOURCES installer/native/setup_helpers_tests.cpp installer/native/common.cpp
    installer/native/archive.cpp LIBS nebula_setup_test_miniz bcrypt shell32 ole32 advapi32 winhttp)
target_include_directories(galaxy_setup_helpers_tests PRIVATE installer/native runtime/include "${setup_test_gen}")
target_compile_definitions(galaxy_setup_helpers_tests PRIVATE UNICODE _UNICODE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_compile_options(galaxy_setup_helpers_tests PRIVATE /utf-8 /Zc:__cplusplus)
# Setup's engine, installing, updating, restoring and uninstalling on throwaway folders (D-02, D-03): three programs, each with a package of
# its own as Setup carries one (the files setup_engine.cpp requires, stand-ins but for the importer), and the first drives the others.
if(MSVC)
    enable_language(RC)
    file(READ installer/native/setup_engine.cpp setup_engine_text)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS installer/native/setup_engine.cpp)
    string(REGEX MATCH "kNativeFiles\\[\\] = {[^}]*}" setup_package_list "${setup_engine_text}")
    string(REGEX MATCHALL "L\"[^\"]+\"" setup_package_names "${setup_package_list}")
    list(LENGTH setup_package_names setup_package_count)
    if(setup_package_count LESS 20)
        message(FATAL_ERROR "installer/native/setup_engine.cpp: kNativeFiles was not found (${setup_package_count} names)")
    endif()
    foreach(setup_package "2.0.0 40" "2.1.0 64" "2.0.1 40")
        string(REPLACE " " ";" setup_package "${setup_package}")
        list(GET setup_package 0 setup_version)
        list(GET setup_package 1 setup_store)
        # 2.1.0 asks for more room than any drive has: its check refuses exactly where it would pack the game.
        if(setup_version STREQUAL "2.1.0")
            set(setup_room 1152921504606846976)
        else()
            set(setup_room 300000000)
        endif()
        string(REPLACE "." "_" setup_tag "${setup_version}")
        set(setup_gen "${setup_test_gen}/${setup_tag}")
        file(CONFIGURE OUTPUT "${setup_gen}/build_info.h" @ONLY CONTENT [=[
#pragma once
namespace nebula::build {
inline constexpr const wchar_t kVersion[] = L"@setup_version@";
inline constexpr const wchar_t kFileVersion[] = L"@setup_version@.0";
inline constexpr const wchar_t kCommit[] = L"test";
inline constexpr const wchar_t kRepository[] = L"test/test";
inline constexpr const wchar_t kReleasePublicKeyXml[] = L"";
inline constexpr unsigned kStoreVersion = @setup_store@;
inline constexpr long long kRoomNeeded = @setup_room@;
}
]=])
        foreach(setup_name IN LISTS setup_package_names)
            string(REGEX REPLACE "^L\"|\"$" "" setup_name "${setup_name}")
            string(REGEX REPLACE "[\\]+" "/" setup_name "${setup_name}")
            file(CONFIGURE OUTPUT "${setup_gen}/payload/app/${setup_name}" CONTENT "stand-in ${setup_version} ${setup_name}\n")
        endforeach()
        file(CONFIGURE OUTPUT "${setup_gen}/payload/start/Nebula.exe" CONTENT "stand-in starter\n")
        add_executable(nebula_setup_test_importer_${setup_tag} installer/native/setup_test_importer.cpp)
        add_library(nebula_setup_test_library_${setup_tag} SHARED installer/native/setup_test_importer.cpp)
        target_compile_definitions(nebula_setup_test_library_${setup_tag} PRIVATE NEBULA_TEST_LIBRARY)
        foreach(setup_part nebula_setup_test_importer_${setup_tag} nebula_setup_test_library_${setup_tag})
            target_compile_definitions(${setup_part} PRIVATE NEBULA_TEST_STORE=${setup_store} UNICODE _UNICODE)
            target_compile_features(${setup_part} PRIVATE cxx_std_20)
            set_property(TARGET ${setup_part} PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        endforeach()
        add_custom_command(OUTPUT "${setup_gen}/payload.zip"
            COMMAND "${CMAKE_COMMAND}" -E copy "$<TARGET_FILE:nebula_setup_test_importer_${setup_tag}>" app/nebula-import.exe
            COMMAND "${CMAKE_COMMAND}" -E copy "$<TARGET_FILE:nebula_setup_test_library_${setup_tag}>" app/nebula_import.dll
            COMMAND "${CMAKE_COMMAND}" -E tar cf ../payload.zip --format=zip app start
            DEPENDS nebula_setup_test_importer_${setup_tag} nebula_setup_test_library_${setup_tag} installer/native/setup_engine.cpp
            WORKING_DIRECTORY "${setup_gen}/payload" VERBATIM)
        file(CONFIGURE OUTPUT "${setup_gen}/payload.rc" CONTENT "PAYLOAD RCDATA \"payload.zip\"\n")
        set_source_files_properties("${setup_gen}/payload.rc" PROPERTIES OBJECT_DEPENDS "${setup_gen}/payload.zip")
        set(setup_program nebula_setup_test_${setup_tag})
        set(setup_sources installer/native/setup_engine_tests.cpp installer/native/setup_engine.cpp installer/native/ownership.cpp
            installer/native/common.cpp installer/native/archive.cpp installer/native/text.cpp "${setup_gen}/payload.rc")
        set(setup_libraries nebula_setup_test_miniz bcrypt shell32 ole32 advapi32 winhttp user32 uuid)
        if(setup_version STREQUAL "2.0.0")
            set(setup_program galaxy_setup_engine_tests)
            galaxy_test(${setup_program} SOURCES ${setup_sources} LIBS ${setup_libraries}
                ARGS --with "$<TARGET_FILE:nebula_setup_test_2_1_0>" "$<TARGET_FILE:nebula_setup_test_2_0_1>")
        else()
            add_executable(${setup_program} ${setup_sources})
            target_compile_features(${setup_program} PRIVATE cxx_std_20)
            target_link_libraries(${setup_program} PRIVATE ${setup_libraries})
            target_compile_options(${setup_program} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/W4> $<$<COMPILE_LANGUAGE:CXX>:/permissive-> /EHsc)
            add_dependencies(galaxy_setup_engine_tests ${setup_program})
        endif()
        target_include_directories(${setup_program} PRIVATE "${setup_gen}" installer/native runtime/include)
        target_compile_definitions(${setup_program} PRIVATE UNICODE _UNICODE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
        target_compile_options(${setup_program} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/utf-8> $<$<COMPILE_LANGUAGE:CXX>:/Zc:__cplusplus>)
    endforeach()
endif()
# The x64 host's start of a program in its place, every call it makes checked (native/host/host_entry_win32.cpp
# nebula_run_sibling, P-273).
if(CMAKE_SIZEOF_VOID_P EQUAL 8 AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|x86_64)$")
    galaxy_test(galaxy_buffer_guard_tests SOURCES native/host/buffer_guard_tests.cpp)
    galaxy_host_options(galaxy_buffer_guard_tests)
    nebula_host_guard_link(galaxy_buffer_guard_tests)
    galaxy_test(galaxy_run_sibling_tests SOURCES native/host/run_sibling_tests.cpp native/host/host_entry_win32.cpp)
endif()
# The SDK download's inflate of one read: an exactly filled buffer is no failure (galaxy/inflate_chunk.h, P-287).
galaxy_test(galaxy_inflate_chunk_tests SOURCES ${rt}/inflate_chunk_tests.cpp LIBS nebula_zinflate)
# The settings menu's view per page: the same rows on every ask, and an ask's time (P-088).
galaxy_test(galaxy_native_settings_view_tests SOURCES ${rt}/ui/native_settings_view_tests.cpp LIBS galaxy_render)
# Ray tracing turned on without its denoiser's plug-in: the question, the download from a server of the test's, the restart.
galaxy_test(galaxy_native_settings_denoiser_tests SOURCES ${rt}/ui/native_settings_denoiser_tests.cpp LIBS galaxy_render)
# The MODS page with Dev Mode's toolkit: its row, the mod it stands in for, and its page without REMOVE or BLOCK.
# The menu steps a mod UI test is written in (tools/lumacore/luma_test.py), on real mods in a folder of its own.
galaxy_test(galaxy_menu_steps_tests SOURCES ${rt}/ui/menu_steps_tests.cpp LIBS galaxy_render)
target_compile_definitions(galaxy_menu_steps_tests PRIVATE MODS_TESTS_DIR="${galaxy_root}/tests/mods"
    TEXT_TABLE="${galaxy_root}/localization/NebulaText.tsv")
galaxy_test(galaxy_native_settings_mods_tests SOURCES ${rt}/ui/native_settings_mods_tests.cpp LIBS galaxy_render)
target_compile_definitions(galaxy_native_settings_mods_tests PRIVATE MODS_FIXTURES_DIR="${galaxy_root}/runtime/tests")
# The player's screenshots (F2): the key's rule and way through the menu, the file's name, size and writing.
galaxy_test(galaxy_screenshot_tests SOURCES ${rt}/render/screenshot_tests.cpp LIBS galaxy_render)
# Every setting of galaxy/ui/settings_keys.inc from its row to the files and back, all or nothing.
galaxy_test(galaxy_settings_transaction_tests SOURCES ${rt}/ui/settings_transaction_tests.cpp LIBS galaxy_render)
target_compile_definitions(galaxy_settings_transaction_tests PRIVATE
    SETTINGS_TABLE="${CMAKE_CURRENT_SOURCE_DIR}/${rt}/ui/settings_table.tsv")
# What must not compile (runtime/src/ui/refused): a settings member with no line in the list, a setter called without
# Apply's token, a token made or kept. allowed.cpp does the same things rightly and must compile.
if(MSVC)
    set(refused_compile "${CMAKE_CXX_COMPILER}" /nologo /Zs /std:c++20 /EHsc /permissive- /utf-8 /DNOMINMAX
        "/I${CMAKE_CURRENT_SOURCE_DIR}/runtime/include" "/I${CMAKE_CURRENT_SOURCE_DIR}/native/include")
else()
    set(refused_compile "${CMAKE_CXX_COMPILER}" -fsyntax-only -std=c++20 "-I${CMAKE_CURRENT_SOURCE_DIR}/runtime/include"
        "-I${CMAKE_CURRENT_SOURCE_DIR}/native/include")
endif()
string(REPLACE ";" "\\;" refused_include "INCLUDE=$ENV{INCLUDE}")
add_test(NAME galaxy_settings_refused_allowed_tests COMMAND ${refused_compile} "${CMAKE_CURRENT_SOURCE_DIR}/${rt}/ui/refused/allowed.cpp")
set_tests_properties(galaxy_settings_refused_allowed_tests PROPERTIES ENVIRONMENT "${refused_include}")
function(galaxy_refused name words)
    add_test(NAME galaxy_settings_refused_${name}_tests COMMAND ${refused_compile}
        "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src/ui/refused/${name}.cpp")
    set_tests_properties(galaxy_settings_refused_${name}_tests PROPERTIES ENVIRONMENT "${refused_include}"
        PASS_REGULAR_EXPRESSION "${words}")
endfunction()
set(refused_engine "only_apply_writes_settings_make_the_change_in_the_settings_draft")
galaxy_refused(member_without_setting "Choices has a member with no SETTING")
galaxy_refused(render_setter_without_token "${refused_engine}")
galaxy_refused(runtime_setter_without_token "${refused_engine}")
galaxy_refused(mods_setter_without_token "set_mods")
galaxy_refused(token_made "private")
galaxy_refused(token_kept "deleted function|deleted constructor")
# Run benchmark: started from its question, refused with its reason under a mod's live pause.
galaxy_test(galaxy_benchmark_menu_tests SOURCES ${rt}/ui/benchmark_menu_tests.cpp LIBS galaxy_render)
target_compile_definitions(galaxy_benchmark_menu_tests PRIVATE
    NEBULA_BENCHMARK_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/tools/telemetry/testdata/benchmark.json"
    NEBULA_BENCHMARK_PLAYED_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/tools/telemetry/testdata/benchmark_played.json")
galaxy_test(galaxy_picked_files_tests SOURCES ${rt}/ui/picked_files_tests.cpp)
# The Mods > Log page's rows: one finding of each platform's code is one row (galaxy/ui/log_groups.h).
galaxy_test(galaxy_log_groups_tests SOURCES ${rt}/ui/log_groups_tests.cpp)
# The screen's occlusion not drawn: held off after misses in a row, so the game's own shade is drawn (render/core/ao_misses.h).
galaxy_test(galaxy_ao_misses_tests SOURCES ${rt}/render/core/ao_misses_tests.cpp)
galaxy_test(galaxy_settings_graphics_page_tests SOURCES ${rt}/ui/settings_graphics_page_tests.cpp
    ${rt}/ui/settings_graphics_page.cpp ${rt}/ui/settings_model.cpp LIBS galaxy_render)
# AMD's and Intel's low latency through the one pacer (galaxy/render/vendor_latency.h), on a stand-in vendor.
galaxy_test(galaxy_vendor_latency_tests SOURCES ${rt}/render/vendor_latency_tests.cpp LIBS galaxy_render)
# The HDR calibration's steps, with the renderer library's levels and patterns.
galaxy_test(galaxy_hdr_calibration_tests SOURCES ${rt}/ui/hdr_calibration_tests.cpp LIBS galaxy_render)
# The downloader of DLSS, XeSS and the denoiser over a zip served from memory, the denoiser's also from a server on 127.0.0.1.
galaxy_test(galaxy_vendor_download_tests SOURCES ${rt}/vendor_download_tests.cpp LIBS galaxy_render
    ARGS "$<TARGET_FILE:galaxy_paths_probe>" "$<TARGET_FILE:galaxy_paths_probe_dep>")
add_dependencies(galaxy_vendor_download_tests galaxy_paths_probe)
galaxy_test(galaxy_os_hdr_tests SOURCES ${rt}/render/os_hdr_tests.cpp LIBS galaxy_render)
galaxy_test(galaxy_window_owner_tests SOURCES ${render_src}/window_owner_tests.cpp ${render_src}/window_owner.cpp)
target_link_libraries(galaxy_window_owner_tests PRIVATE dwmapi)
set_tests_properties(galaxy_window_owner_tests PROPERTIES TIMEOUT 20)
# The frame counts' shared memory for outside readers (frame_telemetry.cpp: Windows only; elsewhere it publishes nothing).
galaxy_test(galaxy_frame_telemetry_tests SOURCES ${rt}/frame_telemetry_tests.cpp ${rt}/frame_telemetry.cpp)
# Renderer core code that reads the GPU types (galaxy/render/gpu_types.h: Direct3D 12's here, with no backend chosen).
galaxy_test(galaxy_core_pairing_tests SOURCES ${render_src}/core/pairing_tests.cpp ${render_src}/core/pairing.cpp
    ${render_src}/core/compose_reference.cpp
    ${render_src}/frame_interpolation.cpp ${render_src}/affine.cpp)
target_include_directories(galaxy_core_pairing_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src" "${CMAKE_CURRENT_SOURCE_DIR}/native/include")
# A draw pass recorded at a list's first picture and replayed by its later ones (pass_replay.h, header-only; G2.8): a
# replay names the picture's own addresses. Its ops are the renderer's GPU types, the Windows build's; the culling rule
# is tested on every system (galaxy_pass_cull_tests).
galaxy_test(galaxy_pass_replay_tests SOURCES ${render_src}/core/pass_replay_tests.cpp)
target_include_directories(galaxy_pass_replay_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src")

# Additions a build asks for at configure, as a list of CMake files (-DNEBULA_EXTRA_CMAKE=<file>;...), each included
# here after the product's targets and galaxy_test. A build that passes none builds the product and its unit tests only.
set(NEBULA_EXTRA_CMAKE "" CACHE STRING "CMake files included after the product's targets")
foreach(extra IN LISTS NEBULA_EXTRA_CMAKE)
    get_filename_component(extra "${extra}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    include("${extra}")
endforeach()

# Tests of the renderer library.
foreach(name render_config gpu_sampler texture_pack texture_pack_cache movie_playback frame_pass post_process render_core_host compose_rows)
    galaxy_test(galaxy_${name}_tests SOURCES ${render_src}/${name}_tests.cpp LIBS galaxy_render)
endforeach()
# A pack's and a mod's pictures through each renderer's own library, as its program loads them. The shared decoder's object
# goes first: where it and the renderer both hold an inline function, the linker keeps the decoder's (its worst choice).
galaxy_test(galaxy_pack_pictures_d3d12_tests
    SOURCES $<TARGET_OBJECTS:galaxy_picture_codecs> ${render_src}/pack_pictures_tests.cpp LIBS galaxy_render)
# Where the frame generation report goes with its frame is read from the render core's source.
target_compile_definitions(galaxy_render_config_tests PRIVATE
    GALAXY_RENDER_CORE_CPP="${CMAKE_CURRENT_SOURCE_DIR}/runtime/src/render/render_core.cpp")
# The CPU compose the walk made until R5.8: the reference the compose pass is held to (render/core/compose_reference.h).
target_sources(galaxy_render_core_host_tests PRIVATE ${render_src}/core/compose_reference.cpp)
target_sources(galaxy_compose_rows_tests PRIVATE ${render_src}/core/compose_reference.cpp)
# The HDR10 last write's true black is the CPU's (post_process.hlsl HdrRolloff, read as text).
target_compile_definitions(galaxy_post_process_tests PRIVATE GALAXY_POST_PROCESS_HLSL="${galaxy_post_hlsl}")
# The pictures the mod check reads with the same answers (crates/nebula-import cook/pack_texture.rs).
target_compile_definitions(galaxy_texture_pack_tests PRIVATE MODS_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/runtime/tests"
    NEBULA_PACK_PICTURES="${CMAKE_CURRENT_SOURCE_DIR}/crates/nebula-import/data/pack-pictures")
# The import check of P-059 (R2.3): every texture record of a store judged by the runtime against the cook's bit. It
# needs a disc's game.pak, so it is built with the tests and run by hand, not by ctest.
add_executable(galaxy_authored_levels_check ${render_src}/authored_levels_check.cpp)
target_include_directories(galaxy_authored_levels_check PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/runtime/include")
target_compile_features(galaxy_authored_levels_check PRIVATE cxx_std_20)
target_link_libraries(galaxy_authored_levels_check PRIVATE galaxy_runtime_abi galaxy_render)
if(MSVC)
    target_compile_options(galaxy_authored_levels_check PRIVATE /W4 ${NEBULA_WARNINGS_AS_ERRORS} /permissive- /EHsc)
endif()
# The tests compile their own small shaders; the program itself never compiles any.
target_link_libraries(galaxy_frame_pass_tests PRIVATE d3dcompiler)

if(MSVC)
    foreach(target galaxy_render galaxy_picture_codecs galaxy_runtime_settings galaxy_atomic_file
            galaxy_host_pointer_events galaxy_native_input galaxy_native_host galaxy_audio_mixer)
        target_compile_options(${target} PRIVATE /W4 ${NEBULA_WARNINGS_AS_ERRORS} /permissive- /EHsc)
    endforeach()
endif()

# The Vulkan backend: NebulaVk, its library and tests; dependencies from
# cmake/vulkan_deps.cmake.
option(NEBULA_VULKAN "Build the Vulkan backend" OFF)
if(NEBULA_VULKAN)
    include(cmake/vulkan_deps.cmake)

    # The native materials' SPIR-V (cmake/native_materials.cmake): the renderer's HLSL front end (shader_compile_vk.cpp)
    # run at build by this tool.
    add_executable(galaxy_native_spirv tools/dev/native_spirv.cpp runtime/src/render/vk/shader_compile_vk.cpp)
    target_include_directories(galaxy_native_spirv PRIVATE runtime/include)
    target_compile_features(galaxy_native_spirv PRIVATE cxx_std_20)
    target_link_libraries(galaxy_native_spirv PRIVATE nebula_vulkan_deps nebula_shader_compiler)
    galaxy_program_blob(galaxy_programs_spirv spirv)

    # The renderer's other shaders' SPIR-V (E-19; tools/dev/utility_spirv.cpp).
    add_executable(galaxy_utility_spirv tools/dev/utility_spirv.cpp runtime/src/render/vk/shader_compile_vk.cpp
        runtime/src/render/renderer_common.cpp ${galaxy_post_embed_cpp})
    target_include_directories(galaxy_utility_spirv PRIVATE runtime/include)
    target_compile_features(galaxy_utility_spirv PRIVATE cxx_std_20)
    target_link_libraries(galaxy_utility_spirv PRIVATE nebula_vulkan_deps nebula_shader_compiler)
    set(galaxy_utility_spirv_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/utility_spirv")
    file(MAKE_DIRECTORY "${galaxy_utility_spirv_dir}")
    add_custom_command(OUTPUT "${galaxy_utility_spirv_dir}/utility_spirv_data.h"
        COMMAND galaxy_utility_spirv "${galaxy_utility_spirv_dir}/utility_spirv_data.h"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/dev/spirv_index_check.py" --remove
            "${galaxy_utility_spirv_dir}/utility_spirv_data.h"
        DEPENDS galaxy_utility_spirv "${CMAKE_CURRENT_SOURCE_DIR}/tools/dev/spirv_index_check.py" VERBATIM)


    # The barriers round a mod's own GPU commands (native_call_pass.h) on a software Direct3D 12 device and as Vulkan's
    # commands are given them, and which pictures draw a mod's traced shape (core/traced_shapes.h).
    if(WIN32)
        galaxy_test(galaxy_native_call_pass_tests SOURCES ${render_src}/native_call_pass_tests.cpp LIBS nebula_vulkan_deps)
        target_include_directories(galaxy_native_call_pass_tests PRIVATE runtime/src native/include)
        target_link_libraries(galaxy_native_call_pass_tests PRIVATE d3d12 dxgi)
    endif()

    # galaxy_render on Vulkan: the API-neutral renderer sources with the Vulkan renderer, pipeline cache and texture backend.
    add_library(galaxy_render_vk STATIC
        runtime/src/render/render_api.cpp
            runtime/src/render/render_config.cpp
            runtime/src/render/device_memory.cpp
            runtime/src/render/renderer_choice.cpp
            runtime/src/render/renderer_check_win32.cpp
runtime/src/render/host_window_win32.cpp
    runtime/src/ui/menu_steps.cpp
    runtime/src/ui/native_settings.cpp
    runtime/src/ui/launcher.cpp
    runtime/src/ui/settings_model.cpp
    runtime/src/ui/settings_system_page.cpp
    runtime/src/ui/settings_benchmark_page.cpp
    runtime/src/ui/benchmark_menu.cpp
    runtime/src/ui/hdr_calibration.cpp
    runtime/src/ui/settings_advanced_page.cpp
    runtime/src/ui/settings_display_page.cpp
    runtime/src/ui/settings_access_page.cpp
    runtime/src/ui/settings_general_page.cpp
    runtime/src/ui/settings_retro_page.cpp
    runtime/src/ui/settings_graphics_page.cpp
    runtime/src/ui/settings_save_model.cpp
    runtime/src/ui/settings_transaction.cpp
        runtime/src/render/vblank_clock_win32.cpp
        runtime/src/render/renderer_common.cpp
        runtime/src/render/screenshot.cpp
        runtime/src/render/gpu_upload_ring.cpp
        runtime/src/render/release_worker.cpp
        runtime/src/render/window_owner.cpp
        runtime/src/render/texture_store.cpp
        runtime/src/render/texture_pack.cpp
        runtime/src/render/movie_playback.cpp
        runtime/src/render/movie_upscale.cpp
        runtime/src/render/frame_snapshot.cpp
        runtime/src/movie_video.cpp
        runtime/src/render/frame_pass.cpp
        runtime/src/render/post_process_settings.cpp
        runtime/src/render/display_modes.cpp
        runtime/src/render/os_hdr.cpp
            runtime/src/render/render_core.cpp
            runtime/src/render/frame_schedule.cpp
            runtime/src/render/gpu_drains.cpp
            runtime/src/render/gpu_pass_times.cpp
        runtime/src/render/affine.cpp
        runtime/src/render/core/compose_plan.cpp
        runtime/src/render/core/draw_walker.cpp
        runtime/src/render/core/display_walk.cpp
        runtime/src/render/core/pairing.cpp
        runtime/src/render/core/pipelines.cpp
        runtime/src/render/core/program_table.cpp
        runtime/src/render/core/registries.cpp
        runtime/src/render/core/pipelines_vk.cpp
        runtime/src/render/core/encoder_vk.cpp
        runtime/src/render/galaxy_select.cpp
        runtime/src/benchmark_recommend.cpp
        runtime/src/benchmark.cpp
        runtime/src/benchmark_stats.cpp
        runtime/src/benchmark_results.cpp
        runtime/src/benchmark_compare.cpp
        runtime/src/render/frame_interpolation.cpp
        runtime/src/render/streamline_bridge.cpp
        runtime/src/render/vendor_latency.cpp
        runtime/src/frame_telemetry.cpp
        runtime/src/perf_hint.cpp
        runtime/src/pacing.cpp
        runtime/src/pacing_recorder.cpp
        runtime/src/render/vk/vk_context.cpp
        runtime/src/render/vk/vk_layers.cpp
        runtime/src/render/vk/device_quirks_vk.cpp
        runtime/src/render/vk/vk_libraries.cpp
        runtime/src/render/vk/utility_spirv.cpp
        "${galaxy_utility_spirv_dir}/utility_spirv_data.h"
        runtime/src/render/vk/texture_backend_vk.cpp
        runtime/src/render/mod_shaders.cpp
        runtime/src/render/mod_shader_build.cpp
        runtime/src/render/vk/mod_shader_compile_vk.cpp
        runtime/src/render/mod_post.cpp
        runtime/src/render/display_outputs.cpp
        runtime/src/render/xr/xr_bridge.cpp
        runtime/src/render/vk/mod_post_vk.cpp
        runtime/src/render/vk/mod_shader_present_vk.cpp
        runtime/src/render/vk/shader_compile_vk.cpp
        runtime/src/render/vk/compile_journal.cpp
        runtime/src/render/vk/display_vk.cpp
        runtime/src/render/vk/renderer_vk.cpp
        runtime/src/render/present_slots.cpp
        runtime/src/render/vk/renderer_vk_frame.cpp
        runtime/src/render/vk/post_process_vk.cpp
        runtime/src/render/vk/game_bloom_vk.cpp
        runtime/src/render/vk/ambient_occlusion_vk.cpp
        runtime/src/render/vk/temporal_upscaler_vk.cpp
        runtime/src/render/vk/sgsr2_vk.cpp
        runtime/src/render/vk/streamline_vk.cpp
        runtime/src/render/vk/vendor_latency_vk.cpp
        runtime/src/render/vk/ffx_vk_forward.cpp
        runtime/src/render/vk/fsr_frame_generation_vk.cpp
        runtime/src/render/xess_library.cpp
        runtime/src/render/vk/scene_camera_vk.cpp
        runtime/src/render/vk/compose_rows_vk.cpp
        runtime/src/render/vk/surface_win32.cpp)
    target_include_directories(galaxy_render_vk PUBLIC runtime/include)
    target_include_directories(galaxy_render_vk PUBLIC runtime/src)
    target_include_directories(galaxy_render_vk PRIVATE "${galaxy_utility_spirv_dir}")
    target_include_directories(galaxy_render_vk PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/smaa"
        "${CMAKE_CURRENT_SOURCE_DIR}/native/include")
    target_compile_features(galaxy_render_vk PUBLIC cxx_std_20)
    target_link_libraries(galaxy_render_vk PUBLIC galaxy_asset_store)
    target_include_directories(galaxy_render_vk SYSTEM PRIVATE third_party/openxr/include)
    target_include_directories(galaxy_render_vk SYSTEM PRIVATE third_party/xess/include "${GALAXY_STREAMLINE_SDK}/include")
    target_compile_definitions(galaxy_render_vk PRIVATE GALAXY_STREAMLINE_VK=1)
    if(NEBULA_FSR3)
        nebula_fidelityfx_vulkan("${vulkan_headers_SOURCE_DIR}/include")
        target_link_libraries(galaxy_render_vk PRIVATE nebula_fidelityfx_vk)
    endif()
    target_link_libraries(galaxy_render_vk PRIVATE nebula_shader_compiler)
    target_link_libraries(galaxy_render_vk PRIVATE galaxy_picture_codecs)
    target_link_libraries(galaxy_render_vk
        PUBLIC
            nebula_vulkan_deps
            galaxy_save_transfer
            galaxy_native_host
            galaxy_runtime_abi
            galaxy_runtime_settings
            galaxy_host_pointer_events)
    if(MSVC)
        target_compile_options(galaxy_render_vk PRIVATE /GS- /GR- /Oi $<$<CXX_COMPILER_ID:MSVC>:/favor:INTEL64>)
    endif()
    if(WIN32)
        target_link_libraries(galaxy_render_vk PRIVATE mfplat mfreadwrite mfuuid d3d11 dwmapi)
        # svc.display's windows (display_outputs.cpp has the empty backend where there are none).
        target_sources(galaxy_render_vk PRIVATE runtime/src/render/display_backend_win32.cpp
            runtime/src/render/vk/display_window_win32.cpp)
        target_compile_definitions(galaxy_render_vk PRIVATE NEBULA_DISPLAY_BACKEND=1)
    endif()

    add_executable(NebulaVk native/host/host_main.cpp runtime/src/frame_phase.cpp)
    nebula_file_details(NebulaVk Nebula.exe "Nebula" ICON "${CMAKE_CURRENT_SOURCE_DIR}/installer/assets/nebula.ico" DPI_MANIFEST)
    target_sources(NebulaVk PRIVATE ${galaxy_programs_spirv})
    target_include_directories(NebulaVk PRIVATE native/include runtime/include)
    target_compile_definitions(NebulaVk PRIVATE NEBULA_HOST_RENDERER=1 _CRT_SECURE_NO_WARNINGS)
    target_link_libraries(NebulaVk PRIVATE dwmapi galaxy_render_vk galaxy_save_files galaxy_asset_store)
    if(MSVC)
        target_sources(NebulaVk PRIVATE native/host/nebula_host.manifest)
        target_compile_options(NebulaVk PRIVATE ${NEBULA_MSVC_DEBUG_INFO})
        target_link_options(NebulaVk PRIVATE /DEBUG /OPT:REF /OPT:ICF /PDBALTPATH:NebulaVk.pdb)
    endif()
    nebula_host_cpu_entry(NebulaVk)
    nebula_host_delay_loads(NebulaVk)

    galaxy_test(galaxy_pack_pictures_vk_tests
        SOURCES $<TARGET_OBJECTS:galaxy_picture_codecs> runtime/src/render/pack_pictures_tests.cpp LIBS galaxy_render_vk)
    # The Vulkan pipeline cache file name (device_quirks_vk.cpp driver_key).
    galaxy_test(galaxy_vk_driver_key_tests SOURCES runtime/src/render/vk/driver_key_tests.cpp
        runtime/src/render/vk/device_quirks_vk.cpp runtime/src/render/vk/vk_libraries.cpp
        LIBS nebula_vulkan_deps)
    # The stage interface of the HLSL front end's modules (shader_compile_vk.h): a pixel stage keeps every varying it
    # declares, so a pair that shares one Varyings has no output the pixel stage does not take (OutputNotConsumed).
    galaxy_test(galaxy_vk_stage_interface_tests SOURCES runtime/src/render/vk/stage_interface_tests.cpp
        runtime/src/render/vk/shader_compile_vk.cpp LIBS nebula_vulkan_deps nebula_shader_compiler)
endif()

# The Direct3D 11 backend (runtime/include/galaxy/render/d3d11/renderer_d3d11.h): NebulaD11, for the Windows
# adapters Direct3D 12 passes over. The API-neutral renderer sources (the Vulkan library's), the Direct3D 11 renderer and
# its parts, the programs for shader model 5.0 (compile_programs.py dxbc) and the utility shaders (utility_shaders sm50).
option(NEBULA_D3D11 "Build the Direct3D 11 backend" OFF)
if(NEBULA_D3D11)
    galaxy_program_blob(galaxy_programs_dxbc dxbc)
    set(galaxy_utility_sm50_dir "${galaxy_utility_shader_dir}/sm50")
    file(MAKE_DIRECTORY "${galaxy_utility_sm50_dir}")
    add_custom_command(OUTPUT "${galaxy_utility_sm50_dir}/utility_shaders_dxbc.h"
        COMMAND galaxy_utility_shaders "${galaxy_utility_sm50_dir}/utility_shaders_dxbc.h" sm50
        DEPENDS galaxy_utility_shaders VERBATIM)
    file(GLOB galaxy_render_d3d11_backend CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src/render/d3d11/*.cpp")
    add_library(galaxy_render_d3d11 STATIC
        runtime/src/render/render_api.cpp
        runtime/src/render/render_config.cpp
        runtime/src/render/device_memory.cpp
        runtime/src/render/renderer_choice.cpp
        runtime/src/render/renderer_check_win32.cpp
        runtime/src/render/host_window_win32.cpp
        runtime/src/ui/menu_steps.cpp
        runtime/src/ui/native_settings.cpp
        runtime/src/ui/settings_model.cpp
        runtime/src/ui/settings_system_page.cpp
        runtime/src/ui/settings_benchmark_page.cpp
        runtime/src/ui/benchmark_menu.cpp
        runtime/src/ui/hdr_calibration.cpp
        runtime/src/ui/settings_advanced_page.cpp
        runtime/src/ui/settings_display_page.cpp
        runtime/src/ui/settings_access_page.cpp
        runtime/src/ui/settings_general_page.cpp
        runtime/src/ui/settings_retro_page.cpp
        runtime/src/ui/settings_graphics_page.cpp
        runtime/src/ui/settings_save_model.cpp
        runtime/src/ui/settings_transaction.cpp
        runtime/src/ui/launcher.cpp
        runtime/src/render/vblank_clock_win32.cpp
        runtime/src/render/renderer_common.cpp
        runtime/src/render/screenshot.cpp
        runtime/src/render/gpu_upload_ring.cpp
        runtime/src/render/release_worker.cpp
        runtime/src/render/window_owner.cpp
        runtime/src/render/texture_store.cpp
        runtime/src/render/texture_pack.cpp
        runtime/src/render/movie_playback.cpp
        runtime/src/render/movie_upscale.cpp
        runtime/src/render/frame_snapshot.cpp
        runtime/src/movie_video.cpp
        runtime/src/render/frame_pass.cpp
        runtime/src/render/post_process_settings.cpp
        runtime/src/render/display_modes.cpp
        runtime/src/render/os_hdr.cpp
        runtime/src/render/render_core.cpp
        runtime/src/render/frame_schedule.cpp
        runtime/src/render/gpu_drains.cpp
        runtime/src/render/present_slots.cpp
        runtime/src/render/gpu_pass_times.cpp
        runtime/src/render/affine.cpp
        runtime/src/render/core/compose_plan.cpp
        runtime/src/render/core/draw_walker.cpp
        runtime/src/render/core/display_walk.cpp
        runtime/src/render/core/pairing.cpp
        runtime/src/render/core/pipelines.cpp
        runtime/src/render/core/program_table.cpp
        runtime/src/render/core/registries.cpp
        runtime/src/render/core/pipelines_d3d11.cpp
        runtime/src/render/galaxy_select.cpp
        runtime/src/benchmark_recommend.cpp
        runtime/src/benchmark.cpp
        runtime/src/benchmark_stats.cpp
        runtime/src/benchmark_results.cpp
        runtime/src/benchmark_compare.cpp
        runtime/src/render/frame_interpolation.cpp
        runtime/src/render/streamline_bridge.cpp
        runtime/src/render/vendor_latency.cpp
        runtime/src/render/xess_library.cpp
        runtime/src/frame_telemetry.cpp
        runtime/src/perf_hint.cpp
        runtime/src/pacing.cpp
        runtime/src/pacing_recorder.cpp
        runtime/src/render/mod_shaders.cpp
        runtime/src/render/mod_shader_build.cpp
        runtime/src/render/mod_post.cpp
        runtime/src/render/display_outputs.cpp
        runtime/src/render/display_backend_win32.cpp
        runtime/src/render/xr/xr_bridge.cpp
        ${galaxy_render_d3d11_backend}
        "${galaxy_utility_sm50_dir}/utility_shaders_dxbc.h"
        ${galaxy_post_headers}
        ${galaxy_ao_headers}
        ${galaxy_camera_headers}
        ${galaxy_compose_headers}
        ${galaxy_bloom_headers})
    target_include_directories(galaxy_render_d3d11 PUBLIC runtime/include runtime/src)
    target_include_directories(galaxy_render_d3d11 PRIVATE "${galaxy_utility_shader_dir}" runtime/src/render "${galaxy_post_dir}"
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/smaa" "${CMAKE_CURRENT_SOURCE_DIR}/native/include")
    target_include_directories(galaxy_render_d3d11 SYSTEM PRIVATE third_party/xess/include "${GALAXY_STREAMLINE_SDK}/include")
    target_compile_features(galaxy_render_d3d11 PUBLIC cxx_std_20)
    target_compile_definitions(galaxy_render_d3d11 PUBLIC NEBULA_GPU_D3D11=1)
    target_compile_definitions(galaxy_render_d3d11 PRIVATE NEBULA_DISPLAY_BACKEND=1)
    target_link_libraries(galaxy_render_d3d11 PRIVATE nebula_vulkan_headers)
    target_include_directories(galaxy_render_d3d11 SYSTEM PRIVATE third_party/openxr/include)
    target_link_libraries(galaxy_render_d3d11 PRIVATE galaxy_picture_codecs)
    target_link_libraries(galaxy_render_d3d11
        PUBLIC
            galaxy_asset_store
            galaxy_save_transfer
            galaxy_native_host
            galaxy_runtime_abi
            galaxy_runtime_settings
            galaxy_host_pointer_events
            d3d11
            dxgi
            dxguid
        PRIVATE
            mfplat mfreadwrite mfuuid dwmapi)
    if(MSVC)
        target_compile_options(galaxy_render_d3d11 PRIVATE /GS- /GR- /Oi $<$<CXX_COMPILER_ID:MSVC>:/favor:INTEL64> /W4 ${NEBULA_WARNINGS_AS_ERRORS}
                               /permissive- /EHsc)
    endif()

    add_executable(NebulaD11 native/host/host_main.cpp runtime/src/frame_phase.cpp)
    nebula_file_details(NebulaD11 Nebula.exe "Nebula" ICON "${CMAKE_CURRENT_SOURCE_DIR}/installer/assets/nebula.ico" DPI_MANIFEST)
    target_sources(NebulaD11 PRIVATE ${galaxy_programs_dxbc})
    target_include_directories(NebulaD11 PRIVATE native/include runtime/include)
    target_compile_definitions(NebulaD11 PRIVATE NEBULA_HOST_RENDERER=1 _CRT_SECURE_NO_WARNINGS)
    target_compile_features(NebulaD11 PRIVATE cxx_std_20)
    target_link_libraries(NebulaD11 PRIVATE dwmapi galaxy_render_d3d11 galaxy_save_files galaxy_asset_store)
    if(MSVC)
        target_sources(NebulaD11 PRIVATE native/host/nebula_host.manifest)
        target_compile_options(NebulaD11 PRIVATE ${NEBULA_MSVC_DEBUG_INFO})
        target_link_options(NebulaD11 PRIVATE /DEBUG /OPT:REF /OPT:ICF /PDBALTPATH:NebulaD11.pdb)
    endif()
    # Both CPU levels like the other hosts (NebulaD11-x86-64-v2.exe from the baseline tree).
    nebula_host_cpu_entry(NebulaD11)
    nebula_host_delay_loads(NebulaD11)
    galaxy_test(galaxy_pack_pictures_d3d11_tests
        SOURCES $<TARGET_OBJECTS:galaxy_picture_codecs> runtime/src/render/pack_pictures_tests.cpp LIBS galaxy_render_d3d11)
    # The constant ring on the machine's own device (P-242); the test compiles its own small shaders.
    galaxy_test(galaxy_d3d11_constant_ring_tests SOURCES runtime/src/render/d3d11_constant_ring_tests.cpp
        LIBS galaxy_render_d3d11 d3dcompiler)
    # The constants watch (P-332): a wrong binding prints its line, the right ones nothing.
    galaxy_test(galaxy_d3d11_constants_watch_tests SOURCES runtime/src/render/d3d11_constants_watch_tests.cpp
        LIBS galaxy_render_d3d11 d3dcompiler)
endif()

# RetroAchievements' sign-in on a phone: its page in node, its QR codes read back, and the HTTPS client of Linux and Android against
# servers with wrong certificates, all on this computer.
if(WIN32 AND Python3_EXECUTABLE AND TARGET galaxy_retro_achievements_tests)
    add_test(NAME galaxy_retro_phone_tests
        COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/retro_phone_test.py"
                "$<TARGET_FILE:galaxy_retro_achievements_tests>")
endif()

# Windows 7 SP1 x64: the import checker's own checks (planted Windows 8/10 imports are refused), and every host program
# of this tree checked by it (tools/check_win7_imports.py).
if(WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    add_test(NAME galaxy_win7_imports_tests
        COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/check_win7_imports_test.py")
    set(nebula_win7_programs)
    foreach(program Nebula NebulaVk NebulaD11)
        if(TARGET ${program})
            list(APPEND nebula_win7_programs "$<TARGET_FILE:${program}>")
        endif()
    endforeach()
    add_test(NAME galaxy_win7_imports_check
        COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/check_win7_imports.py"
                ${nebula_win7_programs})
endif()

# An Intel Mac's Metal: the renderer's Apple-GPU-only features (tile memory, tile shaders, MetalFX) stay behind the
# device's answers (tools/check_apple_gpu_features.py, a reading of the source that runs on every system), and the
# checker's own checks (planted faults refused).
if(Python3_EXECUTABLE)
    add_test(NAME galaxy_apple_gpu_features_check
        COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/check_apple_gpu_features.py"
                --root "${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME galaxy_apple_gpu_features_check_tests
        COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/check_apple_gpu_features_test.py")
endif()

# Ray tracing lights a character as the ground under it, nothing of the game's character rig (its camera key, its
# ambient, its fill, its lit channel multiplied again): tools/check_rt_character_light.py, a reading of the RT
# shaders, and its own checks (planted faults refused).
if(Python3_EXECUTABLE)
    add_test(NAME galaxy_rt_character_light_check
        COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/check_rt_character_light.py"
                --root "${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME galaxy_rt_character_light_check_tests
        COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/check_rt_character_light_test.py")
endif()

# The ray tracer's GPU time a pass at 1440p and 4K (--rt-diagnose=rt-pass-times): tools/rt_pass_times.py reads the
# walk's lines into a table; its own checks hold it to the line rt_walk.cpp writes.
if(Python3_EXECUTABLE)
    add_test(NAME galaxy_rt_pass_times_tests
        COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/rt_pass_times_test.py")
endif()

# The release's frame rate table is filled whole from the final measures or not at all (tools/release_fps.py).
if(Python3_EXECUTABLE)
    add_test(NAME galaxy_release_fps_tests
        COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/release_fps_test.py")
endif()

# The tracer's whole-game invariants over a cook's census and a QA batch's captures: no raster row of
# rt_materials.tsv on a material the game draws opaque (tools/rt_raster_rows.py: the mark would do nothing), no lock
# box whose traced hue turns another colour than RT off's (more than 45 degrees: RT off read for identity alone) or
# turns magenta, the Observatory's beacon following RT off's over 0, 1, 3 and 6 Grand Stars
# (tools/rt_colour_invariants.py). Their own checks, planted faults refused.
if(Python3_EXECUTABLE)
    add_test(NAME galaxy_rt_raster_rows_tests
        COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/rt_raster_rows_test.py")
endif()

# The tracer's structural gate (tools/rt_aaa_invariants.py, RT-AAA-DEFINITIVE-SPEC 1.7.4): no traced raster row, no
# framed_through / framed_shell / framed_mirror path, no kept drop shadow, the rails' glow made before any skip of the
# code-drawn draws, the big bubble, the water sphere's inside and the under-water filter each handled by name, the
# landing shadow setting read. galaxy_rt_aaa_invariants_tests: its own checks, each planted fault refused and each
# look-alike passed. galaxy_rt_aaa_gate: the gate on this tree; GALAXY_RT_AAA_GATE OFF leaves it out (a branch that
# carries none of the AAA work yet).
option(GALAXY_RT_AAA_GATE "Run tools/rt_aaa_invariants.py on this tree as a test" ON)
if(Python3_EXECUTABLE)
    add_test(NAME galaxy_rt_aaa_invariants_tests
        COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/rt_aaa_invariants_test.py")
    if(GALAXY_RT_AAA_GATE)
        add_test(NAME galaxy_rt_aaa_gate
            COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/rt_aaa_invariants.py" --quiet
                    --tree "${CMAKE_CURRENT_SOURCE_DIR}")
    endif()
endif()

# The programs that judge ray traced pictures, and their own tests (tools/verify/v2_judges, tools/rt_verify, tools/verify/
# w7_visual_audit.py): a judge that passes a wrong picture is found here, not by the fault it let through. They need numpy,
# Pillow and pytest; where those are missing they are not registered, and the gate, whose list names them, calls that a
# fault of the tool (tools/gate/unit-tests.tsv), never a pass.
if(Python3_EXECUTABLE)
    execute_process(COMMAND "${Python3_EXECUTABLE}" -I -c "import numpy, PIL, pytest" RESULT_VARIABLE galaxy_judges_missing
        OUTPUT_QUIET ERROR_QUIET)
    if(NOT galaxy_judges_missing)
        # The whole-game invariants' colour part (above) reads pictures too.
        add_test(NAME galaxy_rt_colour_invariants_tests
            COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/rt_colour_invariants_test.py")
        # The judges' own tests take minutes in one process: tools/verify/v2_judges/groups.py shares them out into groups that
        # run side by side, and its test_groups.py proves the groups together hold every test.
        set(galaxy_judge_dir "${CMAKE_CURRENT_SOURCE_DIR}/tools/verify/v2_judges")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${galaxy_judge_dir}/groups.py")
        execute_process(COMMAND "${Python3_EXECUTABLE}" -B -I -c
                "import sys; sys.path.insert(0, sys.argv[1]); import groups; print(';'.join(groups.groups()), end='')" "${galaxy_judge_dir}"
            OUTPUT_VARIABLE galaxy_judge_groups COMMAND_ERROR_IS_FATAL ANY)
        foreach(group IN LISTS galaxy_judge_groups)
            add_test(NAME "galaxy_rt_judge_${group}_tests"
                COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/verify/v2_judges/groups.py" ${group})
        endforeach()
        add_test(NAME galaxy_rt_judge_groups_tests
            COMMAND "${Python3_EXECUTABLE}" -X utf8 -I -m pytest -q -p no:cacheprovider
                    "${CMAKE_CURRENT_SOURCE_DIR}/tools/verify/v2_judges/test_groups.py")
        add_test(NAME galaxy_rt_verify_tests
            COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/rt_verify/tests/rt_verify_test.py")
        add_test(NAME galaxy_rt_shimmer_judge_tests
            COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/rt_verify/tests/shimmer_judge_test.py")
        add_test(NAME galaxy_rt_patterns_tests
            COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/rt_verify/tests/patterns_test.py")
        add_test(NAME galaxy_rt_visual_loop_tests
            COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/rt_verify/tests/visual_loop_test.py")
        add_test(NAME galaxy_rt_visual_audit_tests
            COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/verify/tests/w7_visual_audit_test.py")
    endif()
endif()

# Every test this build registers is named by tools/gate/unit-tests.tsv, the list the gate counts a run of unit/windows
# against (tools/gate/unit_list.py). A test added without its line there would make that check a fault of the tool at the
# next landing, and nowhere sooner.
if(WIN32 AND Python3_EXECUTABLE)
    add_test(NAME galaxy_unit_list_check
        COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/gate/unit_list.py" --check unit/windows
                --build "${CMAKE_BINARY_DIR}" --ctest "${CMAKE_CTEST_COMMAND}")
endif()

# AV1 movies (a mod's movie, NMOV codec 1): dav1d 1.5.1 built in-tree with its kernels (cmake/dav1d.cmake), for every
# renderer; dav1d_checkasm tests the kernels against dav1d's C functions.
option(NEBULA_AV1 "Decode AV1 movies with dav1d" ON)
if(NEBULA_AV1)
    include(cmake/dav1d.cmake)
    nebula_dav1d_checkasm()
    foreach(target galaxy_render galaxy_render_vk galaxy_render_d3d11)
        if(TARGET ${target})
            target_link_libraries(${target} PRIVATE nebula_dav1d)
            target_compile_definitions(${target} PRIVATE NEBULA_AV1=1)
        endif()
    endforeach()
endif()
include(runtime/src/render/rt/rt_sources.cmake)
include(runtime/src/render/pbr/pbr_sources.cmake)

# Code built once for the programs of several renderers does not depend on the GPU API (tools/check_gpu_shared.py reads every
# target made above), and the checker's own checks (planted faults refused).
include(cmake/gpu_shared_check.cmake)
nebula_gpu_shared_targets("${CMAKE_BINARY_DIR}/gpu_shared_targets.tsv")
if(Python3_EXECUTABLE)
    add_test(NAME galaxy_gpu_shared_check
        COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/check_gpu_shared.py"
                --targets "${CMAKE_BINARY_DIR}/gpu_shared_targets.tsv" --root "${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME galaxy_gpu_shared_check_tests
        COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/check_gpu_shared_test.py")
    # A player's file name becomes text in one place, which takes any name (runtime/include/galaxy/path_text.h).
    add_test(NAME galaxy_path_text_check
        COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/check_path_text.py")
    add_test(NAME galaxy_path_text_check_tests
        COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/check_path_text_test.py")
    # A finished file is put in place by one function, which waits while another program holds it (atomic_file.h).
    add_test(NAME galaxy_file_moves_check
        COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/check_file_moves.py")
    add_test(NAME galaxy_file_moves_check_tests
        COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/check_file_moves_test.py")
    # A shape's draw (TDDraw) gives a written shader's colour stage every value it reads (materials/shape_instances.hlsl in place of
    # the shader's own vertex stage), and a draw site has its material as it is.
    add_test(NAME galaxy_vertex_stages_check
        COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/check_vertex_stages.py")
    add_test(NAME galaxy_vertex_stages_check_tests
        COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/check_vertex_stages_test.py")
endif()
