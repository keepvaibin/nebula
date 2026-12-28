# AV1 decoding for movies (a mod's movie cooked to NMOV with AV1 frames, galaxy/render/movie_playback.h):
# dav1d 1.5.1 from third_party/dav1d (BSD-2-Clause, see THIRD-PARTY-NOTICES.md), 8-bit only, built in-tree as the
# static library `nebula_dav1d`, with dav1d's own kernels: the x86-64 ones assembled by NASM (2.14 or later) and the
# aarch64 ones (.S) by the C compiler; each is chosen at run time from the CPU's features, as dav1d chooses them. Other
# CPUs (32-bit x86 and Arm, and aarch64 under MSVC, which needs gas-preprocessor) use its C functions; no target ships
# one. config.h and config.asm are written here from the target, as dav1d's meson would write them (its meson.build
# and src/meson.build give the checks and the file lists below). nebula_dav1d_checkasm() adds dav1d's checkasm, which
# runs every kernel beside its C function on random input and compares the two. Where no NASM 2.14 or later is found,
# an x86-64 build takes the C functions and says so in a warning; NEBULA_DAV1D_REQUIRE_KERNELS makes that an error (for
# a build that ships).

include_guard(GLOBAL)
include(CheckCSourceCompiles)

set(nebula_dav1d_root "${CMAKE_CURRENT_LIST_DIR}/../third_party/dav1d")
set(nebula_dav1d_gen "${CMAKE_BINARY_DIR}/dav1d-gen")

set(nebula_dav1d_x86 0)
set(nebula_dav1d_x86_64 0)
set(nebula_dav1d_aarch64 0)
set(nebula_dav1d_arm 0)
string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" nebula_dav1d_cpu)
if(CMAKE_OSX_ARCHITECTURES)
    string(TOLOWER "${CMAKE_OSX_ARCHITECTURES}" nebula_dav1d_cpu)
endif()
if(ANDROID_ABI)
    string(TOLOWER "${ANDROID_ABI}" nebula_dav1d_cpu)
endif()
if(nebula_dav1d_cpu MATCHES "^(x86_64|amd64|x64)$")
    set(nebula_dav1d_x86 1)
    set(nebula_dav1d_x86_64 1)
elseif(nebula_dav1d_cpu MATCHES "^(x86|i[3-6]86)$")
    set(nebula_dav1d_x86 1)
elseif(nebula_dav1d_cpu MATCHES "^(aarch64|arm64|arm64-v8a)$")
    set(nebula_dav1d_aarch64 1)
elseif(nebula_dav1d_cpu MATCHES "^(arm|armv7|armeabi-v7a)")
    set(nebula_dav1d_arm 1)
endif()

set(nebula_dav1d_unix 1)
set(nebula_dav1d_io 0)
set(nebula_dav1d_auxval 0)
set(nebula_dav1d_prefix_line "")
set(nebula_dav1d_windows_lines "")
if(WIN32)
    set(nebula_dav1d_unix 0)
    set(nebula_dav1d_io 1)
    set(nebula_dav1d_windows_lines "#define _WIN32_WINNT 0x0601\n#define UNICODE 1\n#define _UNICODE 1\n#define _CRT_DECLARE_NONSTDC_NAMES 1\n")
elseif(APPLE)
    # Mach-O names a C symbol with a leading underscore; the kernels name theirs to match (asm.S and x86inc.asm ask
    # whether PREFIX is defined, so it is written only here).
    set(nebula_dav1d_prefix_line "#define PREFIX 1\n")
else()
    # Linux and Android (API 18 and later): getauxval gives the aarch64 kernels' optional features.
    set(nebula_dav1d_auxval 1)
endif()

# The kernels: which ones this target assembles.
# The environment's NEBULA_REQUIRE_NASM is the default: GitHub's jobs that build what players get set it (third_party/boringssl.cmake reads
# it too), so that no package is made with the slow functions and only a warning in a log.
set(nebula_dav1d_require_default OFF)
if("$ENV{NEBULA_REQUIRE_NASM}" STREQUAL "ON")
    set(nebula_dav1d_require_default ON)
