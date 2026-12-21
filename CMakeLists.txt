# OpenDial-DAB: DAB/DAB+ for OpenDial, built on welle.io's DAB backend.
#
# Windows: MSYS2 MinGW-w64 (C:\msys64\mingw64) + CMake + Ninja, like OpenDial's windows/ build.
#   needs mingw-w64-x86_64-{gcc,cmake,ninja,fftw,faad2,mpg123}
# 32-bit Windows (C:\msys64\mingw32): -DOPENDIAL_BUNDLED_LIBS=ON builds welle.io's own FAAD2
#   and KISS FFT instead (MSYS2 has no i686 faad2/fftw); needs mingw-w64-i686-{gcc,cmake,ninja,mpg123}.
# The welle.io sources are used unchanged from external/welle.io (GPL-2.0-or-later).
# external/welle.io is a git submodule (clone with --recursive).
# engine/iq/iqsource.hpp is OpenDial's sample-source interface (iq::Source), copied from
# github.com/ferrellsl/OpenDial (app/src/main/cpp).
cmake_minimum_required(VERSION 3.22)
project(OpenDialDAB C CXX)

set(WELLE "${CMAKE_SOURCE_DIR}/external/welle.io" CACHE PATH "welle.io checkout")
set(OPENDIAL_IQ "${CMAKE_SOURCE_DIR}/engine/iq" CACHE PATH "OpenDial sample-source headers (iqsource*.hpp)")

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_C_FLAGS_RELEASE "-O2")
set(CMAKE_CXX_FLAGS_RELEASE "-O2")

option(OPENDIAL_BUNDLED_LIBS "Use welle.io's bundled FAAD2, mpg123 and KISS FFT" OFF)
# Linux release builds: welle.io's mpg123 instead of the system's (Ubuntu ships no libmpg123.a),
# so the packages need no libmpg123 at run time.
option(OPENDIAL_BUNDLED_MPG123 "Use welle.io's bundled mpg123 (POSIX only)" OFF)
# Linux release builds: link FFTW and FAAD2 statically and libstdc++/libgcc too.
option(OPENDIAL_STATIC_LINUX "Link the Linux programs as self-contained as practical" OFF)

find_package(Threads REQUIRED)
set(W ${WELLE}/src)
if(OPENDIAL_BUNDLED_LIBS)
    # FAAD2 and the FFT from welle.io; mpg123 still MSYS2's (welle.io's copy is POSIX-only)
    # (Linux, e.g. the arm64 CLI: welle.io's mpg123 too, so nothing but libc is needed)
    set(WELLE_ROOT ${WELLE})
    if(WIN32)
        set(WELLE_BUNDLED_MPG123 OFF)
    else()
        set(WELLE_BUNDLED_MPG123 ON)
    endif()
    include(${CMAKE_SOURCE_DIR}/cmake/welle_bundled.cmake)
    if(WELLE_BUNDLED_MPG123)
        set(MPG123_LIB welle_mpg123)
        set(MPG123_INCLUDE ${WELLE}/src/libs/mpg123)
    else()
        find_path(MPG123_INCLUDE mpg123.h REQUIRED)
        find_library(MPG123_LIB NAMES libmpg123.a mpg123 REQUIRED)
    endif()
    set(AUDIO_LIBS welle_faad ${MPG123_LIB})
    set(FFT_SOURCES ${W}/libs/kiss_fft/kiss_fft.c)
    set(FFT_DEFS KISSFFT MPG123_STATIC)
    set(FFT_INCLUDE ${W}/libs/kiss_fft ${MPG123_INCLUDE})
else()
    find_path(FAAD_INCLUDE neaacdec.h REQUIRED)
    find_library(FAAD_LIB NAMES libfaad.a faad REQUIRED)
    if(OPENDIAL_BUNDLED_MPG123 AND NOT WIN32)
        set(WELLE_ROOT ${WELLE})
        set(WELLE_BUNDLED_MPG123 ON)
        include(${CMAKE_SOURCE_DIR}/cmake/welle_bundled.cmake)
        set(MPG123_LIB welle_mpg123)
        set(MPG123_INCLUDE ${WELLE}/src/libs/mpg123)
    else()
        find_path(MPG123_INCLUDE mpg123.h REQUIRED)
        find_library(MPG123_LIB NAMES libmpg123.a mpg123 REQUIRED)
    endif()
    find_path(FFTW_INCLUDE fftw3.h REQUIRED)
    find_library(FFTW_LIB NAMES libfftw3f.a fftw3f REQUIRED)
    set(AUDIO_LIBS ${FAAD_LIB} ${MPG123_LIB} ${FFTW_LIB})
    set(FFT_SOURCES)
    set(FFT_DEFS MPG123_STATIC)
    set(FFT_INCLUDE ${FAAD_INCLUDE} ${MPG123_INCLUDE} ${FFTW_INCLUDE})
