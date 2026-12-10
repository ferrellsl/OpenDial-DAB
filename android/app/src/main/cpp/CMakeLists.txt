# OpenDial-DAB for Android: welle.io's DAB backend + OpenDial's USB RTL-SDR source + JNI.
# On Android welle.io is built the way welle.io's own Android build does it: KISS FFT, and its
# bundled FAAD2 and mpg123 (src/libs). libusb and librtlsdr (RTL-SDR Blog fork with
# rtlsdr_open_fd(), for Android's USB file descriptors) come from OpenDial, under external/.
cmake_minimum_required(VERSION 3.22.1)
project(opendialdab C CXX)

set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../../../../..)        # the repository root
set(W ${ROOT}/external/welle.io)
set(EXT ${CMAKE_CURRENT_SOURCE_DIR}/external)

set(CMAKE_C_FLAGS_RELEASE "-O2")
set(CMAKE_CXX_FLAGS_RELEASE "-O2")

# ---- libusb (Linux/Android backend; android/config.h replaces ./configure) ----
add_library(usb-1.0 STATIC
    ${EXT}/libusb/libusb/core.c ${EXT}/libusb/libusb/descriptor.c ${EXT}/libusb/libusb/hotplug.c
    ${EXT}/libusb/libusb/io.c ${EXT}/libusb/libusb/strerror.c ${EXT}/libusb/libusb/sync.c
    ${EXT}/libusb/libusb/os/linux_usbfs.c ${EXT}/libusb/libusb/os/events_posix.c
    ${EXT}/libusb/libusb/os/threads_posix.c ${EXT}/libusb/libusb/os/linux_netlink.c)
target_include_directories(usb-1.0 PRIVATE ${EXT}/libusb/android ${EXT}/libusb/libusb/os)
target_include_directories(usb-1.0 PUBLIC ${EXT}/libusb/libusb)
target_link_libraries(usb-1.0 PUBLIC log)

# ---- librtlsdr ----
add_library(rtlsdr STATIC
    ${EXT}/rtl-sdr-blog/src/librtlsdr.c ${EXT}/rtl-sdr-blog/src/tuner_e4k.c
    ${EXT}/rtl-sdr-blog/src/tuner_fc0012.c ${EXT}/rtl-sdr-blog/src/tuner_fc0013.c
    ${EXT}/rtl-sdr-blog/src/tuner_fc2580.c ${EXT}/rtl-sdr-blog/src/tuner_r82xx.c)
target_include_directories(rtlsdr PUBLIC ${EXT}/rtl-sdr-blog/include)
target_compile_definitions(rtlsdr PUBLIC rtlsdr_STATIC)
target_link_libraries(rtlsdr PUBLIC usb-1.0)

# ---- welle.io: bundled mpg123 and FAAD2, KISS FFT ----
add_library(welle_mpg123 STATIC
    ${W}/src/libs/mpg123/compat.c
    ${W}/src/libs/mpg123/compat_str.c
    ${W}/src/libs/mpg123/parse.c
    ${W}/src/libs/mpg123/frame.c
    ${W}/src/libs/mpg123/format.c
    ${W}/src/libs/mpg123/dct64.c
    ${W}/src/libs/mpg123/equalizer.c
    ${W}/src/libs/mpg123/id3.c
    ${W}/src/libs/mpg123/icy.c
    ${W}/src/libs/mpg123/icy2utf8.c
    ${W}/src/libs/mpg123/optimize.c
    ${W}/src/libs/mpg123/readers.c
    ${W}/src/libs/mpg123/tabinit.c
    ${W}/src/libs/mpg123/libmpg123.c
    ${W}/src/libs/mpg123/index.c
    ${W}/src/libs/mpg123/layer1.c
    ${W}/src/libs/mpg123/layer2.c
    ${W}/src/libs/mpg123/layer3.c
    ${W}/src/libs/mpg123/dither.c
    ${W}/src/libs/mpg123/feature.c
    ${W}/src/libs/mpg123/synth.c
    ${W}/src/libs/mpg123/synth_real.c
    ${W}/src/libs/mpg123/ntom.c
    ${W}/src/libs/mpg123/synth_8bit.c
    ${W}/src/libs/mpg123/synth_s32.c
    ${W}/src/libs/mpg123/stringbuf.c)
target_compile_definitions(welle_mpg123 PRIVATE OPT_GENERIC)
target_include_directories(welle_mpg123 PUBLIC ${W}/src/libs/mpg123)

