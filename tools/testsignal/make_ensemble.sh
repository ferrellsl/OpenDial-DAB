#!/bin/bash
# Makes a DAB test ensemble as an IQ recording, since there is no DAB on the air in the US.
# Runs in WSL (Ubuntu 24.04):
#   sudo apt install odr-dabmux odr-dabmod odr-padenc sox ffmpeg
#   ODR-AudioEnc is not packaged: build it from github.com/Opendigitalradio/ODR-AudioEnc
#   (./bootstrap && ./configure && make) and pass its path in ODR_AUDIOENC.
#
# The ensemble "OpenDial Test" (EId 0x4FFF, ECC 0xA0) carries:
#   0xA001 "OpenDial Tone"  DAB+ 64 kbps HE-AAC, 440 Hz left / 660 Hz right, DLS + MOT slideshow
#   0xA002 "OpenDial MP2"   DAB  128 kbps MP2, 1 kHz both channels
# and is modulated (DAB mode I) at 2.048 MS/s into:
#   ens.u8.iq   unsigned 8-bit I/Q, the format an RTL-SDR (and OpenDial's cu8 sources) delivers
#   ens.cf32.iq complex float, for comparison
# Usage: make_ensemble.sh <outdir> [seconds]
set -euo pipefail
OUT=${1:?usage: make_ensemble.sh <outdir> [seconds]}
SECS=${2:-30}
ODR_AUDIOENC=${ODR_AUDIOENC:-$HOME/dev/ODR-AudioEnc/odr-audioenc}
mkdir -p "$OUT/slides"
cd "$OUT"

# ---- audio ----
sox -n -r 48000 -c 2 -b 16 tone.wav synth $((SECS + 10)) sine 440 sine 660 remix 1 2 vol 0.4
sox -n -r 48000 -c 2 -b 16 mp2.wav synth $((SECS + 10)) sine 1000 vol 0.4

# ---- PAD: DLS text and two slides ----
echo "OpenDial-DAB test ensemble - DAB+ 64 kbps - 440 Hz left, 660 Hz right" > dls.txt
ffmpeg -loglevel error -y -f lavfi -i testsrc=size=320x240:rate=1 -frames:v 1 -q:v 3 slides/01-testsrc.jpg
ffmpeg -loglevel error -y -f lavfi -i smptebars=size=320x240:rate=1 -frames:v 1 -q:v 3 slides/02-bars.jpg

# ---- encode: DAB+ with PAD (ODR-PadEnc talks to the encoder over a socket) ----
odr-padenc -o odpad -t dls.txt -d slides -s 4 > padenc.log 2>&1 &
PADPID=$!
sleep 2
"$ODR_AUDIOENC" -i tone.wav -b 64 -o tone.dabp -p 58 -P odpad > audioenc.log 2>&1
kill $PADPID 2>/dev/null || true
"$ODR_AUDIOENC" -a -i mp2.wav -b 128 -o mp2.mp2 >> audioenc.log 2>&1

# ---- multiplex: 1 ETI frame = 24 ms ----
FRAMES=$((SECS * 1000 / 24))
cat > mux.ini <<EOF
general {
    dabmode 1
    nbframes $FRAMES
    syslog false
    tist false
    managementport 0
}
remotecontrol {
    telnetport 0
}
ensemble {
    id 0x4fff
    ecc 0xa0
    local-time-offset auto
    label "OpenDial Test"
    shortlabel "OD Test"
}
services {
    srv-tone {
        id 0xa001
        label "OpenDial Tone"
        shortlabel "Tone"
        pty 0
    }
    srv-mp2 {
        id 0xa002
        label "OpenDial MP2"
        shortlabel "MP2"
        pty 0
    }
}
subchannels {
    sub-tone {
        type dabplus
        inputfile "tone.dabp"
        bitrate 64
        id 1
        protection 3
    }
    sub-mp2 {
        type audio
        inputfile "mp2.mp2"
        bitrate 128
        id 2
        protection 3
    }
}
components {
    comp-tone {
        service srv-tone
        subchannel sub-tone
        user-applications {
            userapp "slideshow"
        }
    }
    comp-mp2 {
        service srv-mp2
        subchannel sub-mp2
    }
}
outputs {
    file "file://ens.eti?type=framed"
}
EOF
odr-dabmux mux.ini > dabmux.log 2>&1

# ---- modulate: 2.048 MS/s ----
odr-dabmod ens.eti -f ens.cf32.iq -F complexf -m 1 -g var -r 2048000 > dabmod.log 2>&1
odr-dabmod ens.eti -f ens.u8.iq -F u8 -m 1 -g var -r 2048000 >> dabmod.log 2>&1
ls -la ens.* tone.dabp mp2.mp2
