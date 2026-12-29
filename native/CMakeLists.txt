# The game module: Petari's kept code for RMGE01 and the parts of the RVL SDK it reuses,
# built natively with clang against the host's C and C++ libraries, with the
# native SDK layer, as a shared library apart from the host runtime.
cmake_minimum_required(VERSION 3.24)
project(NebulaGame LANGUAGES C CXX)
# The profile's training build where the build script keeps its toolchain's own flags (Android, build_apk.ps1
# -ProfileGenerate): the counters added to them, as native/build.ps1 -ProfileFlags:-fprofile-instr-generate sets them.
option(NEBULA_PROFILE_GENERATE "Build the game counting what it runs, to train its profile" OFF)
if(NEBULA_PROFILE_GENERATE)
    string(APPEND CMAKE_C_FLAGS " -fprofile-instr-generate")
    string(APPEND CMAKE_CXX_FLAGS " -fprofile-instr-generate")
    string(APPEND CMAKE_SHARED_LINKER_FLAGS " -fprofile-instr-generate")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/../cmake/nebula_options.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../cmake/nebula_version.cmake")

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
    message(FATAL_ERROR "The game module is built with clang's GNU driver (clang++, not clang-cl).")
endif()

set(NEBULA_PETARI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/petari" CACHE PATH "The game core: Nebula's Petari fork (native/petari)")
if(NOT EXISTS "${NEBULA_PETARI_DIR}/src/Game/System/GameSystem.cpp")
    message(FATAL_ERROR "NEBULA_PETARI_DIR must point at a Petari checkout (src/Game not found in '${NEBULA_PETARI_DIR}')")
endif()
set(NEBULA_GAME_VERSION "RMGE01" CACHE STRING "Game release")
set_property(CACHE NEBULA_GAME_VERSION PROPERTY STRINGS RMGE01)

set(petari "${NEBULA_PETARI_DIR}")
file(GLOB_RECURSE game_sources CONFIGURE_DEPENDS
    "${petari}/src/Game/*.cpp" "${petari}/src/Game/*.c")


# Every function the game defines carries its LumaCore row and hook test (include/luma_hook.h). Each source is compiled
# from a copy tools/lumacore/instrument.py writes into the build folder; the source itself is never changed. The hook
# runner and the generated tables are compiled as they are.
# OFF builds the module with no rows (no function can be hooked or called by name): only to measure what they cost.
option(NEBULA_LUMA_HOOKS "Every game function carries its LumaCore row and hook test" ON)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(luma_tool "${CMAKE_CURRENT_SOURCE_DIR}/../tools/lumacore/instrument.py")
# instrument.py runs gen_types.py's unit pass: a copy is out of date when either changes.
set(luma_types_tool "${CMAKE_CURRENT_SOURCE_DIR}/../tools/lumacore/gen_types.py")
# The row generator parses with libclang on the build machine. A compiler of the build machine has it beside itself
# (LLVM's packages); a cross compiler may not (Android's NDK ships none), so a cross build finds the build machine's:
# the LLVM that LLVM_ROOT names first, then the installed one.
set(NEBULA_LIBCLANG "" CACHE FILEPATH "The build machine's libclang for the row generator (default: beside the compiler)")
set(luma_libclang)
if(NEBULA_LUMA_HOOKS AND NOT NEBULA_LIBCLANG AND CMAKE_CROSSCOMPILING)
    file(GLOB luma_libclang_hints LIST_DIRECTORIES true "/usr/lib/llvm-*/lib")
    file(TO_CMAKE_PATH "$ENV{ProgramFiles}" luma_program_files)
    find_file(luma_libclang_found NAMES libclang.dll libclang.so libclang.so.1 libclang.dylib
              HINTS "$ENV{LLVM_ROOT}/bin" "$ENV{LLVM_ROOT}/lib" "${luma_program_files}/LLVM/bin" ${luma_libclang_hints}
                    /opt/homebrew/opt/llvm/lib /usr/local/opt/llvm/lib /usr/lib /usr/lib64
              NO_CMAKE_FIND_ROOT_PATH NO_DEFAULT_PATH)
    if(NOT luma_libclang_found)
        message(FATAL_ERROR "The row generator needs the build machine's libclang (the cross compiler has none beside it): "
                            "install LLVM or set NEBULA_LIBCLANG to libclang.dll, libclang.so or libclang.dylib")
    endif()
    set(NEBULA_LIBCLANG "${luma_libclang_found}" CACHE FILEPATH "The build machine's libclang for the row generator" FORCE)
endif()
if(NEBULA_LIBCLANG)
    set(luma_libclang --libclang "${NEBULA_LIBCLANG}")
endif()
# The row generator's libclang, checked once here before any file: one too old would fail every unit of the module.
if(NEBULA_LUMA_HOOKS)
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${luma_tool}" --check-libclang --compiler "${CMAKE_CXX_COMPILER}" ${luma_libclang}
                    RESULT_VARIABLE luma_libclang_result OUTPUT_VARIABLE luma_libclang_said ERROR_VARIABLE luma_libclang_said
                    OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_STRIP_TRAILING_WHITESPACE)
    if(NOT luma_libclang_result EQUAL 0)
        message(FATAL_ERROR "${luma_libclang_said}")
    endif()
    message(STATUS "${luma_libclang_said}")
endif()
set(module_sources)
set(luma_defined_lists)
set(luma_copied_sources)  # each source the loop below copies, and its copy: what the end of this file compares
set(luma_copied_copies)
foreach(source IN LISTS game_sources)
    if(NEBULA_LUMA_HOOKS AND source MATCHES "\\.cpp$" AND NOT source MATCHES "/System/(Luma(Hook|Loader|Types|Numbers)\\.cpp$|generated/)")
        file(RELATIVE_PATH relative "${petari}/src" "${source}")
        get_filename_component(folder "${source}" DIRECTORY)
        set(copy "${CMAKE_CURRENT_BINARY_DIR}/luma/${relative}")
        add_custom_command(OUTPUT "${copy}"
            BYPRODUCTS "${copy}.globals" "${copy}.types" "${copy}.rows" "${copy}.functions" "${copy}.numbers" "${copy}.places"
                       "${copy}.needs" "${copy}.texts"
            COMMAND "${Python3_EXECUTABLE}" "${luma_tool}" "${source}" "${copy}"
                    --commands "${CMAKE_BINARY_DIR}/compile_commands.json" --root "${petari}/src" --depfile "${copy}.d"
                    ${luma_libclang}
            DEPENDS "${source}" "${luma_tool}" "${luma_types_tool}" DEPFILE "${copy}.d" VERBATIM)
        set_source_files_properties("${copy}" PROPERTIES COMPILE_OPTIONS "-iquote${folder}")
        list(APPEND module_sources "${copy}")
        list(APPEND luma_copied_sources "${source}")
        list(APPEND luma_copied_copies "${copy}")
        list(APPEND luma_defined_lists "${copy}.globals" "${copy}.types" "${copy}.rows" "${copy}.functions" "${copy}.numbers" "${copy}.places"
             "${copy}.needs" "${copy}.texts")
    else()
        list(APPEND module_sources "${source}")
    endif()
