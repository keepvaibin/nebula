# rcheevos 12.5.0 (third_party/rcheevos: include/, rc_client, rapi and the achievement runtime; MIT, see
# THIRD-PARTY-NOTICES.md) as the static library nebula_rcheevos: RetroAchievements (runtime/src/retro). It has no
# network code of its own and hashes no files here (no RC_CLIENT_SUPPORTS_HASH). Included by each build that links it.
include_guard(GLOBAL)

set(nebula_rc_dir "${CMAKE_CURRENT_LIST_DIR}/rcheevos")
set(nebula_rc_sources)
foreach(name rc_client rc_compat rc_util rc_version)
    list(APPEND nebula_rc_sources "${nebula_rc_dir}/src/${name}.c")
endforeach()
foreach(name rc_api_common rc_api_editor rc_api_info rc_api_runtime rc_api_user)
    list(APPEND nebula_rc_sources "${nebula_rc_dir}/src/rapi/${name}.c")
endforeach()
foreach(name alloc condition condset consoleinfo format lboard memref operand rc_validate richpresence runtime
             runtime_progress trigger value)
    list(APPEND nebula_rc_sources "${nebula_rc_dir}/src/rcheevos/${name}.c")
endforeach()
list(APPEND nebula_rc_sources "${nebula_rc_dir}/src/rhash/md5.c")
add_library(nebula_rcheevos STATIC ${nebula_rc_sources})
target_include_directories(nebula_rcheevos SYSTEM PUBLIC "${nebula_rc_dir}/include")
target_compile_definitions(nebula_rcheevos PUBLIC RC_STATIC)
set_target_properties(nebula_rcheevos PROPERTIES C_STANDARD 11 POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(nebula_rcheevos PRIVATE /w)
    target_compile_definitions(nebula_rcheevos PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(nebula_rcheevos PRIVATE -w)
    # rc_internal.h RC_OFFSETOF takes a member's place through a null pointer (12.5.0; no memory is read). The files stay as
    # released, so the undefined-behaviour sanitizer's `null` and `object-size` checks are off for this library; its others and the
    # address sanitizer, which stops at a real null read or one past an object's end, stay on.
    if(CMAKE_C_FLAGS MATCHES "-fsanitize=[a-z,]*undefined")
        target_compile_options(nebula_rcheevos PRIVATE -fno-sanitize=null,object-size)
    endif()
endif()
