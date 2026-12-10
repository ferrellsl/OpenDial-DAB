# welle.io's bundled mpg123 and FAAD2 (src/libs), as static libraries welle_mpg123 and welle_faad.
# Used by the Android build, and by the desktop build with -DOPENDIAL_BUNDLED_LIBS=ON (32-bit
# Windows: MSYS2 has no i686 faad2 or fftw any more). Set WELLE_ROOT to the welle.io checkout first.
# WELLE_BUNDLED_MPG123=OFF skips mpg123 (its compat.h is POSIX-only; Windows uses MSYS2's).
if(NOT DEFINED WELLE_BUNDLED_MPG123)
    set(WELLE_BUNDLED_MPG123 ON)
endif()
if(WELLE_BUNDLED_MPG123)
add_library(welle_mpg123 STATIC
    ${WELLE_ROOT}/src/libs/mpg123/compat.c
    ${WELLE_ROOT}/src/libs/mpg123/compat_str.c
    ${WELLE_ROOT}/src/libs/mpg123/parse.c
    ${WELLE_ROOT}/src/libs/mpg123/frame.c
    ${WELLE_ROOT}/src/libs/mpg123/format.c
    ${WELLE_ROOT}/src/libs/mpg123/dct64.c
    ${WELLE_ROOT}/src/libs/mpg123/equalizer.c
    ${WELLE_ROOT}/src/libs/mpg123/id3.c
    ${WELLE_ROOT}/src/libs/mpg123/icy.c
    ${WELLE_ROOT}/src/libs/mpg123/icy2utf8.c
    ${WELLE_ROOT}/src/libs/mpg123/optimize.c
    ${WELLE_ROOT}/src/libs/mpg123/readers.c
    ${WELLE_ROOT}/src/libs/mpg123/tabinit.c
    ${WELLE_ROOT}/src/libs/mpg123/libmpg123.c
    ${WELLE_ROOT}/src/libs/mpg123/index.c
    ${WELLE_ROOT}/src/libs/mpg123/layer1.c
    ${WELLE_ROOT}/src/libs/mpg123/layer2.c
    ${WELLE_ROOT}/src/libs/mpg123/layer3.c
    ${WELLE_ROOT}/src/libs/mpg123/dither.c
    ${WELLE_ROOT}/src/libs/mpg123/feature.c
    ${WELLE_ROOT}/src/libs/mpg123/synth.c
    ${WELLE_ROOT}/src/libs/mpg123/synth_real.c
    ${WELLE_ROOT}/src/libs/mpg123/ntom.c
    ${WELLE_ROOT}/src/libs/mpg123/synth_8bit.c
    ${WELLE_ROOT}/src/libs/mpg123/synth_s32.c
    ${WELLE_ROOT}/src/libs/mpg123/stringbuf.c)
target_compile_definitions(welle_mpg123 PRIVATE OPT_GENERIC)
target_include_directories(welle_mpg123 PUBLIC ${WELLE_ROOT}/src/libs/mpg123)
endif()

add_library(welle_faad STATIC
    ${WELLE_ROOT}/src/libs/faad2/libfaad/bits.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/cfft.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/common.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/decoder.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/drc.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/drm_dec.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/error.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/filtbank.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/hcr.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/huffman.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/ic_predict.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/is.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/lt_predict.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/mdct.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/mp4.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/ms.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/output.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/pns.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/ps_dec.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/ps_syntax.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/pulse.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/rvlc.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/sbr_dct.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/sbr_dec.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/sbr_e_nf.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/sbr_fbt.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/sbr_hfadj.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/sbr_hfgen.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/sbr_huff.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/sbr_qmf.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/sbr_syntax.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/sbr_tf_grid.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/specrec.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/ssr.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/ssr_fb.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/ssr_ipqf.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/syntax.c
    ${WELLE_ROOT}/src/libs/faad2/libfaad/tns.c)
target_compile_definitions(welle_faad PRIVATE HAVE_CONFIG_H)
target_include_directories(welle_faad PRIVATE ${WELLE_ROOT}/src/libs/faad2 ${WELLE_ROOT}/src/libs/faad2/libfaad
    ${WELLE_ROOT}/src/libs/faad2/libfaad/codebook PUBLIC ${WELLE_ROOT}/src/libs/faad2/include)