endif()
option(NEBULA_DAV1D_REQUIRE_KERNELS "Stop where dav1d's kernels cannot be built (no NASM 2.14 or later on x86-64)" ${nebula_dav1d_require_default})
set(nebula_dav1d_asm 0)
set(nebula_dav1d_asm_lines "")
set(nebula_dav1d_nasm_ok 0)
if(nebula_dav1d_x86_64)
    # NASM: the one CMAKE_ASM_NASM_COMPILER names if it is NASM (a toolchain may name another assembler there: the NDK
    # names its yasm, which has no AVX-512 and is not what dav1d is written for), else one on the PATH or in its
    # installer's folder.
    set(nebula_nasm_named "")
    if(CMAKE_ASM_NASM_COMPILER)
        execute_process(COMMAND "${CMAKE_ASM_NASM_COMPILER}" -v OUTPUT_VARIABLE nebula_nasm_named ERROR_QUIET)
    endif()
    if(NOT nebula_nasm_named MATCHES "^NASM version")
        find_program(NEBULA_NASM nasm
            HINTS "$ENV{LOCALAPPDATA}/bin/NASM" "$ENV{ProgramFiles}/NASM" "$ENV{ProgramW6432}/NASM"
            DOC "NASM, which assembles dav1d's x86-64 kernels")
        if(NEBULA_NASM)
            set(CMAKE_ASM_NASM_COMPILER "${NEBULA_NASM}")
        else()
            unset(CMAKE_ASM_NASM_COMPILER)
        endif()
    endif()
    set(nebula_nasm_why "no NASM was found (https://www.nasm.us; the apt or brew package nasm)")
    if(CMAKE_ASM_NASM_COMPILER)
        execute_process(COMMAND "${CMAKE_ASM_NASM_COMPILER}" -v OUTPUT_VARIABLE nebula_nasm_version
            RESULT_VARIABLE nebula_nasm_result)
        if(nebula_nasm_result EQUAL 0 AND nebula_nasm_version MATCHES "^NASM version ([0-9]+\\.[0-9]+)")
            if(CMAKE_MATCH_1 VERSION_LESS 2.14)
                set(nebula_nasm_why "${CMAKE_ASM_NASM_COMPILER} is NASM ${CMAKE_MATCH_1}, older than 2.14")
            else()
                set(nebula_dav1d_nasm_ok 1)
            endif()
        else()
            set(nebula_nasm_why "${CMAKE_ASM_NASM_COMPILER} -v names no NASM version")
        endif()
    endif()
    if(NOT nebula_dav1d_nasm_ok)
        if(NEBULA_DAV1D_REQUIRE_KERNELS)
            message(FATAL_ERROR "dav1d's x86-64 kernels need NASM 2.14 or later: ${nebula_nasm_why}")
        endif()
        message(WARNING "dav1d's x86-64 kernels are not built, its C functions decode AV1 movies (about three times "
            "slower): ${nebula_nasm_why}. -DCMAKE_ASM_NASM_COMPILER=<path> names one.")
    endif()
endif()
if(nebula_dav1d_nasm_ok)
    if(WIN32)
        set(CMAKE_ASM_NASM_OBJECT_FORMAT win64)
    elseif(APPLE)
        set(CMAKE_ASM_NASM_OBJECT_FORMAT macho64)
    else()
        set(CMAKE_ASM_NASM_OBJECT_FORMAT elf64)
    endif()
    enable_language(ASM_NASM)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_OBJCOPY)
        # NASM writes each source's whole path into its ELF object, and the program's symbol table would keep the folder it was built in
        # (the C compiler has -ffile-prefix-map for that, NASM nothing). The object gives up its local names; the kernels keep theirs.
        list(APPEND CMAKE_ASM_NASM_COMPILE_OBJECT "\"${CMAKE_OBJCOPY}\" --strip-unneeded <OBJECT>")
    endif()
    set(nebula_dav1d_asm 1)
