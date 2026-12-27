# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
# What tools/check_gpu_shared.py reads: every target of this build with its links, its sources and the definitions and include
# folders they are compiled with, in gpu_shared_targets.tsv of the build folder. Included when every target is made.

function(_nebula_all_targets out dir)
    get_property(targets DIRECTORY "${dir}" PROPERTY BUILDSYSTEM_TARGETS)
    get_property(folders DIRECTORY "${dir}" PROPERTY SUBDIRECTORIES)
    foreach(folder IN LISTS folders)
        _nebula_all_targets(below "${folder}")
        list(APPEND targets ${below})
    endforeach()
    set(${out} "${targets}" PARENT_SCOPE)
endfunction()

function(nebula_gpu_shared_targets file)
    _nebula_all_targets(targets "${CMAKE_CURRENT_SOURCE_DIR}")
    set(rows "")
    foreach(target IN LISTS targets)
        get_target_property(type ${target} TYPE)
        if(type STREQUAL "UTILITY")
            continue()
        endif()
        set(links "")
        foreach(property LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
            get_target_property(value ${target} ${property})
            if(value)
                list(APPEND links ${value})
            endif()
        endforeach()
        if(NOT type STREQUAL "INTERFACE_LIBRARY")
            # An object library's objects are named among a target's sources.
            get_target_property(value ${target} SOURCES)
            string(REGEX MATCHALL "\\$<TARGET_OBJECTS:[^>]+>" objects "${value}")
            list(APPEND links ${objects})
        endif()
        list(REMOVE_DUPLICATES links)
        string(REPLACE "$<" "(" links "${links}")
        string(REPLACE ">" ")" links "${links}")
        string(APPEND rows "${target}\ttype\t${type}\n${target}\tlinks\t${links}\n")
        if(NOT type STREQUAL "INTERFACE_LIBRARY")
            get_target_property(folder ${target} SOURCE_DIR)
            string(APPEND rows "${target}\tfolder\t${folder}\n"
                "${target}\tsources\t$<TARGET_PROPERTY:${target},SOURCES>\n"
                "${target}\tdefinitions\t$<TARGET_PROPERTY:${target},COMPILE_DEFINITIONS>\n"
                "${target}\tincludes\t$<TARGET_PROPERTY:${target},INCLUDE_DIRECTORIES>\n")
        endif()
    endforeach()
    # Once, as C++ sees it: a third-party target's definitions differ by language (its assembler's).
    file(GENERATE OUTPUT "${file}" CONTENT "${rows}" CONDITION "$<COMPILE_LANGUAGE:CXX>")
endfunction()
