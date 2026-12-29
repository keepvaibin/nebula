# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
# The tracer's shader headers made elsewhere (GALAXY_RT_SHADER_DIR_DXIL / _SPIRV): a folder is taken only when its
# header's stamp says it was made from these sources (tools/dev/compile_rt_shaders.py stamp), else the configure stops.
# Never silently: a program with another tree's shaders starts and draws wrong, or refuses its passes on the device.
include_guard(GLOBAL)

# backend: dxil or spirv. Further arguments: files whose change has the folder checked again.
function(nebula_rt_ready_headers backend folder root)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    execute_process(COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${root}/tools/dev/compile_rt_shaders.py" stamp ${backend} "${folder}"
        RESULT_VARIABLE result OUTPUT_VARIABLE said ERROR_VARIABLE said)
    if(NOT result EQUAL 0)
        string(TOUPPER "${backend}" name)
        message(FATAL_ERROR "GALAXY_RT_SHADER_DIR_${name}: ${said}")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${ARGN} "${folder}/rt_shaders_${backend}.h.stamp")
    message(STATUS "The tracer's ${backend} shaders: the ready header in ${folder}")
endfunction()
