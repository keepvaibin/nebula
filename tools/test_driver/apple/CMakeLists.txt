# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
# The test runs' extension (--extension, tools/test_driver/extension) alone, for a Mac: the Apple builds
# (platform/apple, platform/ios) do not configure the root CMakeLists.txt, whose test_driver.cmake makes it on Windows and
# Linux. The extension's pictures are the renderer's own (the harness's `picture` steps), so a lab Mac takes them without
# Screen Recording, which a managed Mac may not grant (docs/plan/apple/LAB-VERIFY.sh). Never in an install.
#
#   cmake -S tools/test_driver/apple -B <build> -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake_minimum_required(VERSION 3.24)
project(NebulaTestExtensionApple LANGUAGES C CXX)

get_filename_component(nebula_root "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
set(test_extension "${nebula_root}/tools/test_driver/extension")
if(NOT CMAKE_OSX_ARCHITECTURES)
    # The app is universal; Rosetta's runs load the extension too.
    set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64")
endif()
add_library(nebula_test_extension MODULE "${test_extension}/test_extension.cpp" "${test_extension}/harness.cpp"
    "${test_extension}/test_services.cpp" "${test_extension}/data_guard.cpp" "${test_extension}/process_memory.cpp"
    "${test_extension}/heap_callers.cpp" "${nebula_root}/runtime/src/hidden_start.cpp")
# galaxy_runtime_abi's folders (cmake/runtime_libs.cmake), the runtime's own headers and the game's switch
# (Game/Render/RenderPath.hpp, header only).
target_include_directories(nebula_test_extension PRIVATE "${nebula_root}/runtime/include" "${nebula_root}/native/include"
    "${nebula_root}/runtime/src" "${nebula_root}/native/petari/include" "${test_extension}")
target_compile_features(nebula_test_extension PRIVATE cxx_std_20)
target_link_libraries(nebula_test_extension PRIVATE ${CMAKE_DL_LIBS})
