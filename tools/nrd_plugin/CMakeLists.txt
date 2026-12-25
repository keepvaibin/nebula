# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
# The denoiser plug-in: nebula_nrd.dll, libnebula_nrd.so or libnebula_nrd.dylib with rt_nrd_abi.h's functions.
#
#   cmake -S tools/nrd_plugin -B OUTSIDE -G Ninja -DCMAKE_BUILD_TYPE=Release -DNEBULA_NRD_DXC=.../dxc
#   cmake --build OUTSIDE && ctest --test-dir OUTSIDE && cmake --install OUTSIDE --prefix FOLDER
#
# NVIDIA's Real-Time Denoisers is under the NVIDIA RTX SDKs License: its source, its shaders and what is built from them
# never enter this repository. This file fetches the pinned revision, and MathLib and ShaderMake at the revisions it asks
# for, into the build folder, which must lie outside the repository. FETCHCONTENT_SOURCE_DIR_NRD (_MATHLIB, _SHADERMAKE)
# names a clone that is already there; it must be at the pin.
#
# NEBULA_NRD_DXC      the DirectX shader compiler; not needed with
# NEBULA_NRD_PROGRAMS a folder another machine's build made (its `programs` folder), for a Mac, which has no dxc
# NEBULA_NRD_SPIRV_CROSS  on a Mac: SPIRV-Cross, for the Metal library inside the plug-in
cmake_minimum_required(VERSION 3.24)
project(nebula_nrd LANGUAGES CXX)
include(FetchContent)
include(CTest)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(NEBULA_NRD_DXC "" CACHE FILEPATH "The DirectX shader compiler")
set(NEBULA_NRD_PROGRAMS "" CACHE PATH "Compiled shaders of another machine's build")
set(NEBULA_NRD_SPIRV_CROSS "" CACHE FILEPATH "SPIRV-Cross (macOS)")

get_filename_component(NEBULA_REPOSITORY "${CMAKE_CURRENT_SOURCE_DIR}/../.." REALPATH)
function(refuse_inside_repository FOLDER WHAT)
    get_filename_component(real "${FOLDER}" REALPATH)
    cmake_path(IS_PREFIX NEBULA_REPOSITORY "${real}" NORMALIZE inside)
    if(inside)
        message(FATAL_ERROR "${WHAT} lies in the repository (${real}). The denoiser's license keeps it out: choose a folder outside.")
    endif()
endfunction()
refuse_inside_repository("${CMAKE_BINARY_DIR}" "The build folder")

