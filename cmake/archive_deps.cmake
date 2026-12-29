# Archive reading for the mods importer (zip, 7z, RAR4/RAR5 only): libarchive with zlib and liblzma, all three from
# third_party/ (see THIRD-PARTY-NOTICES.md). They are built and installed into the build tree at configure time with
# their own build systems, once per build tree: libarchive's configure checks need real library files, which in-tree
# targets are not. The result is the `nebula_archive` target (static libraries, no DLLs).
#
# NEBULA_ARCHIVE_SOURCES names the folder holding zlib/, xz/ and libarchive/ (third_party/archive by default).

set(NEBULA_ARCHIVE_SOURCES "${CMAKE_SOURCE_DIR}/third_party/archive" CACHE PATH
    "zlib, xz and libarchive sources for the mods importer")
set(NEBULA_ARCHIVE_PREFIX "${CMAKE_BINARY_DIR}/archive-deps")
set(nebula_archive_built)     # the libraries built so far: a later one is built on them
set(nebula_archive_android_include "${CMAKE_CURRENT_LIST_DIR}/android")

function(nebula_archive_dep name source)
    set(stamp "${NEBULA_ARCHIVE_PREFIX}/${name}.built")
    set(build "${CMAKE_BINARY_DIR}/archive-deps-build/${name}")
    set(toolchain)
    if(CMAKE_TOOLCHAIN_FILE)
        list(APPEND toolchain "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}")
    endif()
    if(ANDROID)
        # cmake/android holds the large-file header libarchive includes on Android (64-bit ABIs need no mapping).
        list(APPEND toolchain "-DANDROID_ABI=${ANDROID_ABI}" "-DANDROID_PLATFORM=${ANDROID_PLATFORM}"
             "-DCMAKE_C_FLAGS=-I${nebula_archive_android_include}")
    endif()
    if(CMAKE_OSX_ARCHITECTURES)
        list(APPEND toolchain "-DCMAKE_OSX_ARCHITECTURES=${CMAKE_OSX_ARCHITECTURES}")
    endif()
    if(CMAKE_OSX_DEPLOYMENT_TARGET)
        list(APPEND toolchain "-DCMAKE_OSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}")
    endif()
    # The stamp names the source, by its path and by the content of every file of it, the compiler, the toolchain (the Android API level,
    # the Mac's target) and the options: a change in any builds the library again. A kept build folder would otherwise go on linking the
    # library it built before an update of third_party (D-46). The libraries a library is built on are named by their stamps.
    string(REPLACE ";" " " options "${toolchain};${ARGN};${nebula_archive_component}")
    file(GLOB_RECURSE files LIST_DIRECTORIES false RELATIVE "${source}" "${source}/*")
    list(SORT files)
    set(content "")
    foreach(file IN LISTS files)
        file(SHA256 "${source}/${file}" hash)
        string(APPEND content "${file} ${hash}\n")
        # A build looks at them too: an edited one configures again, and the library is built again.
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}/${file}")
    endforeach()
    foreach(before IN LISTS nebula_archive_built)
        file(SHA256 "${NEBULA_ARCHIVE_PREFIX}/${before}.built" hash)
        string(APPEND content "${before} ${hash}\n")
    endforeach()
    string(SHA256 content "${content}")
    set(nebula_archive_built ${nebula_archive_built} ${name} PARENT_SCOPE)
    set(built "${source}\n${content}\n${CMAKE_C_COMPILER} ${CMAKE_C_COMPILER_VERSION}\n${options}\n")
    if(EXISTS "${stamp}")
        file(READ "${stamp}" was)
        if(was STREQUAL built)
            return()
        endif()
    endif()
    message(STATUS "Building ${name} for the mods importer")
    # A compiler cache in front of this build's compiler stands in front of these too. It cannot keep a compile that writes
    # a shared PDB, which MSVC's checks in these projects' configure do (/Zi in their Debug flags): inside each object (/Z7).
    set(cached)
    set(launcher "${CMAKE_C_COMPILER_LAUNCHER}")
    if(NOT launcher)
        set(launcher "$ENV{CMAKE_C_COMPILER_LAUNCHER}")
    endif()
    if(launcher)
        list(APPEND cached "-DCMAKE_C_COMPILER_LAUNCHER=${launcher}")
        if(MSVC)
            list(APPEND cached -DCMAKE_POLICY_DEFAULT_CMP0141=NEW -DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded)
        endif()
    endif()
    # From an empty folder: a configured one keeps its check results (libarchive's HAVE_POSIX_SPAWNP found at Android
    # API 31 stayed when the API became 26, where the call is not declared).
    file(REMOVE_RECURSE "${build}")
    file(REMOVE "${stamp}")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -S "${source}" -B "${build}" -G "${CMAKE_GENERATOR}"
                "-DCMAKE_BUILD_TYPE=Release"
                "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}"
                "-DCMAKE_INSTALL_PREFIX=${NEBULA_ARCHIVE_PREFIX}"
                # lib/ on every system (GNUInstallDirs picks lib64 on some), the folder the paths below name.
                # libarchive's pkg-config file also installs to ${CMAKE_INSTALL_LIBDIR}/pkgconfig before libarchive
                # sets a default for it: unset, that is /pkgconfig, the drive's root.
                "-DCMAKE_INSTALL_LIBDIR=lib"
                "-DCMAKE_PREFIX_PATH=${NEBULA_ARCHIVE_PREFIX}"
                "-DCMAKE_POSITION_INDEPENDENT_CODE=ON"
                "-DBUILD_SHARED_LIBS=OFF"
                ${toolchain} ${cached} ${ARGN}
        RESULT_VARIABLE result OUTPUT_QUIET ERROR_VARIABLE errors)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "Configuring ${name} failed:\n${errors}")
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" --build "${build}" --config Release
                    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "Building ${name} failed:\n${output}\n${errors}")
    endif()
    # One component when the caller names it (nebula_archive_component): zlib's Docs need the doc/ folder, which is not vendored.
    set(component)
    if(nebula_archive_component)
        set(component --component "${nebula_archive_component}")
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" --install "${build}" --config Release ${component}
                    RESULT_VARIABLE result OUTPUT_QUIET ERROR_VARIABLE errors)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "Installing ${name} failed:\n${errors}")
    endif()
    file(WRITE "${stamp}" "${built}")
