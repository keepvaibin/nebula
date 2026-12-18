# libwebp 1.6.0's decoder alone (third_party/libwebp: src/dec, the decoding dsp and utils, as upstream's
# libwebpdecoder; BSD-3-Clause, see THIRD-PARTY-NOTICES.md) as the static library nebula_webpdec: mods' WebP icons,
# banners and pictures (texture_pack_codecs.cpp). Single-threaded (no WEBP_USE_THREAD). SSE2 on x86-64 (and SSE4.1
# and AVX2 with MSVC, picked from the CPU at run time); NEON on arm64. Included by each build that links it;
# include_guard keeps one target a build folder.
include_guard(GLOBAL)

set(nebula_webp_dir "${CMAKE_CURRENT_LIST_DIR}/libwebp")
set(nebula_webp_sources)
foreach(name alpha_dec buffer_dec frame_dec idec_dec io_dec quant_dec tree_dec vp8_dec vp8l_dec webp_dec)
    list(APPEND nebula_webp_sources "${nebula_webp_dir}/src/dec/${name}.c")
endforeach()
foreach(name alpha_processing cpu dec dec_clip_tables filters lossless rescaler upsampling yuv
             alpha_processing_sse2 dec_sse2 filters_sse2 lossless_sse2 rescaler_sse2 upsampling_sse2 yuv_sse2
             alpha_processing_sse41 dec_sse41 lossless_sse41 upsampling_sse41 yuv_sse41 lossless_avx2
             alpha_processing_neon dec_neon filters_neon lossless_neon rescaler_neon upsampling_neon yuv_neon)
    list(APPEND nebula_webp_sources "${nebula_webp_dir}/src/dsp/${name}.c")
endforeach()
foreach(name bit_reader_utils color_cache_utils filters_utils huffman_utils palette quant_levels_dec_utils
             rescaler_utils random_utils thread_utils utils)
    list(APPEND nebula_webp_sources "${nebula_webp_dir}/src/utils/${name}.c")
endforeach()
add_library(nebula_webpdec STATIC ${nebula_webp_sources})
# libwebp names its own headers from its top folder ("src/dsp/dsp.h"); a user includes src/webp/decode.h.
target_include_directories(nebula_webpdec SYSTEM PUBLIC "${nebula_webp_dir}")
set_target_properties(nebula_webpdec PROPERTIES C_STANDARD 11 POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(nebula_webpdec PRIVATE /w)
    target_compile_definitions(nebula_webpdec PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    # No -msse4.1 or -mavx2: the SSE4.1 and AVX2 files are then empty and x86-64 takes the SSE2 paths (a Mac's two-CPU
    # build passes one set of options to both).
    target_compile_options(nebula_webpdec PRIVATE -w)
endif()
