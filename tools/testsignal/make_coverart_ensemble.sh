#!/bin/bash
# Makes a DAB test recording for the online cover-art feature (WSL, Ubuntu 24.04, same tools as
# make_ensemble.sh). One DAB+ service, "OpenDial Songs" (0xA011), plays four "songs" of SEG
# seconds each, encoded separately and joined:
#   1  "Green Day - Longview"        DL Plus artist/title, only the station logo as a slide
#   2  "Lola Young - Messy"          DL Plus, the same logo           -> online lookup
#   3  "Tame Impala - The Less ..."  DL Plus, logo + a slide only this song sends (song art)
#   4  "Thanks for listening"        DL Plus item not running (talk)  -> no song
# A second service, "OpenDial Text" (0xA012), sends no DL Plus: its DLS alternates between
# "Now playing: Dua Lipa - Levitating" and a promo line, for the plain-text rules.
# Output: covertest.u8.iq (unsigned 8-bit I/Q, 2.048 MS/s).
# Usage: make_coverart_ensemble.sh <outdir> [seconds-per-song]
set -euo pipefail
OUT=${1:?usage: make_coverart_ensemble.sh <outdir> [seconds-per-song]}
SEG=${2:-25}
ODR_AUDIOENC=${ODR_AUDIOENC:-$HOME/dev/ODR-AudioEnc/odr-audioenc}
mkdir -p "$OUT"
cd "$OUT"

ffmpeg -loglevel error -y -f lavfi -i mandelbrot=size=320x240:rate=1 -frames:v 1 -q:v 12 logo.jpg
ffmpeg -loglevel error -y -f lavfi -i smptebars=size=320x240:rate=1 -frames:v 1 -q:v 12 art.jpg
sox -n -r 48000 -c 2 -b 16 seg.wav synth $((SEG + 4)) sine 440 sine 660 remix 1 2 vol 0.4

# dls <file> <text> <running> <toggle> [tag ...]   (tag = "type start length-1")
dls() {
    local f=$1 text=$2 running=$3 toggle=$4; shift 4
    {
        echo "##### parameters { #####"
        echo "DL_PLUS=1"
        echo "DL_PLUS_ITEM_RUNNING=$running"
        echo "DL_PLUS_ITEM_TOGGLE=$toggle"
        for t in "$@"; do echo "DL_PLUS_TAG=$t"; done
        echo "##### parameters } #####"
        echo "$text"
    } > "$f"
}

# The song service is encoded in one run, fed in real time, while a timeline swaps the DLS file
# and the slides: ODR-PadEnc then flips the DL toggle bit at each new label, as a station does
# (separately encoded and joined pieces would all start with the same toggle bit, and a receiver
# rightly ignores a "new" label that keeps it).
mkdir -p slides
cp logo.jpg slides/02-logo.jpg
dls d1.txt "Green Day - Longview" 1 0 "4 0 8" "1 12 7"
dls d2.txt "Lola Young - Messy" 1 1 "4 0 9" "1 13 4"
dls d3.txt "Tame Impala - The Less I Know the Better" 1 0 "4 0 10" "1 14 25"
dls d4.txt "Thanks for listening to OpenDial Songs" 0 1
cp d1.txt dls.txt
sox -n -r 48000 -c 2 -b 16 -t raw songs.raw synth $((4 * SEG + 4)) sine 440 sine 660 remix 1 2 vol 0.4
odr-padenc -o pad-songs -t dls.txt -d slides -s 4 > padenc-songs.log 2>&1 &
PADPID=$!
sleep 2
(
    sleep "$SEG"; cp d2.txt dls.txt
    sleep "$SEG"; cp d3.txt dls.txt; cp art.jpg slides/.art; mv slides/.art slides/01-art.jpg
    sleep "$SEG"; cp d4.txt dls.txt; rm -f slides/01-art.jpg
) &
TIMELINE=$!
python3 -c '
import sys, time
src = open(sys.argv[1], "rb"); out = sys.stdout.buffer; t0 = time.time(); n = 0
while True:
    b = src.read(19200)                  # 0.1 s of 48 kHz stereo s16
    if not b: break
    out.write(b); out.flush(); n += len(b)
    d = t0 + n / 192000.0 - time.time()
    if d > 0: time.sleep(d)
' songs.raw | "$ODR_AUDIOENC" -i - -f raw -r 48000 -c 2 -b 64 -o songs.dabp -p 120 -P pad-songs > audioenc-songs.log 2>&1
wait $TIMELINE 2>/dev/null || true
kill $PADPID 2>/dev/null || true

printf '%s\n' "Now playing: Dua Lipa - Levitating" > t1.txt
printf '%s\n' "Win tickets! Call 555-0123 or visit www.example.com" > t2.txt
sox -n -r 48000 -c 2 -b 16 seg.wav synth $((4 * SEG + 4)) sine 330 vol 0.4
odr-padenc -o pad-text -t t1.txt -t t2.txt -l 8 -d s-logo -s 5 > padenc-text.log 2>&1 &
PADPID=$!
sleep 2
"$ODR_AUDIOENC" -i seg.wav -b 64 -o text.dabp -p 58 -P pad-text > audioenc-text.log 2>&1
kill $PADPID 2>/dev/null || true

FRAMES=$((4 * SEG * 1000 / 24))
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
    id 0x4ffe
    ecc 0xa0
    local-time-offset auto
    label "OpenDial Covers"
    shortlabel "OD Cover"
}
services {
    srv-songs {
        id 0xa011
        label "OpenDial Songs"
        shortlabel "Songs"
        pty 0
    }
    srv-text {
        id 0xa012
        label "OpenDial Text"
        shortlabel "Text"
        pty 0
    }
}
subchannels {
    sub-songs {
        type dabplus
        inputfile "songs.dabp"
        bitrate 64
        id 1
        protection 3
    }
    sub-text {
        type dabplus
        inputfile "text.dabp"
        bitrate 64
        id 2
        protection 3
    }
}
components {
    comp-songs {
        service srv-songs
        subchannel sub-songs
        user-applications {
            userapp "slideshow"
        }
    }
    comp-text {
        service srv-text
        subchannel sub-text
        user-applications {
            userapp "slideshow"
        }
    }
}
outputs {
    file "file://covertest.eti?type=framed"
}
EOF
odr-dabmux mux.ini > dabmux.log 2>&1
odr-dabmod covertest.eti -f covertest.u8.iq -F u8 -m 1 -g var -r 2048000 > dabmod.log 2>&1
ls -la covertest.* songs.dabp text.dabp
