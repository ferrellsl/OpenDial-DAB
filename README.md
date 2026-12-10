# OpenDial-DAB

DAB/DAB+ radio for RTL-SDR, the DAB sibling of [OpenDial](https://github.com/ferrellsl/OpenDial)
(HD Radio). It is built on [welle.io](https://github.com/AlbrechtL/welle.io)'s DAB backend,
fed by OpenDial's sample sources (USB RTL-SDR, rtl_tcp, SpyServer).

> **Early days (0.1).** Two things to try:
> - an **Android app** that receives DAB/DAB+ live from an **RTL-SDR on USB** (or plays an IQ
>   recording): Band III channel list and scan, service list, DAB+ and DAB audio, DLS text,
>   MOT slideshow;
> - a **command-line decoder** (Windows, Linux) that plays a service from an IQ recording
>   to a WAV file, with DLS text and slideshow images.
>
> rtl_tcp / SpyServer input and a Windows app come next. See [docs/PLAN.md](docs/PLAN.md).
> Downloads: [Releases](https://github.com/ferrellsl/OpenDial-DAB/releases).
>
> It was developed in the US, where there is no DAB on the air, against a test ensemble made
> with the ODR tools. **Reports from real broadcasts are very welcome**: open an issue with
> the channel, what played and what did not.

## Android app

Install `OpenDial-DAB-0.1.apk` from the Releases page (Android 8 or newer, ARM phones and
tablets). Then:

1. Plug the RTL-SDR in with a USB OTG adapter, tap **USB RTL-SDR** and allow access.
2. Pick your channel from the list and tap **Tune**, or tap **Scan** to search all of Band III
   (5A-13F, about a minute); found ensembles are marked in the channel list.
3. Tap a service to play it. Its DLS text and slideshow show at the bottom.

The gain starts at about 30 dB; move the slider if the status line says "no sync", or tick
**Auto gain**. **Open recording** plays an IQ file instead (2.048 MS/s, u8 like `rtl_sdr` makes).

Known limits of 0.1: audio stops when you leave the app (no background playback yet), no
presets, no rtl_tcp yet. The USB dongle code is OpenDial's (proven with HD Radio), but this app
has only been tested with recordings, since there is no DAB in the US. Please report how it does.

## Command-line decoder: try it with your own DAB station

1. Record about 30 seconds of a DAB channel with an RTL-SDR at 2.048 MS/s (the `rtl_sdr` tool
   comes with the RTL-SDR drivers). Example for channel 12B (225.648 MHz):

   ```
   rtl_sdr -f 225648000 -s 2048000 -g 30 -n 61440000 12B.iq
   ```

   `-n 61440000` = 30 s. Set `-f` to your channel's frequency (5A 174.928 MHz ... 13F
   239.200 MHz). Adjust the gain `-g` if the result does not sync.

2. Decode it:

   ```
   opendial-dab-cli 12B.iq                          # list the services, play the first one
   opendial-dab-cli 12B.iq --service "Radio" --wav radio.wav --slides slides
   opendial-dab-cli 12B.iq --service 0xC221         # by service ID
   ```

   Options: `--format u8|s8` (u8 is the RTL-SDR format; s8 for HackRF recordings),
   `--realtime` (play at the real speed instead of as fast as possible), `--loop`,
   `--timeout SECONDS`.

## Build

Clone with the welle.io submodule:

```
git clone --recursive https://github.com/ferrellsl/OpenDial-DAB.git
```

**Windows:** MSYS2 with `mingw-w64-x86_64-gcc cmake ninja fftw faad2 mpg123`, then in a shell
with `C:\msys64\mingw64\bin` on the PATH:

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++
ninja -C build
```

This gives one self-contained `build\opendial-dab-cli.exe`.

**Linux:** the same, with `cmake ninja-build libfftw3-dev libfaad-dev libmpg123-dev`
(tested on Ubuntu 24.04).

**Android:** Android Studio, or `android\gradlew assembleRelease` with the Android SDK and
NDK 30 (see `android/app/build.gradle.kts`; without a `keystore.properties` the APK is unsigned).
On Android, welle.io is built with its bundled KISS FFT, FAAD2 and mpg123; libusb and
librtlsdr (RTL-SDR Blog fork with `rtlsdr_open_fd`) come from OpenDial, in
`android/app/src/main/cpp/external`.

## Make a test ensemble (no DAB where you live?)

`tools/testsignal/make_ensemble.sh` builds a two-service ensemble (DAB+ with DLS and slideshow,
plus DAB MP2) and modulates it into an RTL-SDR-format recording, using ODR-AudioEnc,
ODR-PadEnc, ODR-DabMux and ODR-DabMod (see the script for setup; runs on Linux or WSL).

## License

GPL-3.0 (see COPYING). Uses welle.io (GPL-2.0-or-later), FAAD2 (GPL-2.0-or-later),
FFTW (GPL-2.0-or-later), mpg123 (LGPL-2.1), Phil Karn's FEC library (LGPL-2.1),
KISS FFT (BSD-3), librtlsdr (GPL-2.0-or-later) and libusb (LGPL-2.1).
Thanks to the welle.io authors and to Opendigitalradio for the ODR tools.
