OpenDial-DAB @VERSION@ for Linux
=================================

DAB and DAB+ radio for an RTL-SDR dongle, with the same look as OpenDial-DAB for Windows and
Android: Band III scan, the ensemble's services, favorites, DAB+ and DAB audio, DLS text,
the MOT slideshow and signal details.

Sources:
  - an RTL-SDR on this computer's USB port (RTL-SDR Blog V3/V4 and other RTL2832U dongles);
  - an rtl_tcp server: the dongle on another computer or a Raspberry Pi on your network;
  - an IQ recording (2.048 MS/s, u8 as rtl_sdr makes them).

Home page and source code: https://github.com/ferrellsl/OpenDial-DAB


Requirements
------------
64-bit x86 Linux with glibc 2.35 or later: Ubuntu 22.04 or later, Debian 12 or later,
Linux Mint 21 or later, Fedora 36 or later. A desktop with GTK 3 and PulseAudio or PipeWire
(every mainstream desktop has both). The DAB decoder (FFTW, FAAD2, mpg123) is built in.


Install
-------
The .deb (Ubuntu, Debian, Mint, Pop!_OS):

    sudo apt install ./opendial-dab_@VERSION@_amd64.deb

It puts OpenDial-DAB in the menu (Sound & Video), the command-line decoder on the PATH, and a
udev rule that lets you open the RTL-SDR without root. Unplug the dongle and plug it in again
after installing. Remove it with: sudo apt remove opendial-dab

The .tar.gz (any distribution): unpack it and run the installer, which needs no root:

    tar xzf OpenDial-DAB-@VERSION@-linux-x86_64.tar.gz
    cd OpenDial-DAB-@VERSION@-linux-x86_64
    ./install.sh                  # for you: ~/.local/opt/opendial-dab, menu entry, icon
    sudo ./install.sh --udev      # once, for a USB dongle (the udev rule)

or for all users: sudo ./install.sh --system. ./install.sh --uninstall removes it again.
You can also just run ./opendial-dab from the unpacked folder.


Using it
--------
With the dongle plugged in, OpenDial-DAB starts the radio by itself. The first time it scans
Band III (about a minute) and remembers the channels with an ensemble; then:

  - the purple button under the display: the services of the ensemble, click one to play it;
  - the star next to the service name: add it to (or remove it from) the favorites;
    right-click a favorite to move or delete it;
  - the display: every Band III channel, the ones a scan found with their ensemble's name;
    < and > step through the found channels;
  - the gear: scan again, the gain, which dongle, an rtl_tcp server, an IQ recording;
  - "Signal details": sync, SNR, the ensemble, the service and its error counts, or the log.

Keys: Left/Right channels, Space pause, F favorite, D details, S scan, O open a recording,
T rtl_tcp server, F11 full screen, Ctrl+Q quit. Drop a recording on the window to play it.

rtl_tcp: on the computer with the dongle, start

    rtl_tcp -a 0.0.0.0 -s 2048000

then in OpenDial-DAB: gear > Connect to an rtl_tcp server, and give its address (for example
192.168.1.50:1234). OpenDial-DAB connects there again the next time it starts.

Command line:  opendial-dab [recording.iq] [--rtltcp HOST[:PORT]] [--channel 12B]

Settings and favorites are kept in ~/.config/opendial-dab, the stations' slides and the log
in ~/.local/share/opendial-dab.


The dongle does not open?
-------------------------
  - Unplug it and plug it in again after installing (so the udev rule applies).
  - Another program may have it (another SDR program, rtl_tcp, rtl_fm): close it.
  - The DVB-T TV driver (dvb_usb_rtl28xxu) is detached automatically; if your system still
    complains, blacklist it: echo 'blacklist dvb_usb_rtl28xxu' | sudo tee
    /etc/modprobe.d/blacklist-rtl-sdr.conf, then replug.


Command-line decoder
--------------------
opendial-dab-cli decodes a recording or an rtl_tcp server on the terminal (DLS text, slides,
a WAV file, or live sound through aplay). Run it without arguments for its options, and see
the home page's README for examples. It is also available alone (x86_64 and arm64 for the
Raspberry Pi) as OpenDial-DAB-CLI-@VERSION@-linux-*.tar.gz.


There is no DAB on the air where OpenDial-DAB is developed (Arizona), so it was tested with a
test ensemble. Reports from real broadcasts are very welcome: open an issue on the home page
with the channel, what played and what did not.


License
-------
OpenDial-DAB is free software under the GNU General Public License version 3 (COPYING).
It contains welle.io's DAB backend (GPL-2.0-or-later), FAAD2 (GPL-2.0-or-later), FFTW
(GPL-2.0-or-later), mpg123 (LGPL-2.1), the RTL-SDR Blog librtlsdr (GPL-2.0-or-later) and the
DSEG7 font by Keshikan (SIL Open Font License 1.1, data/licenses). The complete source code is
at https://github.com/ferrellsl/OpenDial-DAB.
