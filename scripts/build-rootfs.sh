#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Build the ApenCoreOS live root filesystem from a clean Ubuntu 24.04
# (noble) debootstrap.  Must run as root on an x86-64 Ubuntu 24.04 host.
#
# usage: build-rootfs.sh [ROOTFS_DIR] [SOURCE_DIR]
#   ROOTFS_DIR default: /srv/apencore/rootfs
#   SOURCE_DIR default: the repository containing this script
#
# After this script finishes, run:
#   scripts/build-iso.sh ROOTFS SOURCE dist/apencoreos-0.1.0-x86_64.iso
#
# KERNEL_VERSION can be overridden if the noble-updates kernel changes.
set -euo pipefail

ROOTFS=${1:-/srv/apencore/rootfs}
SRC=$(cd "${2:-$(dirname "$0")/..}" && pwd)
SUITE=${SUITE:-noble}
MIRROR=${MIRROR:-http://archive.ubuntu.com/ubuntu}
KVER=${KERNEL_VERSION:-6.8.0-163-generic}

if [ "$(id -u)" -ne 0 ]; then
    echo "build-rootfs.sh must run as root" >&2
    exit 1
fi
for tool in debootstrap rsync zstd mksquashfs xorriso grub-mkrescue \
            grub-file cpio gzip; do
    command -v "$tool" >/dev/null || { echo "missing build tool: $tool" >&2; exit 1; }
done

mkdir -p "$(dirname "$ROOTFS")"

if [ ! -d "$ROOTFS/etc" ]; then
    echo "[1/9] debootstrap $SUITE"
    debootstrap --variant=minbase --arch=amd64 "$SUITE" "$ROOTFS" "$MIRROR"
fi

cleanup() {
    for d in dev proc sys; do
        mountpoint -q "$ROOTFS/$d" && umount "$ROOTFS/$d" || true
    done
}
trap cleanup EXIT

echo "[2/9] mounting pseudo filesystems"
for d in dev proc sys; do
    mkdir -p "$ROOTFS/$d"
    mountpoint -q "$ROOTFS/$d" || mount --bind "/$d" "$ROOTFS/$d"
done
cp /etc/resolv.conf "$ROOTFS/etc/resolv.conf"

echo "[3/9] configuring APT"
cat > "$ROOTFS/etc/apt/sources.list" <<EOS
deb $MIRROR noble main universe restricted multiverse
deb http://archive.ubuntu.com/ubuntu noble-updates main universe restricted multiverse
deb http://security.ubuntu.com/ubuntu noble-security main universe restricted multiverse
EOS
rm -f "$ROOTFS"/etc/apt/sources.list.d/*.sources
chroot "$ROOTFS" apt-get update -qq

echo "[4/9] installing live system packages"
DEBIAN_FRONTEND=noninteractive chroot "$ROOTFS" \
  apt-get install -y -qq --no-install-recommends \
    ca-certificates locales tzdata sudo kmod udev systemd-standalone-sysusers \
    dbus dbus-x11 dbus-bin dbus-daemon dbus-system-bus-common dbus-session-bus-common \
    busybox-static iproute2 iputils-ping procps pciutils usbutils file less nano \
    xdg-utils shared-mime-info \
    "linux-image-$KVER" "linux-headers-$KVER" "linux-modules-extra-$KVER" \
    xserver-xorg-core xserver-xorg-input-libinput xserver-xorg-input-evdev \
    xserver-xorg-video-vesa xserver-xorg-video-fbdev xinit xauth \
    x11-xserver-utils x11-utils openbox adwaita-icon-theme librsvg2-common \
    fonts-dejavu-core fonts-noto-cjk \
    libgtk-3-0 libgtk-3-bin libvte-2.91-0 \
    build-essential pkg-config libgtk-3-dev libvte-2.91-dev

echo "[5/9] configuring identity, locale and themes"
ln -snf "/usr/share/zoneinfo/Etc/UTC" "$ROOTFS/etc/localtime"
printf 'Etc/UTC\n' > "$ROOTFS/etc/timezone"
install -d "$ROOTFS/root/.config/gtk-3.0" "$ROOTFS/etc/gtk-3.0" \
           "$ROOTFS/etc/apencore/services" "$ROOTFS/etc/apencore/openbox" \
           "$ROOTFS/usr/lib/apencore" "$ROOTFS/usr/share/apencore/tests" \
           "$ROOTFS/boot/apencore"
install -m 644 "$SRC/config/rootfs/etc/hostname" "$ROOTFS/etc/hostname"
install -m 644 "$SRC/config/rootfs/etc/hosts" "$ROOTFS/etc/hosts"
install -m 644 "$SRC/config/rootfs/etc/os-release" "$ROOTFS/etc/os-release"
install -m 644 "$SRC/config/rootfs/etc/issue" "$ROOTFS/etc/issue"
install -m 644 "$SRC/config/rootfs/etc/motd" "$ROOTFS/etc/motd"
install -m 644 "$SRC/config/rootfs/etc/machine-id" "$ROOTFS/etc/machine-id"
install -m 644 "$SRC/config/rootfs/etc/gtk-3.0/settings.ini" "$ROOTFS/etc/gtk-3.0/settings.ini"
install -m 644 "$SRC/config/rootfs/etc/gtk-3.0/settings.ini" "$ROOTFS/root/.config/gtk-3.0/settings.ini"
install -m 644 "$SRC/config/rootfs/etc/default/locale" "$ROOTFS/etc/default/locale"
chroot "$ROOTFS" locale-gen en_US.UTF-8 zh_CN.UTF-8 >/dev/null
chroot "$ROOTFS" sh -c 'echo apencore > /etc/hostname'

echo "[6/9] building ApenCore userspace"
install -d "$ROOTFS/usr/src/apencoreos"
rsync -a --delete --exclude .git --exclude build --exclude stage \
      "$SRC/" "$ROOTFS/usr/src/apencoreos/"
chroot "$ROOTFS" make -C /usr/src/apencoreos -j"$(nproc)" >/dev/null
chroot "$ROOTFS" make -C /usr/src/apencoreos install DESTDIR=/ >/dev/null
chroot "$ROOTFS" make -C /usr/src/apencoreos/kernel/apencore_core \
      KDIR="/lib/modules/$KVER/build" >/dev/null
install -D -m 644 "$ROOTFS/usr/src/apencoreos/kernel/apencore_core/apencore_core.ko" \
        "$ROOTFS/lib/modules/$KVER/extra/apencore_core.ko"
chroot "$ROOTFS" depmod -a "$KVER"

echo "[7/9] building the research kernel (ARK)"
chroot "$ROOTFS" make -C /usr/src/apencoreos/kernel/ark -j"$(nproc)" >/dev/null
install -m 644 "$ROOTFS/usr/src/apencoreos/kernel/ark/ark.elf" "$ROOTFS/boot/apencore/ark.elf"

echo "[8/9] installing configuration and helper scripts"
install -m 644 "$SRC/config/services/"*.service "$ROOTFS/etc/apencore/services/"
install -m 644 "$SRC/config/openbox/rc.xml" "$ROOTFS/etc/apencore/openbox/rc.xml"
install -m 644 "$SRC/config/openbox/menu.xml" "$ROOTFS/etc/apencore/openbox/menu.xml"
install -m 755 "$SRC/scripts/apencore-session" "$SRC/scripts/start-x11" \
            "$SRC/scripts/network-up" "$SRC/scripts/udev-start" \
            "$SRC/scripts/udhcpc.script" "$ROOTFS/usr/lib/apencore/"
install -m 644 "$SRC/desktop/apencore.css" "$ROOTFS/usr/share/apencore/apencore.css"
install -m 644 "$SRC/docs/QUICKSTART.md" "$ROOTFS/usr/share/apencore/QUICKSTART.md"
install -m 644 "$SRC/tests/smoke.sh" "$ROOTFS/usr/share/apencore/tests/smoke.sh"
chmod 755 "$ROOTFS/usr/share/apencore/tests/smoke.sh"

echo "[9/9] cleaning caches and build artefacts"
chroot "$ROOTFS" apt-get clean >/dev/null 2>&1 || true
chroot "$ROOTFS" make -C /usr/src/apencoreos/kernel/apencore_core \
      KDIR="/lib/modules/$KVER/build" clean >/dev/null 2>&1 || true
rm -rf "$ROOTFS"/var/lib/apt/lists/* "$ROOTFS"/var/cache/ldconfig/* \
       "$ROOTFS"/tmp/* "$ROOTFS"/var/tmp/* "$ROOTFS"/root/.cache \
       "$ROOTFS"/root/.bash_history "$ROOTFS"/usr/src/apencoreos/build \
       "$ROOTFS"/run/* "$ROOTFS"/var/log/*
# Keep the source readable for the live system but drop object files.
find "$ROOTFS/usr/src/apencoreos/kernel/ark" -maxdepth 1 \
     \( -name '*.o' -o -name 'ark.elf' \) -delete 2>/dev/null || true
find "$ROOTFS/usr/src/apencoreos/kernel/apencore_core" -maxdepth 1 \
     \( -name '*.o' -o -name '*.mod*' -o -name '*.order' -o -name '*.symvers' \
        -o -name '.*.cmd' -o -name '*.ko' \) -delete 2>/dev/null || true
chroot "$ROOTFS" apt-get clean >/dev/null 2>&1 || true
# Use the ARK image copied into the rootfs by the ISO builder.
sync
echo "rootfs ready: $ROOTFS"
