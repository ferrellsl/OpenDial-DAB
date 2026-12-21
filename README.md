# OpenDial-DAB

DAB/DAB+ radio for RTL-SDR, the DAB sibling of [OpenDial](https://github.com/ferrellsl/OpenDial)
(HD Radio). It is built on [welle.io](https://github.com/AlbrechtL/welle.io)'s DAB backend,
fed by OpenDial's sample sources (USB RTL-SDR, rtl_tcp, SpyServer).

![OpenDial-DAB for Windows playing KLASSIK RADIO, with its slideshow image, from a real German DAB+ recording](docs/screenshots/windows.png)

> **Early days (0.5.2).** Four things to try (and, new in 0.5, optional cover art online, off by
> default: see below):
> - a **Windows app** (64- and 32-bit) with OpenDial's look, for an RTL-SDR on USB or an IQ
>   recording;
> - a **Linux app** (x86_64, `.deb` or `.tar.gz`) with the same look, for an RTL-SDR on USB, an
>   **rtl_tcp** server or an IQ recording;
> - an **Android app** with the same look that receives DAB/DAB+ live from an **RTL-SDR on
>   USB** (or plays an IQ recording): Band III scan, services, favorites, DAB+ and DAB audio,
>   DLS text, MOT slideshow and signal details;
> - a **command-line decoder** (Windows 64- and 32-bit, Linux x86_64 and arm64 for the
>   Raspberry Pi) that plays a service from an IQ recording to a WAV file, with DLS text and
>   slideshow images. The Linux CLI also receives live from an **rtl_tcp** server
>   (`--rtltcp host:port --scan` / `--channel`; see below).
>
> rtl_tcp in the Windows/Android apps and SpyServer input come next. See
> [docs/PLAN.md](docs/PLAN.md).
> Downloads: [Releases](https://github.com/ferrellsl/OpenDial-DAB/releases).
>
> It was developed in the US, where there is no DAB on the air, against a test ensemble made
> with the ODR tools. **Reports from real broadcasts are very welcome**: open an issue with
> the channel, what played and what did not.

## Windows app

From the Releases page download `OpenDial-DAB-Windows-0.5.2.zip` (64-bit) or
`OpenDial-DAB-Windows-0.5.2-x86.zip` (32-bit), unzip it anywhere and run `OpenDial-DAB.exe`
(Windows 10 or 11; keep the `data` folder next to it). The window works like the Android app:

- **❮ ❯** (or the arrow keys, or the mouse wheel on the display) step through the channels the
  scan found; click the display to pick any Band III channel.
- The button under the display names the service playing: click it for all the services in
  the ensemble. **☆** (or F) makes the service a favorite tile; right-click a tile to move or
  delete it.
- The slideshow, programme type and DLS text show under it; **Signal details** on the right
  (D) shows the ensemble, codec, bitrate, protection and error counts, or the log.
- **⚙** has Scan Band III (S), the USB RTL-SDR, Open an IQ recording (O, or drop a file on the
  window), Gain and Receiver (which dongle). ⏸ / Space pauses, F11 is full screen.

The RTL-SDR needs the WinUSB driver, as for OpenDial. Install it once with
[Zadig](https://zadig.akeo.ie): Options > List All Devices, pick "Bulk-In, Interface
(Interface 0)" or "RTL2838UHIDIR", choose WinUSB, and click Replace Driver. Settings and
favorites are kept in `%APPDATA%\OpenDial-DAB`, slides and the log in `%LOCALAPPDATA%\OpenDial-DAB`.

As on Android, the USB path is OpenDial's proven dongle code, but with no DAB in the US the app
has only been tested with recordings. Please report how it does on the air.

## Linux app

![OpenDial-DAB for Linux playing a DAB+ service](docs/screenshots/linux.png)

The same window as on Windows (GTK 3), for 64-bit x86 Linux with glibc 2.35 or later: Ubuntu
22.04+, Debian 12+, Linux Mint 21+, Fedora 36+. From the Releases page (Linux is at 0.5.2, the Windows and Android apps at 0.5.2):

- **`opendial-dab_0.5.2_amd64.deb`** (Ubuntu, Debian, Mint): `sudo apt install ./opendial-dab_0.5.2_amd64.deb`.
  It adds OpenDial-DAB to the menu (Sound & Video), `opendial-dab-cli` to the PATH and a udev
  rule so you can open the RTL-SDR without root. Replug the dongle after installing.
- **`OpenDial-DAB-0.5.2-linux-x86_64.tar.gz`** (any distribution): unpack it and run
  `./install.sh` (for you, no root: `~/.local/opt/opendial-dab` and a menu entry), then once
  `sudo ./install.sh --udev` for the USB dongle. `sudo ./install.sh --system` installs for
  everyone, `--uninstall` removes it. Or just run `./opendial-dab` from the folder.

It works like the Windows app (same buttons and keys), and its **⚙** also has **Connect to an
rtl_tcp server** (T): the dongle on another computer or a Raspberry Pi running
`rtl_tcp -a 0.0.0.0 -s 2048000`. It reconnects to that server the next time it starts.
From the command line: `opendial-dab [recording.iq] [--rtltcp HOST[:PORT]] [--channel 12B]`.
The audio goes to PulseAudio (or PipeWire). Settings and favorites are kept in
`~/.config/opendial-dab`, slides and the log in `~/.local/share/opendial-dab`. The DVB-T TV
driver is detached from the dongle automatically, so no blacklist is needed. As with the other
apps, it has been tested only with recordings and an rtl_tcp replay of them: please report how it
does on the air.

## Android app

From the Releases page install `OpenDial-DAB-0.5.2.apk` (64-bit ARM phones and tablets) or
`OpenDial-DAB-0.5.2-32bit.apk` (32-bit ARM, e.g. many car head units). Android 8 or newer. Then:

1. Plug the RTL-SDR in with a USB OTG adapter and allow access. The first time, the app scans
   all of Band III (5A-13F, about a minute).
2. **❮ ❯** step through the channels the scan found; tap the display to pick any channel.
3. The button under the display names the service playing: tap it for all the services
   in the ensemble. Tap **☆** to make the service a favorite (a tile at the top).
4. The slideshow, the programme type and the DLS text show under it. Tap the signal line
   (● DAB+ SNR ...) for the details: ensemble, bitrate, codec, protection, errors.

**⚙** has Scan Band III, the USB RTL-SDR, Open an IQ recording (2.048 MS/s, u8 like `rtl_sdr`
makes; `12B` in the file name tells the app the channel) and Gain (starts at about 30 dB; or
Auto).

Known limits of 0.5.2: audio stops when you leave the app (no background playback yet), no
rtl_tcp yet. The USB dongle code is OpenDial's (proven with HD Radio), but this app has only
been tested with recordings, since there is no DAB in the US. Please report how it does.

## Cover art online (optional, off by default)

For **stations that don't send song art in their slideshow** (no slides, or only their logo or
ads), the Windows, Linux and Android apps can look up the song's cover online. It is **off by
default**: turn it on in **⚙ → Cover art → Look up missing cover art online** (Android: **⚙ →
Cover art…**).

- **Which song:** the DL Plus artist/title tags when the station sends them; otherwise the DLS
  text, when it reads like "Artist - Title" or "Title by Artist" (lines with a web address, a
  phone number or an e-mail address are skipped).
- **The station's own art wins:** a slide counts as the song's picture when it first arrived
  during the current song and was never seen with another song or between songs. The station's
  repeating logo and ads don't count, so for those the cover is looked up.
- **Privacy:** only the artist and title go to the iTunes Search API, then MusicBrainz and the
  Cover Art Archive. Nothing about you, your location or the station is sent, and nothing is
  sent while the setting is off.
- **Cache:** covers are kept on the device (default limit 50 MB, the least recently shown go
  first; each is kept 30 days, then looked up again). The same menu has *Clear cover art cache
  now*. A wrong cover or an ad slide: right-click it (Android: long-press) → **Block this
  picture**; *Clear blocked pictures* brings them back.

## Command-line decoder: try it with your own DAB station

Downloads: `OpenDial-DAB-CLI-0.5.2-linux-x86_64.tar.gz` and `OpenDial-DAB-CLI-0.5.2-linux-arm64.tar.gz`
(Raspberry Pi 3/4/5 with a 64-bit OS, Raspberry Pi OS 12 "bookworm" or later) need nothing but
glibc 2.35+; the Linux app's packages include it too. On Windows, `opendial-dab-cli.exe` comes in
the Windows app's zip.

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

### Live from an rtl_tcp server (no USB dongle needed on this machine)

If the RTL-SDR is plugged into another computer (or a Raspberry Pi) running
[`rtl_tcp`](https://github.com/keenerd/rtl-sdr), the Linux CLI can receive from it over the
network instead of from a recording. On the server machine, start e.g.:

```
rtl_tcp -a 0.0.0.0 -p 1234          # dongle on the server; -a -p as needed
```

Then here:

```
opendial-dab-cli --rtltcp 192.168.1.50:1234 --scan --play
opendial-dab-cli --rtltcp 192.168.1.50:1234 --channel 5C --service "BBC" --wav radio.wav
opendial-dab-cli --rtltcp 192.168.1.50:1234 --scan-only        # just list what is on the air
```

`--scan` dwells on every Band III channel (5A-13F) and plays the first ensemble found;
`--channel` tunes one channel directly. `--play` sends the decoded audio to
`aplay` (Linux, ALSA); without it, `--wav` records it while DLS text and slides appear on the
terminal. `--gain-db 30` / `--gain 300` (tenths of a dB) / `--agc` set the tuner's gain;
by default the middle of the tuner's known steps is used. `--timeout 0` runs until Ctrl-C;
the default is 120 s. The many sync messages on stderr are welle.io's own.

No dongle at hand for a first try? `tools/testsignal/rtltcp_replay.py` is an rtl_tcp server
that plays an IQ recording: `python3 tools/testsignal/rtltcp_replay.py 12B.iq 1234 --live`,
then point the CLI at it as above.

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

This gives the Windows app `build\OpenDial-DAB.exe` (with its `build\data` folder: the DSEG7
font and licenses) and the command-line decoder `build\opendial-dab-cli.exe`, both
self-contained (no DLLs).

32-bit Windows: MSYS2's `mingw-w64-i686-gcc cmake ninja mpg123` and `C:\msys64\mingw32\bin` on
the PATH, and add `-DOPENDIAL_BUNDLED_LIBS=ON` (MSYS2 no longer has 32-bit FAAD2 or FFTW, so
welle.io's bundled FAAD2 and KISS FFT are used).

**Linux:** the same, with `cmake ninja-build g++ libfftw3-dev libfaad-dev libmpg123-dev` for the
command-line decoder, plus `libgtk-3-dev libpulse-dev libusb-1.0-0-dev libcurl4-openssl-dev` for the app
(`build/opendial-dab`, with its `build/data` folder; `-DOPENDIAL_LINUX_GUI=OFF` builds the CLI
alone). Ubuntu 22.04 or later. `linux/packaging/package.sh` builds the release packages
(`.deb`, `.tar.gz`, and the CLI for x86_64 and arm64) into `dist/<version>`; the comment at its
top lists what to install, and it should run on Ubuntu 22.04 so the programs run there too.

**Android:** Android Studio, or `android\gradlew assembleRelease` with the Android SDK and
NDK 30 (see `android/app/build.gradle.kts`; without a `keystore.properties` the APK is unsigned).
On Android, welle.io is built with its bundled KISS FFT, FAAD2 and mpg123; libusb and
librtlsdr (RTL-SDR Blog fork with `rtlsdr_open_fd`) come from OpenDial, in
`android/app/src/main/cpp/external`.

## Make a test ensemble (no DAB where you live?)

`tools/testsignal/make_ensemble.sh` builds a two-service ensemble (DAB+ with DLS and slideshow,
plus DAB MP2) and modulates it into an RTL-SDR-format recording, using ODR-AudioEnc,
ODR-PadEnc, ODR-DabMux and ODR-DabMod (see the script for setup; runs on Linux or WSL).
`tools/testsignal/make_coverart_ensemble.sh` makes the cover-art test: four "songs" with DL Plus
tags, the station logo repeated, and one slide only the third song sends (`opendial-dab-cli`
prints the DL Plus tags it decodes).

## License

GPL-3.0 (see COPYING). Uses welle.io (GPL-2.0-or-later), FAAD2 (GPL-2.0-or-later),
FFTW (GPL-2.0-or-later), mpg123 (LGPL-2.1), Phil Karn's FEC library (LGPL-2.1),
KISS FFT (BSD-3), librtlsdr (GPL-2.0-or-later), libusb (LGPL-2.1) and, on Linux, GTK 3
(LGPL-2.1). The Android, Windows and Linux apps' look, icons and code come from OpenDial; its
display font is DSEG7 by Keshikan (SIL OFL 1.1).
Thanks to the welle.io authors and to Opendigitalradio for the ODR tools.