elseif(nebula_dav1d_aarch64 AND NOT MSVC)
    # The .S files through the C compiler, for the C compiler's target (the Mac's toolchain names it for C only).
    if(NOT CMAKE_ASM_COMPILER)
        set(CMAKE_ASM_COMPILER "${CMAKE_C_COMPILER}")
    endif()
    if(CMAKE_C_COMPILER_TARGET AND NOT CMAKE_ASM_COMPILER_TARGET)
        set(CMAKE_ASM_COMPILER_TARGET "${CMAKE_C_COMPILER_TARGET}")
    endif()
    enable_language(ASM)
    set(nebula_dav1d_asm 1)
    # What the assembler takes, tested as dav1d's meson tests it (.func is GNU as only; .arch and .arch_extension
    # as far as this assembler knows them).
    set(CMAKE_REQUIRED_QUIET ON)
    set(nebula_dav1d_main "int main(void) { return 0; }")
    check_c_source_compiles("__asm__(\".func t\"); __asm__(\".endfunc\"); ${nebula_dav1d_main}" NEBULA_DAV1D_AS_FUNC)
    check_c_source_compiles("__asm__(\".arch armv8-a\"); ${nebula_dav1d_main}" NEBULA_DAV1D_AS_ARCH)
    set(nebula_dav1d_arch_level "")
    set(nebula_dav1d_arch_str "")
    if(NEBULA_DAV1D_AS_ARCH)
        set(nebula_dav1d_arch_level "armv8-a")
        foreach(level armv8.2-a armv8.4-a armv8.6-a)
            string(REPLACE "." "_" level_name "${level}")
            check_c_source_compiles("__asm__(\".arch ${level}\"); ${nebula_dav1d_main}" NEBULA_DAV1D_AS_ARCH_${level_name})
            if(NEBULA_DAV1D_AS_ARCH_${level_name})
                set(nebula_dav1d_arch_level "${level}")
            endif()
        endforeach()
        string(REPLACE "." "_" level_name "${nebula_dav1d_arch_level}")
        check_c_source_compiles("__asm__(\".arch ${nebula_dav1d_arch_level}+crc\"); ${nebula_dav1d_main}"
            NEBULA_DAV1D_AS_ARCH_CRC_${level_name})
        if(NEBULA_DAV1D_AS_ARCH_CRC_${level_name})
            string(APPEND nebula_dav1d_arch_level "+crc")
        endif()
        set(nebula_dav1d_arch_str "__asm__(\".arch ${nebula_dav1d_arch_level}\"); ")
        string(APPEND nebula_dav1d_asm_lines "#define AS_ARCH_LEVEL ${nebula_dav1d_arch_level}\n")
    endif()
    set(nebula_dav1d_ext_dotprod "udot v0.4s, v0.16b, v0.16b")
    set(nebula_dav1d_ext_i8mm "usdot v0.4s, v0.16b, v0.16b")
    set(nebula_dav1d_ext_sve "whilelt p0.s, x0, x1")
    set(nebula_dav1d_ext_sve2 "sqrdmulh z0.s, z0.s, z0.s")
    foreach(ext dotprod i8mm sve sve2)
        string(TOUPPER "${ext}" EXT)
        check_c_source_compiles("${nebula_dav1d_arch_str}__asm__(\".arch_extension ${ext}\"); ${nebula_dav1d_main}"
            NEBULA_DAV1D_ARCHEXT_${EXT})
        set(code "${nebula_dav1d_arch_str}")
        if(NEBULA_DAV1D_ARCHEXT_${EXT})
            string(APPEND code "__asm__(\".arch_extension ${ext}\"); ")
        endif()
        string(APPEND code "__asm__(\"${nebula_dav1d_ext_${ext}}\"); ${nebula_dav1d_main}")
        check_c_source_compiles("${code}" NEBULA_DAV1D_HAVE_${EXT})
        set(have_directive 0)
        set(have_instruction 0)
        if(NEBULA_DAV1D_ARCHEXT_${EXT})
            set(have_directive 1)
        endif()
        if(NEBULA_DAV1D_HAVE_${EXT})
            set(have_instruction 1)
        endif()
        string(APPEND nebula_dav1d_asm_lines "#define HAVE_AS_ARCHEXT_${EXT}_DIRECTIVE ${have_directive}\n"
            "#define HAVE_${EXT} ${have_instruction}\n")
    endforeach()
    unset(CMAKE_REQUIRED_QUIET)
    set(have_func 0)
    set(have_arch 0)
    if(NEBULA_DAV1D_AS_FUNC)
        set(have_func 1)
    endif()
    if(NEBULA_DAV1D_AS_ARCH)
        set(have_arch 1)
    endif()
    # Every aarch64 target here builds position-independent code (Android's executables and the Mac's).
    string(APPEND nebula_dav1d_asm_lines "#define HAVE_AS_FUNC ${have_func}\n#define HAVE_AS_ARCH_DIRECTIVE ${have_arch}\n"
        "#define PIC 3\n")
