# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
# NEBULA_VERSION, the version the title screen shows and the update check compares ("2.0.2", or "2.0.2-beta.1"), given
# only to the sources that read it. Given to every unit, a new version number compiled the whole tree again and no
# compiler cache could answer.
#
# Every top-level project that builds one of these calls nebula_version_define() in the folder of its targets: a source
# property holds only there. tools/gate/tests/version_scope_test.py holds this list against the tree, so a source that
# reads it and is not here is refused before any compiler starts.
include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/nebula_options.cmake")

# Extra files: the copies of these the build writes (the game module's instrumented sources).
function(nebula_version_define)
    set(sources
        native/host/host_main.cpp
        native/petari/src/Game/Screen/TitleSequenceProduct.cpp
        runtime/src/benchmark.cpp
        runtime/src/luma_net.cpp
        runtime/src/luma_system.cpp
        runtime/src/mod_check.cpp
        runtime/src/mod_log.cpp
        runtime/src/mods.cpp
        runtime/src/mods_tests.cpp
        runtime/src/ui/native_settings.cpp)
    get_filename_component(root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${root}/CMakeLists.txt")
    file(STRINGS "${root}/CMakeLists.txt" project_line REGEX "^project\\(Nebula VERSION ")
    string(REGEX MATCH "[0-9]+\\.[0-9]+\\.[0-9]+" version "${project_line}")
    if(version STREQUAL "")
        message(FATAL_ERROR "No version in ${root}/CMakeLists.txt's project(Nebula VERSION ...)")
    endif()
    set(files ${ARGN})
    foreach(source IN LISTS sources)
        list(APPEND files "${root}/${source}")
    endforeach()
    set_property(SOURCE ${files} APPEND PROPERTY COMPILE_DEFINITIONS "NEBULA_VERSION=\"${version}${NEBULA_VERSION_SUFFIX}\"")
endfunction()
