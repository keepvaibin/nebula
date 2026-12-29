# AMD FidelityFX FSR 3.1's upscaler (MIT) for the D3D12 renderer: FidelityFX SDK 1.1.4 downloaded at configure time
# (pinned, checked by SHA-256) and its FSR 3 upscaler and DX12 backend libraries built once per build tree with the
# SDK's own build and shader compiler, or taken built from NEBULA_FFX_PREBUILT (cmake/fidelityfx_prebuilt.cmake).
# Defines `nebula_fidelityfx` (empty when NEBULA_FSR3 is off).

include("${CMAKE_CURRENT_LIST_DIR}/fidelityfx_vk_shaders.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/fidelityfx_prebuilt.cmake")

option(NEBULA_FSR3 "Build AMD FSR 3 (FidelityFX SDK 1.1.4) into the D3D12 renderer" ON)
add_library(nebula_fidelityfx INTERFACE)
if(NOT NEBULA_FSR3)
    nebula_fsr3_left_out("NEBULA_FSR3 is OFF")
    return()
endif()

include(FetchContent)
nebula_fidelityfx_archive(nebula_ffx_archive)
FetchContent_Declare(fidelityfx_sdk
    URL "${nebula_ffx_archive}"
    URL_HASH SHA256=25c46398a656150397597f78d44bf7cb445e9e177dd116b309bbfdf50d50cc9f
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE SOURCE_SUBDIR "nebula-no-cmake")
FetchContent_MakeAvailable(fidelityfx_sdk)

set(nebula_ffx_sdk "${fidelityfx_sdk_SOURCE_DIR}/sdk")
set(nebula_ffx_libs "${nebula_ffx_sdk}/bin/ffx_sdk")
set(nebula_ffx_dx12_names ffx_fsr3upscaler_x64.lib ffx_frameinterpolation_x64.lib ffx_opticalflow_x64.lib ffx_backend_dx12_x64.lib)
set(nebula_ffx_stamp "${CMAKE_BINARY_DIR}/fidelityfx-fg.built")
set(nebula_ffx_said "${nebula_ffx_sdk}\n")
set(nebula_ffx_ready FALSE)
set(nebula_ffx_built "")
if(EXISTS "${nebula_ffx_stamp}")
    file(READ "${nebula_ffx_stamp}" nebula_ffx_built)
endif()
if(NEBULA_FFX_PREBUILT)
    nebula_ffx_inputs(dx12 nebula_ffx_said)
    nebula_ffx_prebuilt_fits(dx12 "${nebula_ffx_said}" nebula_ffx_ready ${nebula_ffx_dx12_names})
    # A tree's own libraries made from something else are made again: they are what gets kept.
    if(NOT nebula_ffx_ready AND EXISTS "${nebula_ffx_stamp}" AND NOT nebula_ffx_built STREQUAL nebula_ffx_said)
        file(REMOVE_RECURSE "${CMAKE_BINARY_DIR}/fidelityfx-build")
        file(REMOVE "${nebula_ffx_stamp}")
    endif()
endif()
if(nebula_ffx_ready)
    message(STATUS "The FidelityFX SDK's FSR 3 libraries: the built ones in ${NEBULA_FFX_PREBUILT}")
    set(nebula_ffx_libs "${NEBULA_FFX_PREBUILT}/dx12")
