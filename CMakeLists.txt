# OpenDial-DAB: DAB/DAB+ for OpenDial, built on welle.io's DAB backend.
#
# Windows: MSYS2 MinGW-w64 (C:\msys64\mingw64) + CMake + Ninja, like OpenDial's windows/ build.
#   needs mingw-w64-x86_64-{gcc,cmake,ninja,fftw,faad2,mpg123}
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

find_package(Threads REQUIRED)
find_path(FAAD_INCLUDE neaacdec.h REQUIRED)
find_library(FAAD_LIB NAMES libfaad.a faad REQUIRED)
find_path(MPG123_INCLUDE mpg123.h REQUIRED)
find_library(MPG123_LIB NAMES libmpg123.a mpg123 REQUIRED)
find_path(FFTW_INCLUDE fftw3.h REQUIRED)
find_library(FFTW_LIB NAMES libfftw3f.a fftw3f REQUIRED)

# ---- welle.io's DAB backend (OFDM, FIC, MSC, DAB/DAB+ audio, PAD: DLS + MOT) ----
set(W ${WELLE}/src)
add_library(welle_backend STATIC
    ${W}/backend/ensemble_wait.cpp ${W}/backend/dab-audio.cpp ${W}/backend/decoder_adapter.cpp
    ${W}/backend/dab_decoder.cpp ${W}/backend/mp2_scf_crc.cpp ${W}/backend/dabplus_decoder.cpp
    ${W}/backend/charsets.cpp ${W}/backend/dab-constants.cpp ${W}/backend/mot_manager.cpp
    ${W}/backend/mot-carousel.cpp ${W}/backend/packet-decoder.cpp ${W}/backend/pad_decoder.cpp
    ${W}/backend/spi-decoder.cpp ${W}/backend/eep-protection.cpp ${W}/backend/fib-processor.cpp
    ${W}/backend/fic-handler.cpp ${W}/backend/msc-handler.cpp ${W}/backend/freq-interleaver.cpp
    ${W}/backend/ofdm-decoder.cpp ${W}/backend/ofdm-processor.cpp ${W}/backend/coarse-frequency.cpp
    ${W}/backend/phasereference.cpp ${W}/backend/phasetable.cpp ${W}/backend/tii-decoder.cpp
    ${W}/backend/protTables.cpp ${W}/backend/radio-receiver.cpp ${W}/backend/tools.cpp
    ${W}/backend/uep-protection.cpp ${W}/backend/viterbi.cpp
    ${W}/various/channels.cpp ${W}/various/fft.cpp ${W}/various/profiling.cpp
    ${W}/libs/fec/decode_rs_char.c ${W}/libs/fec/encode_rs_char.c ${W}/libs/fec/init_rs_char.c)
set_target_properties(welle_backend PROPERTIES CXX_STANDARD 17)
target_compile_definitions(welle_backend PUBLIC DABLIN_AAC_FAAD2 _USE_MATH_DEFINES NOMINMAX MPG123_STATIC)
target_include_directories(welle_backend PUBLIC
    ${W} ${W}/backend ${W}/various ${W}/input ${W}/libs/fec
    ${FAAD_INCLUDE} ${MPG123_INCLUDE} ${FFTW_INCLUDE})
target_link_libraries(welle_backend PUBLIC ${FAAD_LIB} ${MPG123_LIB} ${FFTW_LIB} Threads::Threads)
if(WIN32)
    target_link_libraries(welle_backend PUBLIC shlwapi)   # static mpg123 uses PathCombineW & co.
endif()

# ---- the engine: OpenDial's sample sources -> welle.io ----
add_library(dabengine STATIC engine/dab_engine.cpp)
set_target_properties(dabengine PROPERTIES CXX_STANDARD 17)
target_include_directories(dabengine PUBLIC ${CMAKE_SOURCE_DIR}/engine ${OPENDIAL_IQ})
target_link_libraries(dabengine PUBLIC welle_backend)

# ---- milestone 1: console decoder for IQ recordings ----
add_executable(opendial-dab-cli tools/dabcli/main.cpp)
set_target_properties(opendial-dab-cli PROPERTIES CXX_STANDARD 17)
target_link_libraries(opendial-dab-cli dabengine)
if(WIN32)
    target_link_options(opendial-dab-cli PRIVATE -static)   # one self-contained exe
endif()