endforeach()

# The version (cmake/nebula_version.cmake): the title screen's file and the copy of it the rows module compiles.
set(nebula_title_source "${petari}/src/Game/Screen/TitleSequenceProduct.cpp")
set(nebula_title_files)
list(FIND luma_copied_sources "${nebula_title_source}" nebula_title_at)
if(NOT nebula_title_at EQUAL -1)
    list(GET luma_copied_copies ${nebula_title_at} nebula_title_files)
endif()
if(NOT petari STREQUAL "${CMAKE_CURRENT_SOURCE_DIR}/petari")
    list(APPEND nebula_title_files "${nebula_title_source}")
endif()
nebula_version_define(${nebula_title_files})

# The type rows (docs/modding/reference/lumascript/the-game-by-name.md): every record, field, base, alias and global of the game's headers,
# from one libclang parse of all of them with a game unit's command (tools/lumacore/gen_types.py). The numbers are the
# compiler's own: the table is compiled here, with no access check, since offsetof names private fields. A global gets a
# row only when a unit defines it (the copies' .globals lists); what a .cpp defines is in its copy's .types.
if(NEBULA_LUMA_HOOKS)
    set(luma_types "${CMAKE_CURRENT_BINARY_DIR}/luma_types")
    add_custom_command(OUTPUT "${luma_types}/luma_types_table.cpp"
        BYPRODUCTS "${luma_types}/luma_types.json" "${luma_types}/luma_types.left" "${luma_types}/luma_functions.json"
                   "${luma_types}/luma_numbers.json"
        COMMAND "${Python3_EXECUTABLE}" "${luma_types_tool}" --commands "${CMAKE_BINARY_DIR}/compile_commands.json"
                --out "${luma_types}" --defined "${CMAKE_CURRENT_BINARY_DIR}/luma" --depfile "${luma_types}/luma_types_table.d"
                ${luma_libclang}
        DEPENDS "${luma_types_tool}" "${luma_tool}" ${luma_defined_lists} DEPFILE "${luma_types}/luma_types_table.d" VERBATIM)
    set_source_files_properties("${luma_types}/luma_types_table.cpp" PROPERTIES COMPILE_OPTIONS "-Xclang;-fno-access-control")
    list(APPEND module_sources "${luma_types}/luma_types_table.cpp")
    # The module's rows against the generator's, after each link; any difference fails the build, naming the row. A
    # cross build cannot run its module here: the test run compares (tools/lumacore/luma_test.py).
    if(NOT CMAKE_CROSSCOMPILING)
        add_executable(luma_describe tools/luma_describe.c)
        target_include_directories(luma_describe PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
        # A tool of the build, outside the module's diagnostics below: it too builds warning free.
        target_compile_options(luma_describe PRIVATE -Wall -Wextra -Werror)
        target_link_libraries(luma_describe PRIVATE ${CMAKE_DL_LIBS})
        add_custom_command(OUTPUT "${luma_types}/luma_types_described.json"
            COMMAND luma_describe "$<TARGET_FILE:smg_game>" "${luma_types}/luma_types_described.json"
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/lumacore/compare_types.py"
                    "${luma_types}/luma_types.json" "${luma_types}/luma_types_described.json"
            DEPENDS smg_game luma_describe "${luma_types}/luma_types.json"
                    "${CMAKE_CURRENT_SOURCE_DIR}/../tools/lumacore/compare_types.py" "${luma_types_tool}"
            VERBATIM)
        add_custom_target(luma_types_check ALL DEPENDS "${luma_types}/luma_types_described.json")
        # The services catalog from the module itself (luma_services_describe), checked against the SDK's headers, as
        # the names folder's luma_services.json: what the validator binds a mod's service imports to (L505, L506). The
        # file takes its name only once checked, so a failed check leaves none behind.
        set(luma_services_tool "${CMAKE_CURRENT_SOURCE_DIR}/../tools/lumacore/check_services.py")
        add_custom_command(OUTPUT "${luma_types}/luma_services.json"
            COMMAND luma_describe --services "$<TARGET_FILE:smg_game>" "${luma_types}/luma_services.json.new"
            COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${luma_services_tool}" "${luma_types}/luma_services.json.new"
                    "${CMAKE_CURRENT_SOURCE_DIR}/include"
            COMMAND "${CMAKE_COMMAND}" -E rename "${luma_types}/luma_services.json.new" "${luma_types}/luma_services.json"
            DEPENDS smg_game luma_describe "${luma_services_tool}"
            VERBATIM)
        add_custom_target(luma_services_file ALL DEPENDS "${luma_types}/luma_services.json")
    endif()
    # The reference a modder reads, generated from the same description: every row on exactly one page
    # (--check fails the build otherwise). The folder is written whole each time, so a name the game no longer has
    # leaves no page behind. Output under the build, never committed. It waits on the two lists it reads, not only on
    # the table: the generator leaves the table untouched when only a function is new, and the pages would stay old.
    set(luma_reference "${CMAKE_CURRENT_BINARY_DIR}/luma_docs/reference")
    set(luma_reference_tool "${CMAKE_CURRENT_SOURCE_DIR}/../tools/lumacore/docs/gen_reference.py")
    add_custom_command(OUTPUT "${luma_reference}/search.json"
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${luma_reference}"
        COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${luma_reference_tool}" --types "${luma_types}/luma_types.json"
                --functions "${luma_types}/luma_functions.json" --out "${luma_reference}" --check
        DEPENDS "${luma_types}/luma_types_table.cpp" "${luma_types}/luma_types.json"
                "${luma_types}/luma_functions.json" "${luma_reference_tool}" VERBATIM)
    add_custom_target(luma_reference ALL DEPENDS "${luma_reference}/search.json")
    # The self-description (docs/modding/concepts/the-game-description.md): one file beside the module saying everything
    # a mod can name, from the generator's outputs; a cross build makes it too (no run of the module is needed).
    string(TOLOWER "${CMAKE_SYSTEM_NAME}" luma_os)
    if(luma_os STREQUAL "darwin")
        set(luma_os "macos")
    endif()
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64|x64)$")
        set(luma_arch "x64")
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
        set(luma_arch "arm64")
    else()
        message(FATAL_ERROR "the self-description has no name for the processor ${CMAKE_SYSTEM_PROCESSOR}")
    endif()
    if(WIN32)
        set(luma_abi "msvc-${luma_arch}")
    else()
        set(luma_abi "itanium-${luma_arch}")
    endif()
    set(luma_self "${CMAKE_CURRENT_BINARY_DIR}/smg_game.luma-self.json")
    add_custom_command(OUTPUT "${luma_self}"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/lumacore/self_description.py"
                --types "${luma_types}/luma_types.json" --functions "${luma_types}/luma_functions.json"
                --numbers "${luma_types}/luma_numbers.json" --module "$<TARGET_FILE:smg_game>"
                --platform "${luma_os}-${luma_arch}" --abi "${luma_abi}" --luma-h "${CMAKE_CURRENT_SOURCE_DIR}/include/luma.h"
                --source "${CMAKE_CURRENT_SOURCE_DIR}/.." --out "${luma_self}"
        DEPENDS smg_game "${luma_types}/luma_types_table.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/lumacore/self_description.py"
                "${CMAKE_CURRENT_SOURCE_DIR}/../tools/lumacore/column_names.py" "${CMAKE_CURRENT_SOURCE_DIR}/include/luma.h"
        VERBATIM)
    # The placement facts: the factory's rows and each class's placement argument reads, from the copies' .places
    # parts, for the stage cook.
    set(luma_placement "${CMAKE_CURRENT_BINARY_DIR}/smg_game.luma-placement.json")
    add_custom_command(OUTPUT "${luma_placement}"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/lumacore/placement.py"
                --types "${luma_types}/luma_types.json" --defined "${CMAKE_CURRENT_BINARY_DIR}/luma" --out "${luma_placement}"
        DEPENDS "${luma_types}/luma_types_table.cpp" ${luma_defined_lists} "${CMAKE_CURRENT_SOURCE_DIR}/../tools/lumacore/placement.py"
        VERBATIM)
    add_custom_target(luma_self_description ALL DEPENDS "${luma_self}" "${luma_placement}")