else()
    if(NOT EXISTS "${nebula_ffx_stamp}")
        message(STATUS "Building the FidelityFX SDK's FSR 3 upscaler")
        set(build "${CMAKE_BINARY_DIR}/fidelityfx-build")
        # The SDK's projects are Visual Studio ones (its shader permutations are custom build steps).
        execute_process(
            COMMAND "${CMAKE_COMMAND}" -S "${nebula_ffx_sdk}" -B "${build}" -G "Visual Studio 17 2022" -A x64
                    -DFFX_API_BACKEND=DX12_X64 -DFFX_FSR3=ON -DFFX_FSR3UPSCALER=ON -DFFX_FI=ON -DFFX_OF=ON -DFFX_AUTO_COMPILE_SHADERS=ON
            RESULT_VARIABLE result OUTPUT_QUIET ERROR_VARIABLE errors)
        if(NOT result EQUAL 0)
            message(FATAL_ERROR "Configuring the FidelityFX SDK failed:\n${errors}")
        endif()
        execute_process(
            COMMAND "${CMAKE_COMMAND}" --build "${build}" --config Release
                    --target ffx_fsr3upscaler_x64 ffx_frameinterpolation_x64 ffx_opticalflow_x64 ffx_backend_dx12_x64
            RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
        if(NOT result EQUAL 0)
            message(FATAL_ERROR "Building the FidelityFX SDK failed:\n${output}\n${errors}")
        endif()
        file(WRITE "${nebula_ffx_stamp}" "${nebula_ffx_said}")
    endif()
    if(NEBULA_FFX_PREBUILT)
        set(nebula_ffx_made ${nebula_ffx_dx12_names})
        list(TRANSFORM nebula_ffx_made PREPEND "${nebula_ffx_libs}/")
        nebula_ffx_prebuilt_keep(dx12 "${nebula_ffx_said}" ${nebula_ffx_made})
    endif()
endif()

target_include_directories(nebula_fidelityfx SYSTEM INTERFACE "${nebula_ffx_sdk}/include")
target_link_libraries(nebula_fidelityfx INTERFACE
    "${nebula_ffx_libs}/ffx_fsr3upscaler_x64.lib" "${nebula_ffx_libs}/ffx_frameinterpolation_x64.lib"
    "${nebula_ffx_libs}/ffx_opticalflow_x64.lib" "${nebula_ffx_libs}/ffx_backend_dx12_x64.lib")
target_compile_definitions(nebula_fidelityfx INTERFACE GALAXY_WITH_FSR3=1 GALAXY_WITH_FSR3_FG=1)

# Its Vulkan backend, for the Vulkan renderer: the SDK's projects again over the Vulkan headers, with the backend's Vulkan
# names prefixed (runtime/src/render/vk/ffx_vk_names.h: volk defines the plain names as data).
function(nebula_fidelityfx_vulkan headers)
    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/fidelityfx_vulkan_fixes.cmake")
    nebula_fidelityfx_vulkan_sdk("${nebula_ffx_sdk}" "${CMAKE_BINARY_DIR}/fidelityfx-sdk-vulkan-fixed" fixed_sdk)
    # Named by the file that changes AMD's text: a build folder from before a change makes the backend again.
    file(SHA256 "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/fidelityfx_vulkan_fixes.cmake" fixes)
    string(SUBSTRING "${fixes}" 0 16 fixes)
    set(stamp "${CMAKE_BINARY_DIR}/fidelityfx-fg-vk-${fixes}.built")
    set(said "${nebula_ffx_sdk}\n")
    set(ready FALSE)
    set(vk_library "${fixed_sdk}/bin/ffx_sdk/ffx_backend_vk_x64.lib")
    if(NEBULA_FFX_PREBUILT)
        nebula_ffx_inputs(vk said)
        nebula_ffx_prebuilt_fits(vk "${said}" ready ffx_backend_vk_x64.lib)
        if(NOT ready AND EXISTS "${stamp}")
            file(READ "${stamp}" built)
            if(NOT built STREQUAL said)
                file(REMOVE_RECURSE "${CMAKE_BINARY_DIR}/fidelityfx-vk-luma16-build")
                file(REMOVE "${stamp}")
            endif()
        endif()
    endif()
    if(ready)
        message(STATUS "The FidelityFX SDK's Vulkan backend: the built one in ${NEBULA_FFX_PREBUILT}")
        set(vk_library "${NEBULA_FFX_PREBUILT}/vk/ffx_backend_vk_x64.lib")
    else()
        if(NOT EXISTS "${stamp}")
            message(STATUS "Building the FidelityFX SDK's Vulkan backend")
            set(build "${CMAKE_BINARY_DIR}/fidelityfx-vk-luma16-build")
            set(names "${CMAKE_SOURCE_DIR}/runtime/src/render/vk/ffx_vk_names.h")
            # Its project asks for a Vulkan library; a static library links none.
            set(no_library "${CMAKE_BINARY_DIR}/fidelityfx-vk-no-library.lib")
            file(TOUCH "${no_library}")
            execute_process(
                COMMAND "${CMAKE_COMMAND}" -S "${fixed_sdk}" -B "${build}" -G "Visual Studio 17 2022" -A x64
                        -DFFX_API_BACKEND=VK_X64 -DFFX_FSR3=ON -DFFX_FSR3UPSCALER=ON -DFFX_FI=ON -DFFX_OF=ON -DFFX_AUTO_COMPILE_SHADERS=ON
                        "-DVulkan_INCLUDE_DIR=${headers}" "-DVulkan_LIBRARY=${no_library}" "-DCMAKE_CXX_FLAGS_INIT=/FI\"${names}\""
                RESULT_VARIABLE result OUTPUT_QUIET ERROR_VARIABLE errors)
            if(NOT result EQUAL 0)
                message(FATAL_ERROR "Configuring the FidelityFX SDK for Vulkan failed:\n${errors}")
            endif()
            execute_process(
                COMMAND "${CMAKE_COMMAND}" --build "${build}" --config Release --target ffx_backend_vk_x64
                RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
            if(NOT result EQUAL 0)
                message(FATAL_ERROR "Building the FidelityFX SDK's Vulkan backend failed:\n${output}\n${errors}")
            endif()
            file(WRITE "${stamp}" "${said}")
            file(WRITE "${build}/src/backends/shaders/vk/nebula-luma16.txt" "rgba16f\n")
        endif()
        if(NEBULA_FFX_PREBUILT)
            nebula_ffx_prebuilt_keep(vk "${said}" "${vk_library}")
        endif()
    endif()
    add_library(nebula_fidelityfx_vk INTERFACE)
    target_include_directories(nebula_fidelityfx_vk SYSTEM INTERFACE "${nebula_ffx_sdk}/include")
    target_link_libraries(nebula_fidelityfx_vk INTERFACE
        "${nebula_ffx_libs}/ffx_fsr3upscaler_x64.lib" "${nebula_ffx_libs}/ffx_frameinterpolation_x64.lib"
        "${nebula_ffx_libs}/ffx_opticalflow_x64.lib" "${vk_library}")
    target_compile_definitions(nebula_fidelityfx_vk INTERFACE GALAXY_WITH_FSR3_VK=1 GALAXY_WITH_FSR3=1 GALAXY_WITH_FSR3_FG=1)
endfunction()