endif()
if(NOT nebula_dav1d_asm_lines MATCHES "HAVE_AS_FUNC")
    string(APPEND nebula_dav1d_asm_lines "#define HAVE_AS_FUNC 0\n#define HAVE_AS_ARCH_DIRECTIVE 0\n")
endif()

file(MAKE_DIRECTORY "${nebula_dav1d_gen}")
set(nebula_dav1d_config "/* written by cmake/dav1d.cmake */
#pragma once
${nebula_dav1d_windows_lines}#define ARCH_AARCH64 ${nebula_dav1d_aarch64}
#define ARCH_ARM ${nebula_dav1d_arm}
#define ARCH_LOONGARCH 0
#define ARCH_LOONGARCH32 0
#define ARCH_LOONGARCH64 0
#define ARCH_PPC64LE 0
#define ARCH_RISCV 0
#define ARCH_RV32 0
#define ARCH_RV64 0
#define ARCH_X86 ${nebula_dav1d_x86}
#define ARCH_X86_32 0
#define ARCH_X86_64 ${nebula_dav1d_x86_64}
#define CONFIG_8BPC 1
#define CONFIG_16BPC 0
#define CONFIG_LOG 0
#define CONFIG_MACOS_KPERF 0
#define ENDIANNESS_BIG 0
#define HAVE_ASM ${nebula_dav1d_asm}
${nebula_dav1d_asm_lines}#define HAVE_C11_GENERIC 1
#define HAVE_CLOCK_GETTIME ${nebula_dav1d_unix}
#define HAVE_DLSYM 0
#define HAVE_POSIX_MEMALIGN ${nebula_dav1d_unix}
#define HAVE_MEMALIGN 0
#define HAVE_ALIGNED_ALLOC 0
#define HAVE_GETAUXVAL ${nebula_dav1d_auxval}
#define HAVE_ELF_AUX_INFO 0
#define HAVE_IO_H ${nebula_dav1d_io}
#define HAVE_SYS_TYPES_H 1
#define HAVE_UNISTD_H ${nebula_dav1d_unix}
#define HAVE_PTHREAD_NP_H 0
#define HAVE_PTHREAD_GETAFFINITY_NP 0
#define HAVE_PTHREAD_SETAFFINITY_NP 0
#define HAVE_PTHREAD_SETNAME_NP 0
#define HAVE_PTHREAD_SET_NAME_NP 0
${nebula_dav1d_prefix_line}#define TRIM_DSP_FUNCTIONS 0
")
file(CONFIGURE OUTPUT "${nebula_dav1d_gen}/config.h" CONTENT "${nebula_dav1d_config}")
file(CONFIGURE OUTPUT "${nebula_dav1d_gen}/vcs_version.h" CONTENT "/* written by cmake/dav1d.cmake */\n#define DAV1D_VERSION \"1.5.1\"\n")
if(nebula_dav1d_x86_64)
    # The SSE kernels in VEX form where the C code is built for AVX (the AVX2 host), as dav1d's meson does from
    # __AVX__, so no code switches between the two encodings.
    get_directory_property(nebula_dav1d_options COMPILE_OPTIONS)
    set(nebula_dav1d_vex 0)
    if(nebula_dav1d_options MATCHES "arch:AVX|-mavx|-march=(x86-64-v[34]|native|haswell|skylake)")
        set(nebula_dav1d_vex 1)
    endif()
    set(nebula_dav1d_asm_prefix "")
    if(nebula_dav1d_prefix_line)
        set(nebula_dav1d_asm_prefix "%define PREFIX 1\n")
    endif()
    file(CONFIGURE OUTPUT "${nebula_dav1d_gen}/config.asm" CONTENT "; written by cmake/dav1d.cmake
%define ARCH_X86_32 0
%define ARCH_X86_64 1
%define PIC 1
%define STACK_ALIGNMENT 16
%define private_prefix dav1d
%define FORCE_VEX_ENCODING ${nebula_dav1d_vex}
${nebula_dav1d_asm_prefix}")
endif()

set(nebula_dav1d_sources
    cdf.c cpu.c ctx.c data.c decode.c dequant_tables.c getbits.c intra_edge.c itx_1d.c lf_mask.c lib.c log.c mem.c
    msac.c obu.c pal.c picture.c qm.c ref.c refmvs.c scan.c tables.c thread_task.c warpmv.c wedge.c)
set(nebula_dav1d_bitdepth_sources
    cdef_apply_tmpl.c cdef_tmpl.c fg_apply_tmpl.c filmgrain_tmpl.c ipred_prepare_tmpl.c ipred_tmpl.c itx_tmpl.c
    lf_apply_tmpl.c loopfilter_tmpl.c looprestoration_tmpl.c lr_apply_tmpl.c mc_tmpl.c recon_tmpl.c)
if(nebula_dav1d_asm AND nebula_dav1d_x86_64)
    # src/meson.build's x86 list: the kernels both bit depths share, then the 8-bit ones.
    list(APPEND nebula_dav1d_sources x86/cpu.c
        x86/cpuid.asm x86/msac.asm x86/pal.asm x86/refmvs.asm x86/itx_avx512.asm x86/cdef_avx2.asm x86/itx_avx2.asm
        x86/cdef_sse.asm x86/itx_sse.asm
        x86/cdef_avx512.asm x86/filmgrain_avx512.asm x86/ipred_avx512.asm x86/loopfilter_avx512.asm
        x86/looprestoration_avx512.asm x86/mc_avx512.asm x86/filmgrain_avx2.asm x86/ipred_avx2.asm
        x86/loopfilter_avx2.asm x86/looprestoration_avx2.asm x86/mc_avx2.asm x86/filmgrain_sse.asm x86/ipred_sse.asm
        x86/loopfilter_sse.asm x86/looprestoration_sse.asm x86/mc_sse.asm)
elseif(nebula_dav1d_asm AND nebula_dav1d_aarch64)
    # src/meson.build's aarch64 list: the kernels both bit depths share, then the 8-bit ones.
    list(APPEND nebula_dav1d_sources arm/cpu.c
        arm/64/itx.S arm/64/looprestoration_common.S arm/64/msac.S arm/64/refmvs.S
        arm/64/cdef.S arm/64/filmgrain.S arm/64/ipred.S arm/64/loopfilter.S arm/64/looprestoration.S arm/64/mc.S
        arm/64/mc_dotprod.S)
endif()
list(TRANSFORM nebula_dav1d_sources PREPEND "${nebula_dav1d_root}/src/")
list(TRANSFORM nebula_dav1d_bitdepth_sources PREPEND "${nebula_dav1d_root}/src/")
if(WIN32)
    list(APPEND nebula_dav1d_sources "${nebula_dav1d_root}/src/win32/thread.c")
endif()

set(nebula_dav1d_includes "${nebula_dav1d_gen}" "${nebula_dav1d_root}" "${nebula_dav1d_root}/include")
if(MSVC AND NOT CMAKE_C_COMPILER_ID STREQUAL "Clang")
    list(APPEND nebula_dav1d_includes "${nebula_dav1d_root}/include/compat/msvc")
else()
    list(APPEND nebula_dav1d_includes "${nebula_dav1d_root}/include/compat/gcc")
endif()

function(nebula_dav1d_flags target)
    target_include_directories(${target} PRIVATE ${nebula_dav1d_includes})
    target_compile_definitions(${target} PRIVATE $<$<COMPILE_LANGUAGE:C>:_FILE_OFFSET_BITS=64>)
    set_target_properties(${target} PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)
    if(MSVC)
        # dav1d's meson for MSVC: its own warnings off, the CRT's "secure" nags off.
        target_compile_definitions(${target} PRIVATE $<$<COMPILE_LANGUAGE:C>:_CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE>)
        target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:C>:/W0 /O2>)
    else()
        target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:C>:-w -O2 -fvisibility=hidden>)
        if(NOT WIN32)
            target_compile_definitions(${target} PRIVATE $<$<COMPILE_LANGUAGE:C,ASM>:_GNU_SOURCE>)
        endif()
    endif()
    if(nebula_dav1d_x86_64 AND nebula_dav1d_asm)
        # NASM's include paths end in a separator (src/ for ext/x86/x86inc.asm, the generated folder for config.asm).
        target_compile_options(${target} PRIVATE
            "$<$<COMPILE_LANGUAGE:ASM_NASM>:-I${nebula_dav1d_root}/src/;-I${nebula_dav1d_gen}/>")
    endif()