endif()

# ---- welle.io's DAB backend (OFDM, FIC, MSC, DAB/DAB+ audio, PAD: DLS + MOT) ----
add_library(welle_backend STATIC
    ${W}/backend/ensemble_wait.cpp ${W}/backend/dab-audio.cpp ${W}/backend/decoder_adapter.cpp
    ${W}/backend/dab_decoder.cpp ${W}/backend/mp2_scf_crc.cpp ${W}/backend/dabplus_decoder.cpp
    ${W}/backend/charsets.cpp ${W}/backend/dab-constants.cpp ${W}/backend/mot_manager.cpp
    ${W}/backend/mot-carousel.cpp ${W}/backend/packet-decoder.cpp ${CMAKE_CURRENT_SOURCE_DIR}/engine/welle_dlplus/pad_decoder.cpp
    ${W}/backend/spi-decoder.cpp ${W}/backend/eep-protection.cpp ${W}/backend/fib-processor.cpp
    ${W}/backend/fic-handler.cpp ${W}/backend/msc-handler.cpp ${W}/backend/freq-interleaver.cpp
    ${W}/backend/ofdm-decoder.cpp ${W}/backend/ofdm-processor.cpp ${W}/backend/coarse-frequency.cpp
    ${W}/backend/phasereference.cpp ${W}/backend/phasetable.cpp ${W}/backend/tii-decoder.cpp
    ${W}/backend/protTables.cpp ${W}/backend/radio-receiver.cpp ${W}/backend/tools.cpp
    ${W}/backend/uep-protection.cpp ${W}/backend/viterbi.cpp
    ${W}/various/channels.cpp ${W}/various/fft.cpp ${W}/various/profiling.cpp
    ${W}/libs/fec/decode_rs_char.c ${W}/libs/fec/encode_rs_char.c ${W}/libs/fec/init_rs_char.c
    ${FFT_SOURCES})
set_target_properties(welle_backend PROPERTIES CXX_STANDARD 17)
target_compile_definitions(welle_backend PUBLIC DABLIN_AAC_FAAD2 _USE_MATH_DEFINES NOMINMAX ${FFT_DEFS})
target_include_directories(welle_backend PUBLIC
    ${W} ${W}/backend ${W}/various ${W}/input ${W}/libs/fec ${FFT_INCLUDE})
target_link_libraries(welle_backend PUBLIC ${AUDIO_LIBS} Threads::Threads)
if(WIN32)
    target_link_libraries(welle_backend PUBLIC shlwapi)   # static mpg123 uses PathCombineW & co.
endif()

# ---- the engine: OpenDial's sample sources -> welle.io ----
add_library(dabengine STATIC engine/dab_engine.cpp)
set_target_properties(dabengine PROPERTIES CXX_STANDARD 17)
target_include_directories(dabengine PUBLIC ${CMAKE_SOURCE_DIR}/engine ${OPENDIAL_IQ})
target_link_libraries(dabengine PUBLIC welle_backend)

