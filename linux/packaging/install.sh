#!/bin/sh
# OpenDial-DAB for Linux - installs the program from this unpacked folder.
#
#   ./install.sh               for you only: ~/.local/opt/opendial-dab, a link in ~/.local/bin,
#                              a menu entry and an icon (no root needed)
#   sudo ./install.sh --system for everyone: /opt/opendial-dab, /usr/local/bin, the menu entry,
#                              and the udev rule that lets users open an RTL-SDR dongle
#   sudo ./install.sh --udev   only the udev rule (a per-user install that wants the USB dongle)
#   ./install.sh --uninstall   removes a per-user install (sudo ... --system --uninstall: a system one)
#
# Your settings (~/.config/opendial-dab) and slides (~/.local/share/opendial-dab) are never touched.
set -e
here=$(cd "$(dirname "$0")" && pwd)
mode=user
action=install
for a in "$@"; do
    case "$a" in
        --system) mode=system ;;
        --udev) action=udev ;;
        --uninstall) action=uninstall ;;
        -h|--help) sed -n '2,12p' "$0"; exit 0 ;;
        *) echo "unknown option: $a (try --help)"; exit 2 ;;
    esac
done

APPID=io.github.ferrellsl.OpenDialDAB
RULES=/etc/udev/rules.d/60-opendial-dab-rtlsdr.rules
if [ "$mode" = system ]; then
    prefix=/opt/opendial-dab; bindir=/usr/local/bin; share=/usr/local/share
else
    prefix="$HOME/.local/opt/opendial-dab"; bindir="$HOME/.local/bin"; share="${XDG_DATA_HOME:-$HOME/.local/share}"
fi

need_root() {
    if [ "$(id -u)" != 0 ]; then echo "This needs root: run it with sudo."; exit 1; fi
}

udev_rule() {
    need_root
    install -m 644 "$here/udev/60-opendial-dab-rtlsdr.rules" "$RULES"
    if command -v udevadm >/dev/null 2>&1; then
        udevadm control --reload-rules || true
        udevadm trigger --subsystem-match=usb || true
    fi
    echo "Installed $RULES. Unplug the RTL-SDR and plug it in again."
}

if [ "$action" = udev ]; then udev_rule; exit 0; fi
[ "$mode" = system ] && need_root

if [ "$action" = uninstall ]; then
    rm -rf "$prefix"
    rm -f "$bindir/opendial-dab" "$bindir/opendial-dab-cli" "$share/applications/$APPID.desktop"
    for s in 16 24 32 48 64 128 256; do rm -f "$share/icons/hicolor/${s}x${s}/apps/opendial-dab.png"; done
    [ "$mode" = system ] && rm -f "$RULES"
    command -v update-desktop-database >/dev/null 2>&1 && update-desktop-database "$share/applications" 2>/dev/null || true
    echo "OpenDial-DAB removed from $prefix."
    exit 0
fi

mkdir -p "$prefix" "$bindir" "$share/applications"
cp -R "$here/opendial-dab" "$here/opendial-dab-cli" "$here/data" "$prefix/"
cp "$here/README.txt" "$here/COPYING" "$prefix/" 2>/dev/null || true
ln -sf "$prefix/opendial-dab" "$bindir/opendial-dab"
ln -sf "$prefix/opendial-dab-cli" "$bindir/opendial-dab-cli"
for s in 16 24 32 48 64 128 256; do
    mkdir -p "$share/icons/hicolor/${s}x${s}/apps"
    cp "$here/icons/opendial-dab-$s.png" "$share/icons/hicolor/${s}x${s}/apps/opendial-dab.png"
done
sed "s|^Exec=opendial-dab|Exec=$prefix/opendial-dab|" "$here/opendial-dab.desktop" > "$share/applications/$APPID.desktop"
command -v update-desktop-database >/dev/null 2>&1 && update-desktop-database "$share/applications" 2>/dev/null || true
command -v gtk-update-icon-cache >/dev/null 2>&1 && gtk-update-icon-cache -q -t "$share/icons/hicolor" 2>/dev/null || true
echo "OpenDial-DAB installed in $prefix (menu: Sound & Video; command: opendial-dab)."
if [ "$mode" = system ]; then
    udev_rule
elif [ ! -e "$RULES" ] && [ ! -e /usr/lib/udev/rules.d/60-opendial-dab-rtlsdr.rules ] && [ ! -e /lib/udev/rules.d/60-rtl-sdr.rules ] && [ ! -e /etc/udev/rules.d/rtl-sdr.rules ]; then
    echo "For a USB RTL-SDR, also run once:  sudo $here/install.sh --udev"
fi
case ":$PATH:" in *":$bindir:"*) ;; *) echo "Note: $bindir is not on your PATH; start it from the menu, or log out and in again." ;; esac
