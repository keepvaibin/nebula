# The archive libraries tools/fuzz/mod_import_fuzz.cpp links (fuzz.py archive_libraries): cmake/archive_deps.cmake, the game's
# own build of zlib, liblzma and libarchive from third_party/archive with the same options, here with the C compiler and the
# CFLAGS fuzz.py configures it with (coverage counters, AddressSanitizer). They are built while this configures; it has no
# targets of its own.
cmake_minimum_required(VERSION 3.21)
project(nebula_fuzz_archive C)
set(NEBULA_ARCHIVE_SOURCES "${CMAKE_CURRENT_LIST_DIR}/../../../third_party/archive" CACHE PATH
    "zlib, xz and libarchive sources for the mods importer")
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/archive_deps.cmake")
