# OpenDial-DAB

DAB/DAB+ radio for RTL-SDR, the DAB sibling of [OpenDial](https://github.com/ferrellsl/OpenDial)
(HD Radio). It is built on [welle.io](https://github.com/AlbrechtL/welle.io)'s DAB backend,
fed by OpenDial's sample sources (USB RTL-SDR, rtl_tcp, SpyServer).

> **Early days.** Today there is a command-line decoder that plays a service from an **IQ
> recording**: ensemble and service list, DAB+ (AAC) and DAB (MP2) audio to a WAV file, DLS
> text and MOT slideshow images. Live RTL-SDR / rtl_tcp / SpyServer input, then a Windows app
> and an Android app, come next. See [docs/PLAN.md](docs/PLAN.md).
>
> It was developed in the US, where there is no DAB on the air, against a test ensemble made
> with the ODR tools. **Reports from real broadcasts are very welcome**: open an issue with
> the channel, what played and what did not.

## Try it with your own DAB station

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

## Make a test ensemble (no DAB where you live?)

`tools/testsignal/make_ensemble.sh` builds a two-service ensemble (DAB+ with DLS and slideshow,
plus DAB MP2) and modulates it into an RTL-SDR-format recording, using ODR-AudioEnc,
ODR-PadEnc, ODR-DabMux and ODR-DabMod (see the script for setup; runs on Linux or WSL).

## License

GPL-3.0 (see COPYING). Uses welle.io (GPL-2.0-or-later), FAAD2 (GPL-2.0-or-later),
FFTW (GPL-2.0-or-later), mpg123 (LGPL-2.1) and Phil Karn's FEC library (LGPL-2.1).
Thanks to the welle.io authors and to Opendigitalradio for the ODR tools.
