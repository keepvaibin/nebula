# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
# FidelityFX's libraries kept between builds: NEBULA_FFX_PREBUILT=<folder> (.github/actions/ffx-prebuilt). Building them
# is MSBuild over the SDK's own projects, minutes of every new build tree. Each set of libraries lies in the folder with
# a stamp of everything that goes into it: the compiler, the SDK's archive (by the text that pins it), these CMake files
# and, for Vulkan, the headers' pin and the renderer's names header, and each library's own hash. A set whose stamp says
# anything else is built again and put there.
include_guard(GLOBAL)

set(NEBULA_FFX_PREBUILT "" CACHE PATH "Folder FidelityFX's built libraries are taken from, or put into")

# What a build of `kind` (dx12 or vk) is made from, as text.
function(nebula_ffx_inputs kind result)
    get_filename_component(root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    file(GLOB sources RELATIVE "${root}" "${root}/cmake/fidelityfx*.cmake")
    list(APPEND sources cmake/nebula_options.cmake)
    if(kind STREQUAL "vk")
        list(APPEND sources cmake/vulkan_deps.cmake cmake/vulkan_headers.cmake runtime/src/render/vk/ffx_vk_names.h)
    endif()
    list(SORT sources)
    set(text "nebula-ffx-libraries 1\nkind ${kind}\ncompiler ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}\n")
    foreach(source IN LISTS sources)
        # Line ends are not part of it: a checkout with the other kind builds the same libraries.
        file(READ "${root}/${source}" content)
        string(REPLACE "\r\n" "\n" content "${content}")
        string(SHA256 hash "${content}")
        string(APPEND text "${source} ${hash}\n")
    endforeach()
    set(${result} "${text}" PARENT_SCOPE)
endfunction()

# The stamp of the libraries (names in ARGN) in `folder`.
function(nebula_ffx_libraries_stamp inputs folder result)
    set(text "${inputs}")
    foreach(name IN LISTS ARGN)
        set(hash "missing")
        if(EXISTS "${folder}/${name}")
            file(SHA256 "${folder}/${name}" hash)
        endif()
        string(APPEND text "${name} ${hash}\n")
    endforeach()
    set(${result} "${text}" PARENT_SCOPE)
endfunction()

# TRUE in `result` when the folder's set of `kind` is whole and made from these inputs.
function(nebula_ffx_prebuilt_fits kind inputs result)
    set(${result} FALSE PARENT_SCOPE)
    set(folder "${NEBULA_FFX_PREBUILT}/${kind}")
    if(NOT EXISTS "${folder}/stamp")
        return()
    endif()
    nebula_ffx_libraries_stamp("${inputs}" "${folder}" wanted ${ARGN})
    file(READ "${folder}/stamp" said)
    if(said STREQUAL wanted)
        set(${result} TRUE PARENT_SCOPE)
    endif()
endfunction()

# Puts the built libraries (full paths in ARGN) into the folder, the stamp last.
function(nebula_ffx_prebuilt_keep kind inputs)
    set(folder "${NEBULA_FFX_PREBUILT}/${kind}")
    file(REMOVE_RECURSE "${folder}")
    file(MAKE_DIRECTORY "${folder}")
    set(names)
    foreach(library IN LISTS ARGN)
        file(COPY "${library}" DESTINATION "${folder}")
        get_filename_component(name "${library}" NAME)
        list(APPEND names "${name}")
    endforeach()
    nebula_ffx_libraries_stamp("${inputs}" "${folder}" text ${names})
    file(WRITE "${folder}/stamp" "${text}")
endfunction()
