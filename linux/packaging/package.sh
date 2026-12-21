#!/bin/bash
# Builds the Linux release of OpenDial-DAB: the desktop app (.tar.gz and .deb, x86_64) and the
# command-line decoder alone (x86_64 and arm64 .tar.gz), into dist/<version>/.
#
#   linux/packaging/package.sh [VERSION]          (default: the APP_VERSION in linux/src/main.cpp)
#
# Run it on Ubuntu 22.04 (WSL: wsl -d Ubuntu-22.04), so the programs need only glibc 2.35 and run
# on Ubuntu 22.04+, Debian 12+, Raspberry Pi OS 12+. One-time setup there:
#   apt-get install cmake ninja-build g++ libfftw3-dev libfaad-dev libgtk-3-dev libpulse-dev \
#                   libusb-1.0-0-dev libcurl4-openssl-dev g++-aarch64-linux-gnu imagemagick
# FFTW and FAAD2 are linked statically, mpg123 is welle.io's own, libstdc++/libgcc static: the app
# needs only GTK 3, libpulse, libusb and libcurl at run time; the CLI only glibc.
set -euo pipefail
src=$(cd "$(dirname "$0")/../.." && pwd)
ver=${1:-$(sed -n 's/^#define APP_VERSION "\(.*\)"/\1/p' "$src/linux/src/main.cpp" | head -1)}
work=${WORK:-$HOME/odab-release}
out="$src/dist/$ver"
pk="$src/linux/packaging"
echo "OpenDial-DAB $ver: building in $work, packages to $out"
rm -rf "$work"
mkdir -p "$work" "$out"

# ---- x86_64: the app and the CLI
cmake -S "$src" -B "$work/x64" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr \
      -DOPENDIAL_BUNDLED_MPG123=ON -DOPENDIAL_STATIC_LINUX=ON >/dev/null
ninja -C "$work/x64" opendial-dab opendial-dab-cli
# ---- arm64 (Raspberry Pi 3/4/5 with a 64-bit OS): the CLI, all of welle.io's bundled libraries
cat > "$work/aarch64.cmake" <<'EOF'
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_C_COMPILER aarch64-linux-gnu-gcc)
set(CMAKE_CXX_COMPILER aarch64-linux-gnu-g++)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
EOF
cmake -S "$src" -B "$work/arm64" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE="$work/aarch64.cmake" \
      -DOPENDIAL_BUNDLED_LIBS=ON -DOPENDIAL_STATIC_LINUX=ON -DOPENDIAL_LINUX_GUI=OFF >/dev/null
ninja -C "$work/arm64" opendial-dab-cli
strip "$work/x64/opendial-dab" "$work/x64/opendial-dab-cli"
aarch64-linux-gnu-strip "$work/arm64/opendial-dab-cli"

readme() { sed "s/@VERSION@/$ver/g" "$pk/README.txt" > "$1"; }

