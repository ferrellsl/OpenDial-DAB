# OpenDial-DAB: plan

DAB/DAB+ radio for RTL-SDR (USB, rtl_tcp, SpyServer) on Windows and Android, built from
welle.io's DAB backend and wrapped in an OpenDial-style UI.

Status (2026-12-10): **milestone 1 done, plus the Android app (0.2) in OpenDial's look:** live
USB RTL-SDR or a recording, Band III scan, services, favorites, DLS, slideshow, signal details
(see the README). The CLI also builds for 32-bit Windows (welle.io's bundled FAAD2 + KISS FFT).
Milestone 1: `opendial-dab-cli` decodes a DAB+ (HE-AAC) or DAB
(MP2) service from an IQ recording through the real engine path (OpenDial `iq::Source` →
`dab::IqSourceInput` → welle.io), with the DLS text and MOT slideshow. The recording is a test
ensemble made with the ODR tools, since nothing is on the air in the US.

## 1. Licenses

| Part | License | Fits GPL-3.0? |
|---|---|---|
| welle.io `src/backend`, `src/various` (based on SDR-J / Qt-DAB) | GPL-2.0-or-later (every file checked; `viterbi.h` (SPIRAL) has no header of its own, `viterbi.cpp` is GPL-2.0+) | yes, "or later" |
| welle.io `src/libs/fec` (Phil Karn's RS) | LGPL-2.1 | yes |
| FAAD2 | GPL-2.0-or-later | yes |
| mpg123 | LGPL-2.1 | yes |
| FFTW 3 | GPL-2.0-or-later | yes |
| KISS FFT (if used on Android instead of FFTW) | BSD-3 | yes |
| OpenDial (iq sources, UI code reused) | GPL-3.0 | it is |

So OpenDial-DAB as a whole is **GPL-3.0**, the same as OpenDial. Two things to keep: the welle.io
copyright headers stay in its files, and the About box and licenses folder list welle.io, FAAD2,
mpg123, FFTW and Karn's FEC (OpenDial already ships `assets/licenses`).

Not used: `wavfile.c` (no license header; course code from Notre Dame). The CLI has its own WAV
writer, so that file stays out of the build.

## 2. Where it lives: recommendation

**A new repository, `OpenDial-DAB`** (this one: github.com/ferrellsl/OpenDial-DAB, public).

Why not a branch of OpenDial:
- different engine underneath (welle.io, 2.048 MS/s) with nothing shared beyond the sample
  sources and some UI plumbing; a branch would drift from main for good, and never merge back
- different audience: DAB is Europe, Australia and parts of Asia; OpenDial (HD Radio) is
  North America. Separate store listings and READMEs make sense, a separate Play package ID too
- OpenDial stays the size it is

What is shared, and how:
- `iqsource.hpp`, `iqsource_usb.hpp`, `iqsource_tcp.hpp`, `iqsource_spy.hpp` are already plain
  C++17 headers with no Android or HD code in them. `engine/iq/iqsource.hpp` is copied from
  OpenDial; the USB, rtl_tcp and SpyServer ones join it in milestone 2. If both apps keep
  changing them, they become a small shared repo used by both as a submodule.
- welle.io: a git submodule pinned to a commit (now `3656fd3`, 2026-12-10), sources compiled
  unchanged. Any fix we need goes upstream as a PR, or stays as a patch file.

Fallback if you would rather have one app: OpenDial gets a "DAB" band next to FM/AM, with the same
engine code. It is possible later, since the engine has its own API; but it means one APK
carrying two decoders for audiences that never overlap.

## 3. Architecture

```
 iq::Source (OpenDial)              dab::IqSourceInput            welle.io RadioReceiver
 ┌──────────────────────┐  cu8      ┌────────────────────┐ cf32  ┌────────────────────────────┐
 │ UsbSource  (librtlsdr)│ blocks   │ ring, 16 MB (~4 s) │ pull  │ OFDMProcessor (sync, FFT)  │
 │ TcpSource  (rtl_tcp)  ├─────────►│ push: stream() cb  ├──────►│ FicHandler → FIBProcessor  │
 │ SpyServerSource       │ 2.048 MS │ pull: getSamples() │       │   ensemble, services       │
 │ FileSource (.iq)      │◄─────────┤ tune / gain map    │       │ MscHandler → DabAudio      │
 └──────────────────────┘ tune/gain └────────────────────┘       │   MP2 (mpg123) / AAC (FAAD2)│
                                                                  │   PAD: DLS, MOT slideshow  │
                                                                  └─────────────┬──────────────┘
                                                                                │ callbacks
                                     dab::Engine (engine/dab_engine.*)  ◄────────┘
                                     open / tune / scan / services / play
                                                │ dab::Listener
                     ┌──────────────────────────┼──────────────────────────┐
                Windows UI (Win32, D2D)     Android (JNI → Kotlin)     opendial-dab-cli
```

- **Push to pull.** OpenDial's sources push blocks from their own thread; welle.io pulls from
  its OFDM thread. `IqSourceInput` is the ring in between (like welle.io's own rtl_sdr input).
  Live sources drop a block when the ring is full; files block instead (lossless) and decode as
  fast as the CPU goes (30 s of DAB+ in 1.7 s here).
- **Rate.** Every OpenDial source takes its rate from `setSampleRate()`; DAB asks 2,048,000.
  rtl_tcp and USB do that directly. **SpyServer:** check what the server offers. An Airspy R2/Mini
  decimates from 10/6 MS/s by powers of 2, so 2.048 MS/s is not one of its rates (2.5 or 3 MS/s
  are). This needs a resampler in front of the ring: welle.io has `rational_resampler.cpp` in
  `src/input`, or the source can deliver its nearest rate and the engine converts. RTL-SDR behind
  a SpyServer can run at 2.048 directly. The HF+ cannot reach Band III, so it is out.
- **Gain.** welle.io counts gain as a step index; `IqSourceInput` maps that to the source's
  `gainSteps()` (tenths of a dB). OpenDial's auto-gain and gain watchdog (gainkeeper) can be
  reused later; welle.io's software AGC (`software_agc.cpp`) is the other option.
- **Callbacks run under welle.io's locks.** A Listener must copy and return, and must never call
  back into the receiver from a callback. This deadlocked on the first run (FIBProcessor's
  mutex). The engine caches what it needs (the ensemble ID) instead.

### The app (UI), in OpenDial's style

| OpenDial (HD) | OpenDial-DAB |
|---|---|
| frequency dial, presets | ensemble list per Band III channel (5A..13F) → service list |
| HD1..HD8 chip and strip | services of the tuned ensemble as the chip/strip |
| station seek | **scan**: tune each Band III channel, ~1.5 s dwell for sync, then FIC; keep results |
| album art (nrsc5 LOT) | **MOT slideshow** (JPEG/PNG), station logo from **SPI** (welle.io `startSpiDecoding`) |
| song title / artist (PSD) | **DLS** text, and DL Plus tags (title/artist) when the station sends them |
| signal meter | SNR from welle.io, frame/RS/AAC error counters, later the constellation and TII |
| recorder | same, PCM tap → AAC/MP3/WAV (welle.io's `.msc` dump as an extra) |

Windows code that carries over from `windows/src`: `audio.cpp` (WASAPI; today a fixed 44.1 kHz,
needs 48/32 kHz or a resampler, since DAB+ is 48 kHz or 32 kHz, or 24/16 kHz core with SBR),
`imaging.cpp` (WIC: decodes the JPEG/PNG slides as is), `store.cpp`, `util.cpp`, `recorder.cpp`,
and the D2D drawing of `main.cpp`. Not carried over: `stations`, `mapfeed`, `radio` (HD only).

Android: the JNI layer in the shape of `native-lib.cpp` (engine handle, `nativeOpen*`,
callbacks to Kotlin), the USB permission and device-filter code as is. FFTW and FAAD2 are
already built for Android in OpenDial; FAAD2 there carries nrsc5's HDC patch and has
`ALLOW_SMALL_FRAMELENGTH` on (DAB+ needs the 960-sample frames), so it should decode DAB+ as is.
That still needs checking; welle.io's own Android build uses KISS FFT and its bundled faad2.

## 4. Milestones

1. **Done.** Engine and CLI on Windows; decodes DAB+ and DAB from a recording. Verified:
   ensemble "OpenDial Test" 0x4FFF, 2 services, DAB+ HE-AAC 64 kbps: 440 Hz left / 660 Hz right
   confirmed by FFT, DLS, 1 MOT slide, 0 frame/AAC errors, SNR 21 dB. MP2 128 kbps: 0 errors.
   Real-time pacing: the same, with 2 uncorrectable RS frames while the superframe sync locks.
2. CLI with live sources: `--rtltcp host:port`, `--usb`, `--spyserver host:port` (the OpenDial
   headers as they are), `--channel 5C`, `--scan`. Test: ODR-DabMod output → **rtl_tcp server
   fed from a file** (an IQ playback server in WSL), so the whole network path runs without RF.
   **Progress:** `--rtltcp` on the Linux CLI is in (`engine/iq/iqsource_tcp.hpp` from OpenDial,
   `--channel`/`--scan`/`--scan-only`, `--gain-db`/`--agc`, `--play` via aplay), tested
   against `tools/testsignal/rtltcp_replay.py` playing a real BBC National DAB recording
   (ensemble + services + DLS + audio over TCP, 0 errors) and live against a real rtl_tcp
   server on the air in Germany (Band III scan found DR Deutschland, Antenne DE, NDR, hr and
   MDR ensembles; DAB+ playback with DLS, 0 AAC errors). Still open: `--usb` and
   `--spyserver` in the CLI, rtl_tcp in the Windows/Android apps.
   With RF: a HackRF or PlutoSDR can transmit the ODR ensemble into a dummy
   load / attenuator at low level for a bench test.
3. Windows app: Win32 window in OpenDial's look: scan, ensemble and service list, play, DLS,
   slideshow, SNR. WASAPI at 48 kHz.
4. Android: **0.2 done** (`android/`, OpenDial's screen minus HD-only parts: VFD, service chip,
   favorites, slideshow, signal details). Next: a foreground service for background
   playback with notification controls, rtl_tcp, OpenDial's gain keeper.
5. Extras: SPI logos, DL Plus, recording, TII, constellation view, L-band (1452-1492 MHz,
   within an RTL-SDR's range).

## 5. Test signals

- `tools/testsignal/make_ensemble.sh` (WSL): ODR-AudioEnc (built from source; not in Ubuntu)
  → ODR-PadEnc (DLS + slides) → ODR-DabMux → ODR-DabMod, giving `ens.u8.iq` (RTL-SDR format)
  and `ens.cf32.iq`. Tools: `apt install odr-dabmux odr-dabmod odr-padenc sox ffmpeg`.
  Anything else to cover: more services, UEP/EEP levels, mode II/IV, noise and multipath
  (add with a small numpy script or GNU Radio), FIG 2 labels in UTF-8, SPI.
- Real broadcasts: public recordings from Europe would test real-world conditions (multipath,
  many services, real slideshows). The Signal Identification Wiki's DAB+ page links one. Or record
  one yourself with `rtl_sdr` (see the README).