set(NRD_PIN 8f12a22fc90e6a3c7f5da4c9c3103633c842963a)         # v4.18.0
set(MATHLIB_PIN f8a21ea27028f34864f725f65b260a9384d75acb)     # v11, NRD's own pin
set(SHADERMAKE_PIN 3f01623a76b092ac127d2debd79a672f55d77665)  # NRD's own pin
# SOURCE_SUBDIR names no folder: their build files are not run, only their sources are used.
FetchContent_Declare(nrd GIT_REPOSITORY https://github.com/NVIDIA-RTX/NRD.git GIT_TAG ${NRD_PIN} SOURCE_SUBDIR none)
FetchContent_Declare(mathlib GIT_REPOSITORY https://github.com/NVIDIA-RTX/MathLib.git GIT_TAG ${MATHLIB_PIN} SOURCE_SUBDIR none)
FetchContent_Declare(shadermake GIT_REPOSITORY https://github.com/NVIDIA-RTX/ShaderMake.git GIT_TAG ${SHADERMAKE_PIN}
                     SOURCE_SUBDIR none)
set(SOURCES nrd:${NRD_PIN} mathlib:${MATHLIB_PIN} shadermake:${SHADERMAKE_PIN})
if(APPLE)  # MathLib's own build takes the newest state of this header, for Apple silicon; here it has a pin like the rest
    set(SSE2NEON_PIN 92f6de174717aef09033ad21568d5bb9e5470404)  # v1.9.1
    FetchContent_Declare(sse2neon GIT_REPOSITORY https://github.com/DLTcollab/sse2neon.git GIT_TAG ${SSE2NEON_PIN}
                         SOURCE_SUBDIR none)
    list(APPEND SOURCES sse2neon:${SSE2NEON_PIN})
    FetchContent_MakeAvailable(sse2neon)
endif()
FetchContent_MakeAvailable(nrd mathlib shadermake)
find_package(Git REQUIRED)
foreach(one ${SOURCES})
    string(REPLACE ":" ";" one "${one}")
    list(GET one 0 name)
    list(GET one 1 pin)
    refuse_inside_repository("${${name}_SOURCE_DIR}" "The source of ${name}")
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${${name}_SOURCE_DIR}" rev-parse HEAD OUTPUT_VARIABLE head
                    OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${${name}_SOURCE_DIR}" status --porcelain --untracked-files=no
                    OUTPUT_VARIABLE changed OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
    if(NOT head STREQUAL pin OR NOT changed STREQUAL "")
        message(FATAL_ERROR "${${name}_SOURCE_DIR} is not ${name} at ${pin}")
    endif()
endforeach()

# The shaders: compiled here, or brought from another machine's build.
set(TOOL "${CMAKE_CURRENT_SOURCE_DIR}/nrd_programs.py")
file(GLOB NRD_SHADERS CONFIGURE_DEPENDS "${nrd_SOURCE_DIR}/Shaders/*.hlsl" "${nrd_SOURCE_DIR}/Shaders/*.hlsli")
if(NEBULA_NRD_PROGRAMS)
    set(PROGRAMS "${NEBULA_NRD_PROGRAMS}")
elseif(NEBULA_NRD_DXC)
    set(PROGRAMS "${CMAKE_BINARY_DIR}/programs")
    add_custom_command(OUTPUT "${PROGRAMS}/programs.tsv"
        COMMAND Python3::Interpreter -X utf8 "${TOOL}" compile "${NEBULA_NRD_DXC}" "${nrd_SOURCE_DIR}" "${mathlib_SOURCE_DIR}"
                "${PROGRAMS}"
        DEPENDS "${TOOL}" ${NRD_SHADERS} "${mathlib_SOURCE_DIR}/ml.hlsli" VERBATIM)
else()
    message(FATAL_ERROR "Name the shader compiler (NEBULA_NRD_DXC) or a folder of compiled shaders (NEBULA_NRD_PROGRAMS).")
endif()
if(WIN32)
    set(EMBED --dxil --spirv)
elseif(APPLE)
    set(METAL_LIBRARY "${CMAKE_BINARY_DIR}/nebula_nrd.metallib")
    set(EMBED --metal "${METAL_LIBRARY}")
    if(NOT NEBULA_NRD_SPIRV_CROSS)
        message(FATAL_ERROR "Name SPIRV-Cross (NEBULA_NRD_SPIRV_CROSS).")
    endif()
    add_custom_command(OUTPUT "${METAL_LIBRARY}"
        COMMAND Python3::Interpreter -X utf8 "${TOOL}" metal "${PROGRAMS}" "${NEBULA_NRD_SPIRV_CROSS}" "${METAL_LIBRARY}"
                --minimum "${CMAKE_OSX_DEPLOYMENT_TARGET}"
        DEPENDS "${TOOL}" "${PROGRAMS}/programs.tsv" VERBATIM)
else()
    set(EMBED --spirv)
endif()
set(PROGRAM_TABLE "${CMAKE_BINARY_DIR}/nebula_nrd_programs.cpp")
add_custom_command(OUTPUT "${PROGRAM_TABLE}"
    COMMAND Python3::Interpreter -X utf8 "${TOOL}" embed "${PROGRAMS}" "${PROGRAM_TABLE}" ${EMBED}
    DEPENDS "${TOOL}" "${PROGRAMS}/programs.tsv" ${METAL_LIBRARY} VERBATIM)

# The denoiser's C++, with no shader in it (nrd_programs.py's table has them) and its build switches from our own config.
# It includes the config by both NRDConfig.hlsli and ../Shaders/NRDConfig.hlsli.
set(CONFIG_FOLDER "${CMAKE_BINARY_DIR}/config/Shaders")
execute_process(COMMAND "${Python3_EXECUTABLE}" -X utf8 "${TOOL}" config "${CONFIG_FOLDER}" COMMAND_ERROR_IS_FATAL ANY)
add_library(nebula_nrd SHARED nebula_nrd_shim.cpp "${PROGRAM_TABLE}"
    "${nrd_SOURCE_DIR}/Source/InstanceImpl.cpp" "${nrd_SOURCE_DIR}/Source/Reblur.cpp" "${nrd_SOURCE_DIR}/Source/Reference.cpp"
    "${nrd_SOURCE_DIR}/Source/Relax.cpp" "${nrd_SOURCE_DIR}/Source/Sigma.cpp" "${nrd_SOURCE_DIR}/Source/Timer.cpp"
    "${nrd_SOURCE_DIR}/Source/Wrapper.cpp")
target_compile_features(nebula_nrd PRIVATE cxx_std_17)
target_include_directories(nebula_nrd PRIVATE "${NEBULA_REPOSITORY}/runtime/include" "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CONFIG_FOLDER}" "${nrd_SOURCE_DIR}/Include" "${mathlib_SOURCE_DIR}" "${shadermake_SOURCE_DIR}")
target_compile_definitions(nebula_nrd PRIVATE NEBULA_NRD_BUILD NRD_STATIC_LIBRARY=1 WIN32_LEAN_AND_MEAN NOMINMAX
    _CRT_SECURE_NO_WARNINGS NRD_EMBEDS_DXBC_SHADERS=0 NRD_EMBEDS_DXIL_SHADERS=0 NRD_EMBEDS_SPIRV_SHADERS=0
    SPIRV_SREG_OFFSET=0 SPIRV_BREG_OFFSET=2 SPIRV_UREG_OFFSET=3 SPIRV_TREG_OFFSET=20)
set_target_properties(nebula_nrd PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON
    MSVC_RUNTIME_LIBRARY "MultiThreaded")
if(MSVC)  # nothing of this machine or this minute in the file
    set_source_files_properties(nebula_nrd_shim.cpp PROPERTIES COMPILE_OPTIONS "/W4;/WX")
    target_compile_options(nebula_nrd PRIVATE /Brepro /utf-8)
    target_link_options(nebula_nrd PRIVATE /Brepro /INCREMENTAL:NO /OPT:REF /OPT:ICF)
else()
    set_source_files_properties(nebula_nrd_shim.cpp PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Werror")
    target_compile_options(nebula_nrd PRIVATE "-ffile-prefix-map=${nrd_SOURCE_DIR}=nrd" "-ffile-prefix-map=${CMAKE_BINARY_DIR}=."
        "-ffile-prefix-map=${NEBULA_REPOSITORY}=nebula")
    if(APPLE)
        target_compile_options(nebula_nrd PRIVATE "SHELL:-Xarch_x86_64 -mssse3")
        target_include_directories(nebula_nrd PRIVATE "${sse2neon_SOURCE_DIR}")
        target_link_options(nebula_nrd PRIVATE "LINKER:-dead_strip" "LINKER:-x")
        set_target_properties(nebula_nrd PROPERTIES INSTALL_NAME_DIR "@rpath")
    else()
        # sqrtf in place, not the C library's: its newest one would ask for a glibc past the game's own minimum.
        target_compile_options(nebula_nrd PRIVATE -mssse3 -fno-math-errno)
        target_link_options(nebula_nrd PRIVATE -static-libstdc++ -static-libgcc "LINKER:--exclude-libs,ALL" "LINKER:--gc-sections"
            "LINKER:--no-undefined" "LINKER:--build-id=none" -s)
    endif()
endif()

add_executable(nebula_nrd_test nebula_nrd_test.cpp)
target_compile_features(nebula_nrd_test PRIVATE cxx_std_17)
target_include_directories(nebula_nrd_test PRIVATE "${NEBULA_REPOSITORY}/runtime/include")
target_link_libraries(nebula_nrd_test PRIVATE ${CMAKE_DL_LIBS})
add_test(NAME nebula_nrd COMMAND nebula_nrd_test "$<TARGET_FILE:nebula_nrd>")
if(APPLE)
    enable_language(OBJCXX)
    add_executable(nebula_nrd_metal_test nebula_nrd_metal_test.mm)
    target_compile_features(nebula_nrd_metal_test PRIVATE cxx_std_17)
    target_compile_options(nebula_nrd_metal_test PRIVATE -fobjc-arc)
    target_include_directories(nebula_nrd_metal_test PRIVATE "${NEBULA_REPOSITORY}/runtime/include")
    target_link_libraries(nebula_nrd_metal_test PRIVATE "-framework Foundation" "-framework Metal")
    add_test(NAME nebula_nrd_metal COMMAND nebula_nrd_metal_test "$<TARGET_FILE:nebula_nrd>")
    set_tests_properties(nebula_nrd_metal PROPERTIES ENVIRONMENT "MTL_DEBUG_LAYER=1;MTL_DEBUG_LAYER_ERROR_MODE=assert")
endif()
add_test(NAME nebula_nrd_programs COMMAND Python3::Interpreter -X utf8 "${TOOL}" selftest)

# The archive's three files: NVIDIA's license as it stands, and a notice with the sentence the license asks for, which
# ends in the licenses of the two libraries the denoiser uses.
execute_process(COMMAND "${Python3_EXECUTABLE}" -X utf8 "${TOOL}" texts "${nrd_SOURCE_DIR}" "${mathlib_SOURCE_DIR}"
    "${shadermake_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/NOTICE-NVIDIA.txt" "${CMAKE_BINARY_DIR}" ${sse2neon_SOURCE_DIR}
    COMMAND_ERROR_IS_FATAL ANY)
install(FILES "$<TARGET_FILE:nebula_nrd>" "${CMAKE_BINARY_DIR}/NRD-LICENSE.txt" "${CMAKE_BINARY_DIR}/NOTICE-NVIDIA.txt" DESTINATION .)
