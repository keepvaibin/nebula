# One of AMD's files in the private copy, with some of its text changed: AMD's text and the text in its place, pair by pair. The
# configure stops where AMD's is not in the file exactly once: that SDK is another one, and the fault has to be looked at again.
function(nebula_fidelityfx_vulkan_change source destination file)
    file(READ "${source}/${file}" contents)
    math(EXPR last "${ARGC} - 2")
    foreach(was RANGE 3 ${last} 2)
        math(EXPR now "${was} + 1")
        string(FIND "${contents}" "${ARGV${was}}" first)
        string(FIND "${contents}" "${ARGV${was}}" again REVERSE)
        if(first EQUAL -1 OR NOT first EQUAL again)
            message(FATAL_ERROR "The FidelityFX SDK's ${file} is not the one of 1.1.4, so cmake/fidelityfx_vulkan_fixes.cmake cannot mend it. "
                                "This is not in it exactly once: ${ARGV${was}}")
        endif()
        string(REPLACE "${ARGV${was}}" "${ARGV${now}}" contents "${contents}")
    endforeach()
    file(WRITE "${destination}/${file}.new" "${contents}")
    configure_file("${destination}/${file}.new" "${destination}/${file}" COPYONLY)
endfunction()

# FidelityFX SDK 1.1.4 creates FP16 luma history but its Vulkan shader declares rgba8.
# https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/issues/161
# Patch a private SDK copy so external dependency caches and other builds remain untouched.
function(nebula_fidelityfx_vulkan_sdk source destination result)
    set(callback "include/FidelityFX/gpu/fsr3upscaler/ffx_fsr3upscaler_callbacks_glsl.h")
    if(NOT EXISTS "${destination}/${callback}")
        file(MAKE_DIRECTORY "${destination}")
        file(COPY "${source}/" DESTINATION "${destination}")
    endif()
    file(READ "${source}/${callback}" contents)
    string(REPLACE "FSR3UPSCALER_BIND_UAV_LUMA_HISTORY, rgba8)"
                   "FSR3UPSCALER_BIND_UAV_LUMA_HISTORY, rgba16f)" contents "${contents}")
    file(WRITE "${destination}/${callback}.new" "${contents}")
    configure_file("${destination}/${callback}.new" "${destination}/${callback}" COPYONLY)
    # Its swap chain's threads wake each other by three events it gives names, and Windows gives every process that asks for a
    # name the same event: with two games running, one takes the other's wake, and both wait for ever. AMD's Direct3D 12 swap
    # chain gives them no names.
    set(swap_chain "src/backends/vk/FrameInterpolationSwapchain/FrameInterpolationSwapchainVK")
    nebula_fidelityfx_vulkan_change("${source}" "${destination}" "${swap_chain}.cpp"
        [[TEXT("PresentEvent"))]] "nullptr)"
        [[TEXT("InterpolationEvent"))]] "nullptr)"
        [[TEXT("PacerEvent"))]] "nullptr)")
    set(${result} "${destination}" PARENT_SCOPE)
endfunction()
