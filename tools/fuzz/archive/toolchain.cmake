# fuzz.py archive_libraries: the toolchain file the archive build and each library's own configure get (cmake/archive_deps.cmake
# passes it on). Their checks compile in Release: in Debug, clang-cl's -MDd is refused beside -fsanitize=address.
set(CMAKE_TRY_COMPILE_CONFIGURATION Release)
# The static C library, as clang++ links a fuzz target with AddressSanitizer on Windows (it names libcmt whatever
# -fms-runtime-lib says).
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)
# A check's program is linked by lld-link, which adds no sanitizer runtime of its own: AddressSanitizer's, its thunk for the
# static C library and libFuzzer's coverage callbacks are named here, as clang++ names them for a target.
if(CMAKE_HOST_WIN32 AND CMAKE_C_COMPILER)
    get_filename_component(nebula_llvm_bin "${CMAKE_C_COMPILER}" DIRECTORY)
    file(GLOB nebula_clang_rt "${nebula_llvm_bin}/../lib/clang/*/lib/windows")
    list(GET nebula_clang_rt 0 nebula_clang_rt)
    set(CMAKE_EXE_LINKER_FLAGS_INIT "/libpath:\"${nebula_clang_rt}\" clang_rt.asan_dynamic-x86_64.lib
        clang_rt.asan_static_runtime_thunk-x86_64.lib clang_rt.fuzzer_no_main-x86_64.lib")
    string(REPLACE "\n        " " " CMAKE_EXE_LINKER_FLAGS_INIT "${CMAKE_EXE_LINKER_FLAGS_INIT}")
endif()