add_library(welle_faad STATIC
    ${W}/src/libs/faad2/libfaad/bits.c
    ${W}/src/libs/faad2/libfaad/cfft.c
    ${W}/src/libs/faad2/libfaad/common.c
    ${W}/src/libs/faad2/libfaad/decoder.c
    ${W}/src/libs/faad2/libfaad/drc.c
    ${W}/src/libs/faad2/libfaad/drm_dec.c
    ${W}/src/libs/faad2/libfaad/error.c
    ${W}/src/libs/faad2/libfaad/filtbank.c
    ${W}/src/libs/faad2/libfaad/hcr.c
    ${W}/src/libs/faad2/libfaad/huffman.c
    ${W}/src/libs/faad2/libfaad/ic_predict.c
    ${W}/src/libs/faad2/libfaad/is.c
    ${W}/src/libs/faad2/libfaad/lt_predict.c
    ${W}/src/libs/faad2/libfaad/mdct.c
    ${W}/src/libs/faad2/libfaad/mp4.c
    ${W}/src/libs/faad2/libfaad/ms.c
    ${W}/src/libs/faad2/libfaad/output.c
    ${W}/src/libs/faad2/libfaad/pns.c
    ${W}/src/libs/faad2/libfaad/ps_dec.c
    ${W}/src/libs/faad2/libfaad/ps_syntax.c
    ${W}/src/libs/faad2/libfaad/pulse.c
    ${W}/src/libs/faad2/libfaad/rvlc.c
    ${W}/src/libs/faad2/libfaad/sbr_dct.c
    ${W}/src/libs/faad2/libfaad/sbr_dec.c
    ${W}/src/libs/faad2/libfaad/sbr_e_nf.c
    ${W}/src/libs/faad2/libfaad/sbr_fbt.c
    ${W}/src/libs/faad2/libfaad/sbr_hfadj.c
    ${W}/src/libs/faad2/libfaad/sbr_hfgen.c
    ${W}/src/libs/faad2/libfaad/sbr_huff.c
    ${W}/src/libs/faad2/libfaad/sbr_qmf.c
    ${W}/src/libs/faad2/libfaad/sbr_syntax.c
    ${W}/src/libs/faad2/libfaad/sbr_tf_grid.c
    ${W}/src/libs/faad2/libfaad/specrec.c
    ${W}/src/libs/faad2/libfaad/ssr.c
    ${W}/src/libs/faad2/libfaad/ssr_fb.c
    ${W}/src/libs/faad2/libfaad/ssr_ipqf.c
    ${W}/src/libs/faad2/libfaad/syntax.c
    ${W}/src/libs/faad2/libfaad/tns.c)
target_compile_definitions(welle_faad PRIVATE HAVE_CONFIG_H)
target_include_directories(welle_faad PRIVATE ${W}/src/libs/faad2 ${W}/src/libs/faad2/libfaad
    ${W}/src/libs/faad2/libfaad/codebook PUBLIC ${W}/src/libs/faad2/include)

add_library(welle_backend STATIC
    ${W}/src/backend/ensemble_wait.cpp ${W}/src/backend/dab-audio.cpp ${W}/src/backend/decoder_adapter.cpp
    ${W}/src/backend/dab_decoder.cpp ${W}/src/backend/mp2_scf_crc.cpp ${W}/src/backend/dabplus_decoder.cpp
    ${W}/src/backend/charsets.cpp ${W}/src/backend/dab-constants.cpp ${W}/src/backend/mot_manager.cpp
    ${W}/src/backend/mot-carousel.cpp ${W}/src/backend/packet-decoder.cpp ${W}/src/backend/pad_decoder.cpp
    ${W}/src/backend/spi-decoder.cpp ${W}/src/backend/eep-protection.cpp ${W}/src/backend/fib-processor.cpp
    ${W}/src/backend/fic-handler.cpp ${W}/src/backend/msc-handler.cpp ${W}/src/backend/freq-interleaver.cpp
    ${W}/src/backend/ofdm-decoder.cpp ${W}/src/backend/ofdm-processor.cpp ${W}/src/backend/coarse-frequency.cpp
    ${W}/src/backend/phasereference.cpp ${W}/src/backend/phasetable.cpp ${W}/src/backend/tii-decoder.cpp
    ${W}/src/backend/protTables.cpp ${W}/src/backend/radio-receiver.cpp ${W}/src/backend/tools.cpp
    ${W}/src/backend/uep-protection.cpp ${W}/src/backend/viterbi.cpp
    ${W}/src/various/channels.cpp ${W}/src/various/fft.cpp ${W}/src/various/profiling.cpp
    ${W}/src/libs/kiss_fft/kiss_fft.c
    ${W}/src/libs/fec/decode_rs_char.c ${W}/src/libs/fec/encode_rs_char.c ${W}/src/libs/fec/init_rs_char.c)
set_target_properties(welle_backend PROPERTIES CXX_STANDARD 17)
target_compile_definitions(welle_backend PUBLIC KISSFFT DABLIN_AAC_FAAD2 _USE_MATH_DEFINES)
target_include_directories(welle_backend PUBLIC
    ${W}/src ${W}/src/backend ${W}/src/various ${W}/src/input ${W}/src/libs/fec ${W}/src/libs/kiss_fft)
target_link_libraries(welle_backend PUBLIC welle_faad welle_mpg123)

# ---- the engine (shared with the Windows/Linux build) and the JNI layer ----
add_library(opendialdab SHARED ${ROOT}/engine/dab_engine.cpp native-lib.cpp)
set_target_properties(opendialdab PROPERTIES CXX_STANDARD 17)
target_include_directories(opendialdab PRIVATE ${ROOT}/engine ${ROOT}/engine/iq)
target_link_libraries(opendialdab welle_backend rtlsdr usb-1.0 log android)
target_link_options(opendialdab PRIVATE "-Wl,-z,max-page-size=16384")   # 16 KB pages (Android 15+)