# ---- the app's tarball
t="OpenDial-DAB-$ver-linux-x86_64"
d="$work/pkg/$t"
mkdir -p "$d/data/icons" "$d/icons" "$d/udev"
cp "$work/x64/opendial-dab" "$work/x64/opendial-dab-cli" "$d/"
cp -R "$work/x64/data/fonts" "$work/x64/data/licenses" "$d/data/"
cp "$pk/icons/opendial-dab-256.png" "$d/data/icons/opendial-dab.png"
cp "$pk"/icons/*.png "$d/icons/"
cp "$pk/60-opendial-dab-rtlsdr.rules" "$d/udev/"
cp "$pk/opendial-dab.desktop" "$pk/install.sh" "$src/COPYING" "$d/"
chmod 755 "$d/install.sh" "$d/opendial-dab" "$d/opendial-dab-cli"
readme "$d/README.txt"
tar -C "$work/pkg" --owner=0 --group=0 -czf "$out/$t.tar.gz" "$t"

# ---- the .deb
deb="$work/deb"
mkdir -p "$deb/DEBIAN" "$deb/usr/bin" "$deb/usr/share/opendial-dab" "$deb/usr/share/applications" \
         "$deb/usr/lib/udev/rules.d" "$deb/usr/share/doc/opendial-dab"
cp "$work/x64/opendial-dab" "$work/x64/opendial-dab-cli" "$deb/usr/bin/"
cp -R "$work/x64/data/fonts" "$work/x64/data/licenses" "$deb/usr/share/opendial-dab/"
for s in 16 24 32 48 64 128 256; do
    mkdir -p "$deb/usr/share/icons/hicolor/${s}x${s}/apps"
    cp "$pk/icons/opendial-dab-$s.png" "$deb/usr/share/icons/hicolor/${s}x${s}/apps/opendial-dab.png"
done
cp "$pk/opendial-dab.desktop" "$deb/usr/share/applications/io.github.ferrellsl.OpenDialDAB.desktop"
cp "$pk/60-opendial-dab-rtlsdr.rules" "$deb/usr/lib/udev/rules.d/"
readme "$deb/usr/share/doc/opendial-dab/README.txt"
cat > "$deb/usr/share/doc/opendial-dab/copyright" <<EOF
Format: https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/
Upstream-Name: OpenDial-DAB
Source: https://github.com/ferrellsl/OpenDial-DAB

Files: *
Copyright: Stephen Ferrell
License: GPL-3.0
 On Debian systems the license is in /usr/share/common-licenses/GPL-3.
 Contains welle.io's DAB backend (GPL-2.0-or-later), FAAD2 (GPL-2.0-or-later),
 FFTW (GPL-2.0-or-later), mpg123 (LGPL-2.1), RTL-SDR Blog librtlsdr
 (GPL-2.0-or-later) and the DSEG7 font by Keshikan (OFL-1.1,
 /usr/share/opendial-dab/licenses).
EOF
# what the programs link to, as Debian packages
mkdir -p "$work/shlibs/debian"
printf 'Source: opendial-dab\n\nPackage: opendial-dab\nArchitecture: amd64\n' > "$work/shlibs/debian/control"
deps=$(cd "$work/shlibs" && dpkg-shlibdeps -O "$deb/usr/bin/opendial-dab" "$deb/usr/bin/opendial-dab-cli" 2>/dev/null \
       | sed -n 's/^shlibs:Depends=//p')
size=$(du -sk "$deb/usr" | cut -f1)
cat > "$deb/DEBIAN/control" <<EOF
Package: opendial-dab
Version: $ver
Section: hamradio
Priority: optional
Architecture: amd64
Maintainer: Stephen Ferrell <sferrellblue@yahoo.com>
Installed-Size: $size
Depends: $deps
Homepage: https://github.com/ferrellsl/OpenDial-DAB
Description: DAB and DAB+ radio for an RTL-SDR (also over rtl_tcp)
 OpenDial-DAB plays DAB and DAB+ radio from an RTL-SDR dongle on USB, an
 rtl_tcp server on the network or an IQ recording: Band III scan, services,
 favorites, DLS text, the MOT slideshow and signal details, with OpenDial's
 look. Includes opendial-dab-cli, the command-line decoder.
EOF
cat > "$deb/DEBIAN/postinst" <<'EOF'
#!/bin/sh
set -e
if [ "$1" = configure ] && command -v udevadm >/dev/null 2>&1; then
    udevadm control --reload-rules 2>/dev/null || true
    udevadm trigger --subsystem-match=usb 2>/dev/null || true
fi
EOF
cat > "$deb/DEBIAN/postrm" <<'EOF'
#!/bin/sh
set -e
if command -v udevadm >/dev/null 2>&1; then udevadm control --reload-rules 2>/dev/null || true; fi
EOF
chmod 755 "$deb/DEBIAN/postinst" "$deb/DEBIAN/postrm"
find "$deb" -type d -exec chmod 755 {} +
find "$deb/usr/share" "$deb/usr/lib" -type f -exec chmod 644 {} +
dpkg-deb --root-owner-group -Zxz --build "$deb" "$out/opendial-dab_${ver}_amd64.deb" >/dev/null

# ---- the CLI alone
for arch in x86_64 arm64; do
    b=$([ $arch = x86_64 ] && echo x64 || echo arm64)
    c="OpenDial-DAB-CLI-$ver-linux-$arch"
    mkdir -p "$work/pkg/$c"
    cp "$work/$b/opendial-dab-cli" "$src/COPYING" "$work/pkg/$c/"
    cat > "$work/pkg/$c/README.txt" <<EOF
opendial-dab-cli $ver for Linux ($arch) - the OpenDial-DAB command-line decoder.

Plays a DAB/DAB+ service from an IQ recording (2.048 MS/s, u8 as rtl_sdr makes them) or live
from an rtl_tcp server: DLS text and slides on the terminal, the audio to a WAV file or, with
--play, to the speakers through aplay. Needs glibc 2.35 or later (Ubuntu 22.04+, Debian 12+,
Raspberry Pi OS 12 "bookworm" 64-bit) and nothing else.

    ./opendial-dab-cli 12B.iq --service "Radio" --wav radio.wav --slides slides
    ./opendial-dab-cli --rtltcp 192.168.1.50:1234 --scan --play
    ./opendial-dab-cli --rtltcp 127.0.0.1:1234 --channel 12B --play      # dongle on this Pi:
                                                                         # rtl_tcp -a 127.0.0.1 first

Run it without arguments for every option; examples in the README at
https://github.com/ferrellsl/OpenDial-DAB. GPL-3.0 (COPYING); contains welle.io's DAB backend,
FAAD2, mpg123$([ $arch = x86_64 ] && echo ", FFTW" || echo " and KISS FFT").
EOF
    tar -C "$work/pkg" --owner=0 --group=0 -czf "$out/$c.tar.gz" "$c"
done

cd "$out"
sha256sum OpenDial-DAB-$ver-linux-x86_64.tar.gz opendial-dab_${ver}_amd64.deb \
          OpenDial-DAB-CLI-$ver-linux-x86_64.tar.gz OpenDial-DAB-CLI-$ver-linux-arm64.tar.gz > SHA256SUMS-linux.txt
ls -la "$out"
echo "Depends: $deps"