# ---- cover art online (optional, off by default): the lookup, the cache, the DAB song + slide rules ----
# The HTTP part differs: WinHTTP on Windows, libcurl on Linux (the GUI only: the CLI has no lookups).
add_library(dabcover STATIC engine/cover/coverart.cpp engine/cover/dabsong.cpp)
set_target_properties(dabcover PROPERTIES CXX_STANDARD 17)
target_include_directories(dabcover PUBLIC ${CMAKE_SOURCE_DIR}/engine/cover)
if(WIN32)
    target_sources(dabcover PRIVATE engine/cover/http_win.cpp)
    target_compile_definitions(dabcover PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_link_libraries(dabcover PUBLIC winhttp)
    set(DABCOVER_OK ON)
elseif(UNIX AND NOT APPLE AND NOT ANDROID)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(CURL IMPORTED_TARGET libcurl)
    endif()
    if(CURL_FOUND)
        target_sources(dabcover PRIVATE engine/cover/http_curl.cpp)
        target_link_libraries(dabcover PUBLIC PkgConfig::CURL)
        set(DABCOVER_OK ON)
    endif()
endif()
if(DABCOVER_OK)
    add_executable(coverart_tests EXCLUDE_FROM_ALL engine/cover/tests/coverart_tests.cpp)
    set_target_properties(coverart_tests PROPERTIES CXX_STANDARD 17)
    target_link_libraries(coverart_tests dabcover)
    if(WIN32)
        target_link_options(coverart_tests PRIVATE -static -municode)
    endif()
endif()

# ---- milestone 1: console decoder for IQ recordings ----
add_executable(opendial-dab-cli tools/dabcli/main.cpp)
set_target_properties(opendial-dab-cli PROPERTIES CXX_STANDARD 17)
target_link_libraries(opendial-dab-cli dabengine)
if(WIN32)
    target_link_options(opendial-dab-cli PRIVATE -static)   # one self-contained exe
elseif(OPENDIAL_STATIC_LINUX)
    # only glibc stays shared (a static one can't look up host names reliably): runs on glibc 2.35+
    target_link_options(opendial-dab-cli PRIVATE -static-libstdc++ -static-libgcc)
endif()

# ---- OpenDial-DAB for Windows: the window (OpenDial for Windows' look), USB RTL-SDR, WASAPI ----
if(WIN32)
    set(EXT ${CMAKE_SOURCE_DIR}/android/app/src/main/cpp/external)
    set(WIN ${CMAKE_SOURCE_DIR}/windows)
    if(CMAKE_SIZEOF_VOID_P EQUAL 4)
        add_compile_options(-msse2 -mfpmath=sse -mstackrealign)   # 32-bit: SSE, aligned stacks
    endif()
    add_library(usb-1.0 STATIC
        ${EXT}/libusb/libusb/core.c ${EXT}/libusb/libusb/descriptor.c ${EXT}/libusb/libusb/hotplug.c
        ${EXT}/libusb/libusb/io.c ${EXT}/libusb/libusb/strerror.c ${EXT}/libusb/libusb/sync.c
        ${EXT}/libusb/libusb/os/events_windows.c ${EXT}/libusb/libusb/os/threads_windows.c
        ${EXT}/libusb/libusb/os/windows_common.c ${EXT}/libusb/libusb/os/windows_usbdk.c
        ${EXT}/libusb/libusb/os/windows_winusb.c)
    target_include_directories(usb-1.0 PRIVATE ${WIN}/compat/libusb ${EXT}/libusb/libusb/os)
    target_include_directories(usb-1.0 PUBLIC ${EXT}/libusb/libusb)
    add_library(rtlsdr STATIC
        ${EXT}/rtl-sdr-blog/src/librtlsdr.c ${EXT}/rtl-sdr-blog/src/tuner_e4k.c
        ${EXT}/rtl-sdr-blog/src/tuner_fc0012.c ${EXT}/rtl-sdr-blog/src/tuner_fc0013.c
        ${EXT}/rtl-sdr-blog/src/tuner_fc2580.c ${EXT}/rtl-sdr-blog/src/tuner_r82xx.c)
    target_include_directories(rtlsdr PUBLIC ${EXT}/rtl-sdr-blog/include)
    target_compile_definitions(rtlsdr PUBLIC rtlsdr_STATIC)
    target_link_libraries(rtlsdr PUBLIC usb-1.0)

    add_executable(OpenDial-DAB WIN32
        ${WIN}/src/main.cpp ${WIN}/src/radio.cpp ${WIN}/src/audio.cpp ${WIN}/src/store.cpp
        ${WIN}/src/util.cpp ${WIN}/src/imaging.cpp ${WIN}/compat/winlog.cpp ${WIN}/res/app.rc)
    set_target_properties(OpenDial-DAB PROPERTIES CXX_STANDARD 17)
    target_compile_definitions(OpenDial-DAB PRIVATE _WIN32_WINNT=0x0A00 UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_include_directories(OpenDial-DAB PRIVATE ${WIN}/compat ${WIN}/src)
    target_link_libraries(OpenDial-DAB dabengine dabcover rtlsdr ole32 oleaut32 avrt windowscodecs shlwapi uuid d2d1 dwrite comctl32)
    target_link_options(OpenDial-DAB PRIVATE -static -municode -mwindows)
    set(DATA_OUT ${CMAKE_BINARY_DIR}/data)
    add_custom_command(TARGET OpenDial-DAB POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory ${DATA_OUT}/fonts
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_SOURCE_DIR}/android/app/src/main/res/font/dseg7_classic_bold.ttf ${DATA_OUT}/fonts/DSEG7Classic-Bold.ttf
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/android/app/src/main/assets/licenses ${DATA_OUT}/licenses)
endif()

# ---- OpenDial-DAB for Linux: the same window in GTK 3 + Cairo/Pango, USB RTL-SDR, rtl_tcp, PulseAudio ----
#   needs libgtk-3-dev libpulse-dev libusb-1.0-0-dev libcurl4-openssl-dev (Ubuntu 22.04 or later)
option(OPENDIAL_LINUX_GUI "Build the Linux desktop app (GTK 3)" ON)
if(UNIX AND NOT APPLE AND NOT ANDROID AND OPENDIAL_LINUX_GUI)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(GTK3 REQUIRED IMPORTED_TARGET gtk+-3.0)
    pkg_check_modules(PULSE REQUIRED IMPORTED_TARGET libpulse-simple)
    pkg_check_modules(LIBUSB REQUIRED IMPORTED_TARGET libusb-1.0)
    pkg_check_modules(FONTCONFIG REQUIRED IMPORTED_TARGET fontconfig)
    if(NOT DABCOVER_OK)
        message(FATAL_ERROR "the Linux app needs libcurl (libcurl4-openssl-dev) for cover art online")
    endif()
    set(EXT ${CMAKE_SOURCE_DIR}/android/app/src/main/cpp/external)
    set(LNX ${CMAKE_SOURCE_DIR}/linux)
    # the same RTL-SDR Blog driver as the Windows and Android apps (V4 support), on the system's libusb;
    # it detaches the DVB-T kernel driver itself, so no blacklist is needed
    add_library(rtlsdr_linux STATIC
        ${EXT}/rtl-sdr-blog/src/librtlsdr.c ${EXT}/rtl-sdr-blog/src/tuner_e4k.c
        ${EXT}/rtl-sdr-blog/src/tuner_fc0012.c ${EXT}/rtl-sdr-blog/src/tuner_fc0013.c
        ${EXT}/rtl-sdr-blog/src/tuner_fc2580.c ${EXT}/rtl-sdr-blog/src/tuner_r82xx.c)
    target_include_directories(rtlsdr_linux PUBLIC ${EXT}/rtl-sdr-blog/include)
    target_compile_definitions(rtlsdr_linux PUBLIC rtlsdr_STATIC PRIVATE DETACH_KERNEL_DRIVER=1)
    target_link_libraries(rtlsdr_linux PUBLIC PkgConfig::LIBUSB)

    add_executable(opendial-dab
        ${LNX}/src/main.cpp ${LNX}/src/radio.cpp ${LNX}/src/audio.cpp ${LNX}/src/store.cpp
        ${LNX}/src/util.cpp ${CMAKE_SOURCE_DIR}/windows/compat/winlog.cpp)
    set_target_properties(opendial-dab PROPERTIES CXX_STANDARD 17)
    # windows/compat: the android/log.h stand-in (the engine's log goes to a file), shared with Windows
    target_include_directories(opendial-dab PRIVATE ${CMAKE_SOURCE_DIR}/windows/compat ${LNX}/src)
    target_compile_definitions(opendial-dab PRIVATE OPENDIAL_DATADIR="${CMAKE_INSTALL_PREFIX}/share/opendial-dab")
    target_link_libraries(opendial-dab dabengine dabcover rtlsdr_linux PkgConfig::GTK3 PkgConfig::PULSE PkgConfig::FONTCONFIG)
    if(OPENDIAL_STATIC_LINUX)
        target_link_options(opendial-dab PRIVATE -static-libstdc++ -static-libgcc)
    endif()
    set(DATA_OUT ${CMAKE_BINARY_DIR}/data)
    add_custom_command(TARGET opendial-dab POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory ${DATA_OUT}/fonts
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_SOURCE_DIR}/android/app/src/main/res/font/dseg7_classic_bold.ttf ${DATA_OUT}/fonts/DSEG7Classic-Bold.ttf
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/android/app/src/main/assets/licenses ${DATA_OUT}/licenses)
endif()