endif()

# Two modules (docs/modding/concepts/mod-files-and-layers.md): smg_game with every row (the instrumented copies above, the type
# table, RTTI data, every function exported) and smg_game_plain, the source as written with none of it. The host loads the
# plain one when no enabled mod has code (runtime/src/game_module.cpp). Everything else about them is the same, in
# smg_game_common. OFF: one module, as before (a build that needs only the rows one).
option(NEBULA_LUMA_PLAIN_MODULE "Also build smg_game_plain, the game without rows, for a start with no mod code" ON)
# Coverage builds (tests only, N-1042): the modules count every line and function they run (clang's source-based
# coverage, written where LLVM_PROFILE_FILE says); tools/gate/coverage.py lists what no test ran.
option(NEBULA_COVERAGE "Count the lines and functions the game modules run (a test build)" OFF)
# A sanitizer's runtime and the profile counters' need the C runtime in the module (below).
set(nebula_module_with_crt OFF)
if(WIN32 AND (NEBULA_SANITIZE OR NEBULA_COVERAGE OR CMAKE_CXX_FLAGS MATCHES "fprofile-instr-generate"))
    set(nebula_module_with_crt ON)
endif()
set(game_runtime_sources
    math/src/nebula_math.c
    math/src/nebula_libm.c
    math/src/nebula_libc.c
    $<$<AND:$<PLATFORM_ID:Windows>,$<NOT:$<BOOL:${nebula_module_with_crt}>>>:math/src/nebula_runtime_win.c>)
add_library(smg_game_common INTERFACE)
add_library(smg_game SHARED ${module_sources} ${game_runtime_sources})
target_link_libraries(smg_game PRIVATE smg_game_common)
set(game_modules smg_game)
if(NEBULA_LUMA_HOOKS AND NEBULA_LUMA_PLAIN_MODULE)
    add_library(smg_game_plain SHARED ${game_sources} ${game_runtime_sources})
    target_link_libraries(smg_game_plain PRIVATE smg_game_common)
    # The module no mod's code runs with: code may take a path here that skips a call to a named game function. The
    # module with rows never defines it, so a hook on that function sees every call the game's own code makes.
    target_compile_definitions(smg_game_plain PRIVATE NEBULA_PLAIN_MODULE=1)
    list(APPEND game_modules smg_game_plain)
endif()

if(WIN32)
    enable_language(RC)
    include(../cmake/nebula_file_details.cmake)
    nebula_file_details(smg_game smg_game.dll "Super Mario Galaxy on PC, the game")
    if(TARGET smg_game_plain)
        nebula_file_details(smg_game_plain smg_game_plain.dll "Super Mario Galaxy on PC, the game (no mod code)")
    endif()
endif()

target_include_directories(smg_game_common BEFORE INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/math/include"
    "${petari}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include")

set(version_ids RMGJ01=0 RMGE01=1 RMGP01=2 RMGK01=3)
string(REGEX MATCH "${NEBULA_GAME_VERSION}=([0-9])" _ "${version_ids}")
target_compile_definitions(smg_game_common INTERFACE VERSION=${CMAKE_MATCH_1} ${version_ids} NEBULA_GAME_MODULE=1 _HAS_EXCEPTIONS=0)