endfunction()

add_library(nebula_dav1d_8bpc OBJECT ${nebula_dav1d_bitdepth_sources})
nebula_dav1d_flags(nebula_dav1d_8bpc)
target_compile_definitions(nebula_dav1d_8bpc PRIVATE BITDEPTH=8)

add_library(nebula_dav1d STATIC ${nebula_dav1d_sources} $<TARGET_OBJECTS:nebula_dav1d_8bpc>)
nebula_dav1d_flags(nebula_dav1d)
target_include_directories(nebula_dav1d SYSTEM INTERFACE "${nebula_dav1d_root}/include")
if(NOT WIN32)
    # The thread library at the link only (CMAKE_THREAD_LIBS_INIT: -pthread, -lpthread or nothing where the C library
    # holds it): Threads::Threads also gives every source -pthread, which NASM reads as its -p (pre-include the file
    # "thread"), and dav1d's C needs nothing of it to compile.
    find_package(Threads REQUIRED)
    target_link_libraries(nebula_dav1d PUBLIC ${CMAKE_THREAD_LIBS_INIT})
endif()

# dav1d_checkasm, a test where the build has kernels: every kernel the CPU can run is run beside its C function on
# random input and must give the same output (tests/meson.build's checkasm, 8-bit). A build without kernels has none
# to test ("no tests to perform"), which fails.
function(nebula_dav1d_checkasm)
    if(NOT nebula_dav1d_asm OR TARGET dav1d_checkasm)
        return()
    endif()
    set(root "${nebula_dav1d_root}/tests/checkasm")
    add_library(nebula_dav1d_checkasm_8bpc OBJECT "${root}/cdef.c" "${root}/filmgrain.c" "${root}/ipred.c"
        "${root}/itx.c" "${root}/loopfilter.c" "${root}/looprestoration.c" "${root}/mc.c")
    nebula_dav1d_flags(nebula_dav1d_checkasm_8bpc)
    target_compile_definitions(nebula_dav1d_checkasm_8bpc PRIVATE BITDEPTH=8)
    set(sources "${root}/checkasm.c" "${root}/msac.c" "${root}/pal.c" "${root}/refmvs.c")
    if(nebula_dav1d_x86_64)
        list(APPEND sources "${root}/x86/checkasm.asm")
    else()
        list(APPEND sources "${root}/arm/checkasm_64.S")
    endif()
    add_executable(dav1d_checkasm ${sources} $<TARGET_OBJECTS:nebula_dav1d_checkasm_8bpc>)
    nebula_dav1d_flags(dav1d_checkasm)
    target_link_libraries(dav1d_checkasm PRIVATE nebula_dav1d)
    if(NOT WIN32)
        target_link_libraries(dav1d_checkasm PRIVATE m)
    endif()
    # Its random seed comes from the tree under test (dav1d_checkasm_run.cmake): the same tree gives the same verdict
    # on a retry, and each new tree tries a new seed. The seed is printed.
    add_test(NAME dav1d_checkasm COMMAND "${CMAKE_COMMAND}" "-DCHECKASM=$<TARGET_FILE:dav1d_checkasm>"
        "-DTREE=${nebula_dav1d_root}" -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/dav1d_checkasm_run.cmake")
    set_tests_properties(dav1d_checkasm PROPERTIES PASS_REGULAR_EXPRESSION "checkasm: all [0-9]+ tests passed"
        FAIL_REGULAR_EXPRESSION "FAILED|no tests to perform")
endfunction()