endfunction()

if(WIN32)
    # zlib 1.4 names its static library libzs.lib under MSVC (libz.a elsewhere).
    set(nebula_zlib_library "${NEBULA_ARCHIVE_PREFIX}/lib/libzs.lib")
    set(nebula_lzma_library "${NEBULA_ARCHIVE_PREFIX}/lib/lzma.lib")
    set(nebula_archive_library "${NEBULA_ARCHIVE_PREFIX}/lib/archive.lib")
else()
    set(nebula_zlib_library "${NEBULA_ARCHIVE_PREFIX}/lib/libz.a")
    set(nebula_lzma_library "${NEBULA_ARCHIVE_PREFIX}/lib/liblzma.a")
    set(nebula_archive_library "${NEBULA_ARCHIVE_PREFIX}/lib/libarchive.a")
endif()

set(nebula_archive_component Development)   # the static library, its headers and CMake files
nebula_archive_dep(zlib "${NEBULA_ARCHIVE_SOURCES}/zlib" -DZLIB_BUILD_TESTING=OFF -DZLIB_BUILD_SHARED=OFF)
set(nebula_archive_component)
nebula_archive_dep(xz "${NEBULA_ARCHIVE_SOURCES}/xz"
    -DXZ_NLS=OFF -DXZ_DOC=OFF -DXZ_TOOL_XZ=OFF -DXZ_TOOL_XZDEC=OFF -DXZ_TOOL_LZMADEC=OFF -DXZ_TOOL_LZMAINFO=OFF
    -DXZ_TOOL_SCRIPTS=OFF -DXZ_TOOL_SYMLINKS=OFF -DXZ_TOOL_SYMLINKS_LZMA=OFF -DBUILD_TESTING=OFF)
# Windows 7's API (WINDOWS_VERSION WIN7): CreateFileW where libarchive would call Windows 8's CreateFile2
# (tools/check_win7_imports.py).
set(nebula_libarchive_windows)
if(WIN32)
    set(nebula_libarchive_windows -DWINDOWS_VERSION=WIN7)
endif()
# An iPhone or iPad: libarchive told it is on Darwin (platform/apple/libarchive_ios.cmake), so that its checks link.
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    list(APPEND nebula_libarchive_windows
         "-DCMAKE_PROJECT_libarchive_INCLUDE=${CMAKE_CURRENT_LIST_DIR}/../platform/apple/libarchive_ios.cmake")
endif()
nebula_archive_dep(libarchive "${NEBULA_ARCHIVE_SOURCES}/libarchive" ${nebula_libarchive_windows}
    -DENABLE_TEST=OFF -DENABLE_TAR=OFF -DENABLE_CPIO=OFF -DENABLE_CAT=OFF -DENABLE_UNZIP=OFF
    -DENABLE_INSTALL=ON -DENABLE_WERROR=OFF
    -DENABLE_OPENSSL=OFF -DENABLE_MBEDTLS=OFF -DENABLE_NETTLE=OFF -DENABLE_CNG=OFF -DENABLE_LIBB2=OFF
    -DENABLE_LZ4=OFF -DENABLE_LZO=OFF -DENABLE_ZSTD=OFF -DENABLE_BZip2=OFF -DENABLE_LIBXML2=OFF -DENABLE_MD=OFF
    -DENABLE_EXPAT=OFF -DENABLE_BSDXML=OFF -DENABLE_PCREPOSIX=OFF -DENABLE_PCRE2POSIX=OFF -DENABLE_LIBGCC=OFF
    -DENABLE_ICONV=OFF -DENABLE_ACL=OFF -DENABLE_XATTR=OFF -DENABLE_ZLIB=ON -DENABLE_LZMA=ON -DENABLE_WIN32_XMLLITE=OFF
    -DPOSIX_REGEX_LIB=NONE
    "-DZLIB_INCLUDE_DIR=${NEBULA_ARCHIVE_PREFIX}/include" "-DZLIB_LIBRARY=${nebula_zlib_library}"
    "-DLIBLZMA_INCLUDE_DIR=${NEBULA_ARCHIVE_PREFIX}/include" "-DLIBLZMA_LIBRARY=${nebula_lzma_library}")

add_library(nebula_archive INTERFACE)
target_include_directories(nebula_archive INTERFACE "${NEBULA_ARCHIVE_PREFIX}/include")
target_compile_definitions(nebula_archive INTERFACE LIBARCHIVE_STATIC)
target_link_libraries(nebula_archive INTERFACE
    "${nebula_archive_library}" "${nebula_lzma_library}" "${nebula_zlib_library}")
if(WIN32)
    # libarchive's Windows code: advapi32 (security), bcrypt (random numbers), xmllite is off.
    target_link_libraries(nebula_archive INTERFACE advapi32 bcrypt)
endif()