set_target_properties(${game_modules} PROPERTIES
    C_STANDARD 11 C_EXTENSIONS ON
    CXX_STANDARD 17 CXX_EXTENSIONS ON
    C_VISIBILITY_PRESET hidden CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
# find_function (a native plugin's hook) finds the game's functions by name: the rows module only. The plain one
# exports what NEBULA_GAME_API marks (the host's calls) and nothing else.
set_target_properties(smg_game PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
# Only to measure what those exports cost, or to train the profile (its counters cannot be exported): find_function finds nothing in such a build.
option(NEBULA_NO_PLUGIN_EXPORTS "Leave the game's functions unexported" OFF)
if(NEBULA_NO_PLUGIN_EXPORTS OR CMAKE_CXX_FLAGS MATCHES "fprofile-instr-generate")
    set_target_properties(smg_game PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS OFF)
elseif(NOT WIN32)
    # The same on Linux and Mac: what Windows does with its export list, these do with visibility.
    set_target_properties(smg_game PROPERTIES C_VISIBILITY_PRESET default CXX_VISIBILITY_PRESET default VISIBILITY_INLINES_HIDDEN OFF)
endif()


# Every float-to-integer conversion into a type narrower than 32 bits goes through s32, as the Wii converts
# (tools/narrow_float_audit.py; clang-query over the whole module, minutes): after each link with this option.
option(NEBULA_AUDIT_FLOAT_CASTS "Fail the module build on narrow float-to-integer conversions" OFF)
if(NEBULA_AUDIT_FLOAT_CASTS AND Python3_Interpreter_FOUND)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
    add_custom_command(TARGET smg_game POST_BUILD
        COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tools/narrow_float_audit.py" "${CMAKE_BINARY_DIR}"
        VERBATIM)
endif()

# The game builds warning free: a new warning stops the build. The names turned off are the ones still to be cleared
# (rows in helpers/warnings_b11.tsv); offsetof, register, pragmas, constructor initializer order and unused private
# fields are on.
# An audit build replaces all of it, e.g. -Wshorten-64-to-32 for tools/narrowing.py.
set(NEBULA_AUDIT_FLAGS "" CACHE STRING "Diagnostics for an audit build")
if(NEBULA_AUDIT_FLAGS)
    separate_arguments(diagnostics UNIX_COMMAND "${NEBULA_AUDIT_FLAGS}")
else()
    set(diagnostics -Wall -Wextra -Werror -Wconditional-uninitialized
        -Wno-unused-parameter -Wno-missing-field-initializers -Wno-sign-compare
        -Wno-ignored-qualifiers -Wno-microsoft-anon-tag
        -Wno-deprecated-copy-with-user-provided-copy -Wno-undefined-var-template -D_CRT_SECURE_NO_WARNINGS)
endif()

# The flags every toolchain gets, each for its reason:
# -fno-math-errno (the game never reads errno; sqrtf and friends stay single instructions), -fno-stack-protector
# (pinned off for every toolchain: distribution compilers turn it on by default).
# The same language on every platform: clang enables Microsoft extensions by default only when targeting Windows
# (__declspec, a static definition after an extern declaration); glibc's GNU interfaces (dladdr, memfd_create, the
# signal context's registers) are declared only under _GNU_SOURCE, which must precede the prelude's first include.
target_compile_definitions(smg_game_common INTERFACE $<$<PLATFORM_ID:Linux,Android>:_GNU_SOURCE>
    # Apple's headers turn memcpy, strcpy and the like into checking macros that call the system's library: the module
    # defines those functions itself (math/src/nebula_libc.c) and calls its own.
    $<$<PLATFORM_ID:Darwin,iOS>:_FORTIFY_SOURCE=0>)
# The game's math functions whose results are rounded (math/src/nebula_libm.c): the compiler treats none of them as the
# C library's. With -fno-math-errno it would otherwise make intrinsics of them and fold a call with a constant using the
# build computer's own library. A sine and a cosine of one angle that still reach the compiler as intrinsics (<cmath>'s
# std::sin(float) is __builtin_sinf) are joined into one sincosf (ELF) or __sincosf_stret (Apple): nebula_libm.c
# defines those too, so the system's never answers (Android's sincosf made a device's game steps differ from the
# PC's). The exact ones (sqrt, floor, ceil, trunc, round, fmod) stay the compiler's: single instructions, the same
# everywhere. cmake/check_module_imports.cmake, at each module's link, fails on any math function taken from the system.
set(game_math sin cos tan asin acos atan atan2 pow)
set(game_math_flags "")
foreach(name IN LISTS game_math)
    list(APPEND game_math_flags -fno-builtin-${name} -fno-builtin-${name}f)
endforeach()
target_compile_options(smg_game_common INTERFACE
    -ffp-contract=off  # the same results on every CPU (A-10)
    ${game_math_flags}
    $<$<NOT:$<PLATFORM_ID:Windows>>:-fms-extensions>
    -fno-strict-aliasing -fno-strict-float-cast-overflow -fno-math-errno -fno-stack-protector
    $<$<NOT:$<PLATFORM_ID:Windows,Darwin,iOS>>:-fno-plt>
    -fno-ms-compatibility -fno-delayed-template-parsing
    ${diagnostics}
    -Werror=return-type -Werror=pointer-to-int-cast -Werror=void-pointer-to-int-cast -Werror=format
    -Werror=int-to-pointer-cast -Werror=pointer-to-enum-cast
    -Werror=implicit-function-declaration -Werror=implicit-int -Werror=int-conversion
    -Werror=incompatible-function-pointer-types -Werror=return-stack-address -Werror=array-bounds
    # The module has no C runtime: a stack frame of 4 KiB or more makes the compiler call a stack probe (__chkstk on
    # Windows), which nothing defines, and the link fails with no word of where. This stops it at compile, in the
    # function that did it. clang counts the frame without the return address; it probes from 4096, so 4095 is exact.
    -Wframe-larger-than=4095 -Werror=frame-larger-than
    "SHELL:-include nebula_prelude.h"
    # Source paths in the module (assertion messages) relative to the tree, not the build machine.
    "-ffile-prefix-map=${petari}=petari" "-ffile-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}=native"
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-c++-static-destructors -fno-sized-deallocation -fno-aligned-allocation>
    # Every new-expression tests the allocation before constructing: the arenas' operator new returns null when the
    # system has no memory left, and the game checks. Standard C++ lets the compiler drop those checks for an operator new that
    # is not noexcept, which would run a constructor on null.
    $<$<COMPILE_LANGUAGE:CXX>:-fcheck-new>
    # The Microsoft C++ ABI sizes a member pointer by its class's inheritance, known only where the class is complete;
    # a unit seeing just a declaration would use another size than its callers.
    $<$<AND:$<PLATFORM_ID:Windows>,$<COMPILE_LANGUAGE:CXX>>:-fcomplete-member-pointers>
    -Wno-c++11-narrowing)
# The module with rows carries RTTI data, so the kernel finds an object's own class from its vtable
# (docs/modding/reference/lumascript/compiled-form.md); the game never uses typeid on an object or dynamic_cast. The module without
# rows has none.
target_compile_options(smg_game PRIVATE $<$<COMPILE_LANGUAGE:CXX>:$<IF:$<BOOL:${NEBULA_LUMA_HOOKS}>,-frtti,-fno-rtti>>)
if(TARGET smg_game_plain)
    target_compile_options(smg_game_plain PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>)
endif()

# Outside ThinLTO as well: the code generator calls strlen, memcpy, sinf and the like after link-time optimization
# has run, so their definitions must be machine code in the link, not bitcode the optimizer may drop as unused
# (in the module without rows, where they are hidden, it did: "undefined hidden symbol: strlen").
set_source_files_properties(math/src/nebula_libm.c math/src/nebula_libc.c math/src/nebula_runtime_win.c PROPERTIES COMPILE_OPTIONS "-fno-builtin;-fno-lto")
target_compile_definitions(smg_game_common INTERFACE _USE_STD_VECTOR_ALGORITHMS=0 _ACRTIMP=)
# No system library: everything the module uses it defines or asks the host for. A sanitizer's runtime and the profile counters' need the C runtime.
if(WIN32 AND NOT nebula_module_with_crt)
    target_link_options(smg_game_common INTERFACE -nostdlib "LINKER:/NOENTRY" "LINKER:/NODEFAULTLIB")
elseif(WIN32)
    # With the C runtime its DLL entry runs the static constructors and it defines what nebula_runtime_win.c does: the
    # module runs none itself (NebulaModule.c), or each would run twice (N-1062).
    target_compile_definitions(smg_game_common INTERFACE NEBULA_MODULE_WITH_CRT=1)
endif()

if(WIN32)
    # The DLL's own operator new/delete are NebulaArena's; the host process keeps its own.
    target_link_options(smg_game_common INTERFACE -fuse-ld=lld "LINKER:/errorlimit:0")
elseif(APPLE)
    # Mach-O binds a library's calls to its own functions already (two-level names). The allocation operators and the
    # C++ library's own symbols stay inside: dyld would hand an exported operator new to every image that binds one weakly.
    target_link_options(smg_game_common INTERFACE -Wl,-bind_at_load
        -Wl,-unexported_symbol,__Znw* -Wl,-unexported_symbol,__Zna* -Wl,-unexported_symbol,__Zdl* -Wl,-unexported_symbol,__Zda*
        -Wl,-unexported_symbol,__ZNSt* -Wl,-unexported_symbol,__ZNKSt* -Wl,-unexported_symbol,__ZSt*
        -Wl,-unexported_symbol,__ZT?St* -Wl,-unexported_symbol,__ZT?NSt* -Wl,-unexported_symbol,___cxa* -Wl,-unexported_symbol,___gxx*)
else()
    target_link_options(smg_game_common INTERFACE -Wl,-Bsymbolic -Wl,-z,now)
    # A symbol the module names and nothing defines (a class's type_info whose key function has no body)
    # fails the link here, as the NDK's own flags make it fail on Android, never the game's start. A
    # sanitizer's runtime is the executable's, so its build leaves them to the loader.
    if(NOT ANDROID AND NOT NEBULA_SANITIZE)
        target_link_options(smg_game_common INTERFACE -Wl,--no-undefined)
    endif()
    if(NOT ANDROID)  # Android's C library holds the threads
        target_link_libraries(smg_game_common INTERFACE pthread)
    endif()
endif()
if(NOT WIN32)
    # Windows' module has no C runtime to take anything from; elsewhere the system's library is there to bind to.
    foreach(module IN LISTS game_modules)
        add_custom_command(TARGET ${module} POST_BUILD
            COMMAND "${CMAKE_COMMAND}" "-DNM=${CMAKE_NM}" "-DMODULE=$<TARGET_FILE:${module}>"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/../cmake/check_module_imports.cmake"
            VERBATIM)
    endforeach()
endif()

# A build for players: ThinLTO with the profile of a tour (native/pgo/game.profdata, made by tools/gate/pgo.py make,
# what made it in game.profdata.txt): the game's CPU falls about 17 %. A profile older than the code still applies to
# what has not changed; the build says how much has (the two warnings below stay on, not as errors) and
# tools/gate/pgo.py check fails a build with more than 5 % of its functions out of date or a file the profile does
# not know (P-014).
# That profile names functions as the Windows build mangles them (the Microsoft C++ ABI). Android, Linux and Apple (the
# Itanium ABI) take a second, native/pgo/game-itanium.profdata (P-269), trained on the tablet: the same 102-stop tour in
# fixed steps, the counts merged by the NDK's llvm-profdata (the oldest LLVM of the three, so each reads it; what made it
# in game-itanium.profdata.txt). Without its profile a build takes ThinLTO alone, NEBULA_LTO. -ffp-contract=off holds
# the results bit for bit through either.
option(NEBULA_PGO "Build the game with ThinLTO and its profile" OFF)
option(NEBULA_LTO "Build the game with ThinLTO (the players' build where the profile does not apply)" OFF)
if(WIN32)
    set(game_profile "${CMAKE_CURRENT_SOURCE_DIR}/pgo/game.profdata")
else()
    set(game_profile "${CMAKE_CURRENT_SOURCE_DIR}/pgo/game-itanium.profdata")
endif()
# The profile names a function in an unnamed namespace by a hash of the path it was compiled from (the Microsoft ABI),
# so a build in another folder reads a copy renamed to its own paths: native/pgo/rekey.py, which native/build.ps1 runs
# between configuring and building, into the build folder.
set(NEBULA_PGO_PROFILE "" CACHE FILEPATH "The game profile this build reads (empty: the one in native/pgo)")
if(NEBULA_PGO_PROFILE)
    set(game_profile "${NEBULA_PGO_PROFILE}")
endif()
if(NEBULA_PGO AND NOT EXISTS "${game_profile}")
    message(WARNING "NEBULA_PGO: no profile at ${game_profile}; this build takes ThinLTO alone")
    set(NEBULA_LTO ON)
    set(NEBULA_PGO OFF)
endif()
if(NEBULA_PGO AND NOT WIN32)
    # As NEBULA_LTO below: a linker that cannot read the compiler's bitcode (an Apple linker older than the LLVM in use)
    # takes the profile without ThinLTO.
    include(CheckIPOSupported)
    check_ipo_supported(RESULT game_lto_supported OUTPUT game_lto_error LANGUAGES C CXX)
    if(NOT game_lto_supported)
        message(WARNING "NEBULA_PGO: this toolchain cannot link ThinLTO, the game takes the profile alone: ${game_lto_error}")
    endif()
else()
    set(game_lto_supported ON)
endif()
if(NEBULA_PGO)
    set(game_lto "$<$<BOOL:${game_lto_supported}>:-flto=thin>")
    target_compile_options(smg_game_common INTERFACE ${game_lto} "-fprofile-instr-use=${game_profile}"
                           -Wprofile-instr-unprofiled -Wprofile-instr-out-of-date -Wno-error=profile-instr-unprofiled
                           -Wno-error=profile-instr-out-of-date -Wno-backend-plugin)
    # The line tools/gate/pgo.py check knows a profile build's log by.
    message(STATUS "Nebula game profile: ${game_profile}")
    # Every object is compiled with the profile's counts: a new profile builds them again (an incremental build kept the
    # old profile's objects, and its log had no staleness line for pgo.py check to read). The game's math files too: an
    # old profile's summary left in nebula_math.c's bitcode stops the ThinLTO link ("ProfileSummary: IDs have
    # conflicting values"). Named here, not as game_runtime_sources, whose Windows entry is a generator expression.
    set_property(SOURCE ${module_sources} ${game_sources} math/src/nebula_math.c math/src/nebula_libm.c math/src/nebula_libc.c
                 APPEND PROPERTY OBJECT_DEPENDS "${game_profile}")
    # Two files the profile can never hold are built without it (pgo.py check would name them unknown on every build):
    # math/src/nebula_runtime_win.c, which an instrumented module leaves out (its counters need the C runtime in the
    # module, nebula_module_with_crt); and the generated luma_types_table.cpp, whose functions sit in an unnamed
    # namespace whose Microsoft-ABI name carries a hash of the file's path, so a build in another folder (the release
    # job's) never finds them in the profile.
    set(game_unprofiled math/src/nebula_runtime_win.c)
    if(NEBULA_LUMA_HOOKS)
        list(APPEND game_unprofiled "${luma_types}/luma_types_table.cpp")
    endif()
    set_property(SOURCE ${game_unprofiled} APPEND PROPERTY COMPILE_OPTIONS -fno-profile-instr-use)
    target_link_options(smg_game_common INTERFACE ${game_lto} "-fprofile-instr-use=${game_profile}")
elseif(NEBULA_LTO)
    # CMake links a small library and program with the toolchain's ThinLTO first: a linker that cannot read the
    # compiler's bitcode (an Apple linker older than the LLVM in use) leaves the build plain, as before.
    include(CheckIPOSupported)
    check_ipo_supported(RESULT game_lto_supported OUTPUT game_lto_error LANGUAGES C CXX)
    if(game_lto_supported)
        target_compile_options(smg_game_common INTERFACE -flto=thin)
        target_link_options(smg_game_common INTERFACE -flto=thin)
    else()
        message(WARNING "NEBULA_LTO: this toolchain cannot link ThinLTO, the game is built plain: ${game_lto_error}")
    endif()
endif()

# CPU level. On x86-64 Windows and Linux the module is built for x86-64-v3 (AVX2, FMA3, BMI1, BMI2, F16C, LZCNT, MOVBE),
# and native/build.ps1 and platform/linux/build_linux.sh build it again for x86-64-v2 (SSE4.2, POPCNT, the level Setup
# requires) into x86-64-v2/: the host loads that one on a CPU without x86-64-v3 (host_main.cpp default_module_path).
# -ffp-contract=off (above) keeps every multiply and add a separate rounding with FMA3 present, and nothing in the module
# tests the CPU: both builds give the same results. Android and Apple keep their toolchain's level.
if((WIN32 OR (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT ANDROID)) AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|x86_64|amd64)$")
    set(nebula_cpu_level_default "x86-64-v3")
else()
    set(nebula_cpu_level_default "")
endif()
set(NEBULA_CPU_LEVEL "${nebula_cpu_level_default}" CACHE STRING "Game module CPU level (-march): x86-64-v3, x86-64-v2, x86-64, or empty for the compiler's default")
if(NEBULA_CPU_LEVEL)
    if(NOT NEBULA_CPU_LEVEL MATCHES "^x86-64(-v[234])?$")
        message(FATAL_ERROR "NEBULA_CPU_LEVEL must be x86-64, x86-64-v2, x86-64-v3, x86-64-v4 or empty")
    endif()
    target_compile_options(smg_game_common INTERFACE -march=${NEBULA_CPU_LEVEL})
endif()
message(STATUS "Nebula game module CPU level: ${NEBULA_CPU_LEVEL}")

# Sanitizer builds (tests only): e.g. -DNEBULA_SANITIZE=address for the module and the host.
set(NEBULA_SANITIZE "" CACHE STRING "Sanitizers for a test build (clang -fsanitize=...)")
if(NEBULA_SANITIZE)
    # A finding ends the run (no recovery): the harness and ctest see it as the crash it is. sanitize-ignore.txt names the
    # one check left out in one place (UBSan's alignment check in the Windows SDK's headers).
    set(NEBULA_SANITIZE_IGNORE "-fsanitize-ignorelist=${CMAKE_CURRENT_SOURCE_DIR}/sanitize-ignore.txt")
    target_compile_options(smg_game_common INTERFACE -fsanitize=${NEBULA_SANITIZE} -fno-sanitize-recover=all
                           -fno-omit-frame-pointer ${NEBULA_SANITIZE_IGNORE})
    # The module's operator new/delete are NebulaArena's; the sanitizer runtime's own definitions give way.
    target_link_options(smg_game_common INTERFACE -fsanitize=${NEBULA_SANITIZE} $<$<PLATFORM_ID:Windows>:LINKER:/force:multiple>)
    if(WIN32 AND NEBULA_SANITIZE MATCHES "address")
        # The module imports the address sanitizer's runtime (a DLL): it is put beside the module, from the compiler that
        # builds it, before the module is linked, since the build's own programs (luma_describe) load the module from there
        # (N-1088). A target of its own, so the two modules do not both copy it at the same time.
        execute_process(COMMAND "${CMAKE_C_COMPILER}" -print-resource-dir OUTPUT_VARIABLE nebula_clang_resource_dir
                        OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE nebula_clang_resource_status)
        file(GLOB nebula_asan_runtime "${nebula_clang_resource_dir}/lib/windows/clang_rt.asan_dynamic-*.dll")
        list(LENGTH nebula_asan_runtime nebula_asan_runtime_count)
        if(NOT nebula_clang_resource_status EQUAL 0 OR NOT nebula_asan_runtime_count EQUAL 1)
            message(FATAL_ERROR "NEBULA_SANITIZE=address: no clang_rt.asan_dynamic-*.dll in '${nebula_clang_resource_dir}/lib/windows'")
        endif()
        add_custom_target(nebula_asan_runtime
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${nebula_asan_runtime}" "${CMAKE_CURRENT_BINARY_DIR}"
            VERBATIM)
        add_dependencies(smg_game nebula_asan_runtime)
        if(TARGET smg_game_plain)
            add_dependencies(smg_game_plain nebula_asan_runtime)
        endif()
    endif()
    if(NEBULA_SANITIZE MATCHES "address")
        # The game's arenas manage their own memory: built uninstrumented, they keep what is free poisoned and
        # what they hand out (NebulaArena.cpp), so overflows and uses after free inside them are reported too. The
        # definition belongs to every target that compiles the file (smg_game_common: the rows module, smg_game_plain and,
        # through native/tests/CMakeLists.txt, native_arena_tests), so no copy of the file can miss it. The option stays
        # on the file: the source as written (smg_game_plain, native_arena_tests) and the rows module's generated copy
        # (the loop above; its -iquote option stays). NebulaArena.cpp stops the build if it is compiled instrumented.
        target_compile_definitions(smg_game_common INTERFACE NEBULA_ASAN_HEAPS=1)
        foreach(arena_file "${petari}/src/Game/System/NebulaArena.cpp" "${CMAKE_CURRENT_BINARY_DIR}/luma/Game/System/NebulaArena.cpp")
            set_property(SOURCE "${arena_file}" APPEND PROPERTY COMPILE_OPTIONS "-fno-sanitize=address")
        endforeach()
    endif()
endif()
if(NEBULA_COVERAGE)
    if(NEBULA_PGO OR NEBULA_LTO)
        message(FATAL_ERROR "NEBULA_COVERAGE counts the code as written: build it without NEBULA_PGO and NEBULA_LTO")
    endif()
    target_compile_options(smg_game_common INTERFACE -fprofile-instr-generate -fcoverage-mapping)
    target_link_options(smg_game_common INTERFACE -fprofile-instr-generate)
    get_target_property(game_exports_all smg_game WINDOWS_EXPORT_ALL_SYMBOLS)
    if(WIN32 AND game_exports_all)
        # The rows module keeps its exports (mods find the game's functions in this build too), less the counters,
        # whose names CMake's own list cuts (../cmake/coverage_exports.py).
        set(game_def "${CMAKE_CURRENT_BINARY_DIR}/smg_game_coverage.def")
        file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/smg_game_objects.txt" CONTENT "$<JOIN:$<TARGET_OBJECTS:smg_game>,\n>\n")
        set_target_properties(smg_game PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS OFF)
        add_custom_command(TARGET smg_game PRE_LINK
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../cmake/coverage_exports.py" --cmake "${CMAKE_COMMAND}"
                    --nm "${CMAKE_NM}" --objects "${CMAKE_CURRENT_BINARY_DIR}/smg_game_objects.txt" --out "${game_def}"
            VERBATIM)
        target_link_options(smg_game PRIVATE "LINKER:/DEF:${game_def}")
    endif()
endif()
# A counting build (coverage, or the profile's training build: tools/gate/pgo.py make): the host asks for the counts
# as it ends (nebula_game_write_counts), since it runs no library's exit.
if(NEBULA_COVERAGE OR CMAKE_CXX_FLAGS MATCHES "fprofile-instr-generate")
    foreach(module IN LISTS game_modules)
        target_sources(${module} PRIVATE coverage_counts.c)
    endforeach()
endif()

# The native game's host (host/host_main.cpp): loads the module and serves it. Built with the host's own C++ library.
# The mods' virtual disc (galaxy::mods) serves this host's disc reads as the windowed host's.
add_executable(nebula_native_host host/host_main.cpp ../runtime/src/whole_lines.cpp ../runtime/src/host_extension.cpp ../runtime/src/luma_services_host.cpp ../runtime/src/luma_system.cpp ../runtime/src/live_pause.cpp ../runtime/src/luma_mods.cpp ../runtime/src/luma_fs.cpp ../runtime/src/luma_net.cpp ../runtime/src/luma_net_reach.cpp ../runtime/src/luma_presence.cpp ../runtime/src/luma_assets.cpp ../runtime/src/luma_audio.cpp ../runtime/src/wiimote_speaker.cpp ../runtime/src/luma_capture.cpp
    ../runtime/src/luma_input.cpp ../runtime/src/input/mod_actions.cpp ../runtime/src/input_bindings.cpp
    ../runtime/src/mod_log.cpp ../runtime/src/mod_check.cpp ../runtime/src/luma_game_store.cpp ../runtime/src/mod_screens.cpp ../runtime/src/mod_start_check.cpp ../runtime/src/mod_plugins.cpp ../runtime/src/game_module.cpp host/luma_guard.cpp host/crash_watch.cpp
    ../runtime/src/luma.cpp ../runtime/src/dev_session.cpp ../runtime/src/mods.cpp ../runtime/src/mod_consent.cpp ../runtime/src/texture_categories.cpp ../runtime/src/dolphin_pack.cpp ../runtime/src/mod_xml.cpp ../runtime/src/atomic_file.cpp ../runtime/src/save_files.cpp ../runtime/src/asset_store.cpp ../runtime/src/async_read.cpp
    ../runtime/src/crash_report.cpp ../runtime/src/discord_presence.cpp ../runtime/src/strict_json.cpp ../runtime/src/mii_import.cpp
    ../runtime/src/mii_formats.cpp ../runtime/src/pointer_control.cpp
    # The start check asks whether the compiler of mods' programs is there (mod_start_check.cpp): the same answer as
    # the windowed host's on Windows (dxc beside the program) and Apple (none yet); elsewhere Vulkan's, whose HLSL
    # front end is part of the program (mod_shader_present_vk.cpp, without the front end itself).
    $<$<PLATFORM_ID:Windows>:../runtime/src/render/mod_shader_compile_d3d12.cpp>
    $<$<PLATFORM_ID:Darwin,iOS>:../runtime/src/render/mtl/mod_shader_compile_mtl.cpp>
    $<$<NOT:$<PLATFORM_ID:Windows,Darwin,iOS>>:../runtime/src/render/vk/mod_shader_present_vk.cpp>)
target_include_directories(nebula_native_host PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../runtime/include")
target_compile_features(nebula_native_host PRIVATE cxx_std_20)
# TLS (BoringSSL) and gzip answers for the net services (luma_net.cpp, net 1.3).
include("${CMAKE_CURRENT_LIST_DIR}/../third_party/boringssl.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../third_party/zlib_inflate.cmake")
target_link_libraries(nebula_native_host PRIVATE nebula_bssl_ssl nebula_zinflate)
target_compile_definitions(nebula_native_host PRIVATE _CRT_SECURE_NO_WARNINGS)
add_dependencies(nebula_native_host ${game_modules})
if(NEBULA_SANITIZE)
    # The host and the libraries it links are built alike: the C++ library's container annotations must agree between
    # them (lld-link's /failifmismatch 'annotate_string'), and their code is checked too (N-1062).
    foreach(target nebula_native_host nebula_bssl_crypto nebula_bssl_ssl nebula_zinflate)
        target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:C,CXX>:-fsanitize=${NEBULA_SANITIZE}
                               -fno-sanitize-recover=all -fno-omit-frame-pointer ${NEBULA_SANITIZE_IGNORE}>)
    endforeach()
    target_link_options(nebula_native_host PRIVATE -fsanitize=${NEBULA_SANITIZE})
endif()

# The game's unit tests (native/tests/CMakeLists.txt), where the build runs its own programs. A toolchain file that
# names the system (platform/apple/toolchain.cmake) makes CMake call any build a cross build; one for this machine's
# own system and processor still runs what it builds.
option(NEBULA_NATIVE_TESTS "Build the game's unit tests" ON)
set(nebula_runs_its_programs ON)
if(CMAKE_CROSSCOMPILING AND NOT (CMAKE_SYSTEM_NAME STREQUAL CMAKE_HOST_SYSTEM_NAME
                                 AND CMAKE_SYSTEM_PROCESSOR STREQUAL CMAKE_HOST_SYSTEM_PROCESSOR))
    set(nebula_runs_its_programs OFF)
endif()
# svc.state (NebulaState.cpp): the writable globals of the game's sources go into named sections, so a snapshot of the world can keep
# them (NebulaStateSections.h says which kind). The mods' kernel, the sound engine and the arenas' own file have none.
foreach(source IN LISTS game_sources)
    if(NOT source MATCHES "\\.cpp$" OR source MATCHES "/(AudioLib|GameAudio|Sound|Speaker|RhythmLib|generated)/"
       OR source MATCHES "/Luma[^/]*\\.cpp$" OR source MATCHES "/System/Nebula(Arena|State|HostHandles)\\.cpp$")
        continue()
    endif()
    if(source MATCHES "/(Render|Ui|Mii)/" OR source MATCHES "/Nebula[^/]*\\.cpp$" OR source MATCHES "/System/(GameAssets|GameFrame|Arenas)\\.cpp$"
       OR source MATCHES "/Util/MotionSignal\\.cpp$")
        set(state_section 2)
    else()
        set(state_section 1)
    endif()
    set(state_files "${source}")
    list(FIND luma_copied_sources "${source}" state_at)
    if(NOT state_at EQUAL -1)
        list(GET luma_copied_copies ${state_at} state_copy)
        list(APPEND state_files "${state_copy}")
    endif()
    set_property(SOURCE ${state_files} APPEND PROPERTY COMPILE_OPTIONS "-include${petari}/include/Game/System/NebulaStateSections.h")
    set_property(SOURCE ${state_files} APPEND PROPERTY COMPILE_DEFINITIONS "NEBULA_STATE_SECTION=${state_section}")
endforeach()

if(NEBULA_NATIVE_TESTS AND NOT ANDROID AND NOT IOS AND nebula_runs_its_programs)
    include(tests/CMakeLists.txt)
endif()

# The rows module compiles the generated copies of the game's sources (the loop near the top), not the sources. A property set on a source as
# written is missing on its copy, and every tour, replay and soak loads the rows module: the sanitizer build was blind to the game's own
# memory for that reason (P-341). The copy keeps its own -iquote option; anything else the source has and its copy lacks stops the configure.
list(LENGTH luma_copied_sources luma_copied_count)
if(luma_copied_count GREATER 0)
    math(EXPR luma_copied_last "${luma_copied_count} - 1")
    foreach(luma_index RANGE ${luma_copied_last})
        list(GET luma_copied_sources ${luma_index} luma_source)
        list(GET luma_copied_copies ${luma_index} luma_copy)
        foreach(luma_property COMPILE_OPTIONS COMPILE_DEFINITIONS COMPILE_FLAGS)
            get_source_file_property(luma_wanted "${luma_source}" ${luma_property})
            get_source_file_property(luma_given "${luma_copy}" ${luma_property})
            if(NOT luma_wanted OR luma_wanted STREQUAL "NOTFOUND")
                continue()
            endif()
            if(luma_property STREQUAL "COMPILE_FLAGS")
                set(luma_items "${luma_wanted}")
                set(luma_has "${luma_given}")
                if(NOT luma_has OR luma_has STREQUAL "NOTFOUND")
                    set(luma_has "")
                endif()
                string(FIND "${luma_has}" "${luma_wanted}" luma_found)
                if(luma_found EQUAL -1)
                    message(FATAL_ERROR "native/CMakeLists.txt: ${luma_source} has the ${luma_property} '${luma_wanted}' and its copy for the rows module (${luma_copy}) has not: set it on the copy too.")
                endif()
                continue()
            endif()
            if(NOT luma_given OR luma_given STREQUAL "NOTFOUND")
                set(luma_given "")
            endif()
            foreach(luma_item IN LISTS luma_wanted)
                if(NOT luma_item IN_LIST luma_given)
                    message(FATAL_ERROR "native/CMakeLists.txt: ${luma_source} has the ${luma_property} '${luma_item}' and its copy for the rows module (${luma_copy}) has not: set it on the copy too.")
                endif()
            endforeach()
        endforeach()
    endforeach()
endif()
