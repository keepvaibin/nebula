# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
# Read right after libarchive's project() in an iPhone or iPad build (cmake/archive_deps.cmake,
# CMAKE_PROJECT_libarchive_INCLUDE). libarchive takes any system not named "Darwin" for one with GNU ld and links its
# configure checks with --gc-sections, which Apple's linker refuses: every check failed and the configure stopped at
# "pid_t doesn't exist on this platform?". iOS is Darwin, and the compilers and the SDK are already set up for it by
# then (platform/apple/toolchain.cmake): only the name libarchive reads is changed.
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set(CMAKE_SYSTEM_NAME Darwin)
endif()
