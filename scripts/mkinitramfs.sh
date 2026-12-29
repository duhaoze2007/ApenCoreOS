#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Build the ApenCoreOS boot initramfs.
#
# The initramfs is deliberately tiny: a static busybox, the handful of
# non-builtin modules needed to find and mount the live root, our /init
# script, and nothing else.  The live root itself is
# /apencore/filesystem.squashfs on the ISO (mounted read-only) with a
# tmpfs overlay for writes.
#
# usage: mkinitramfs.sh <rootfs> <output.img> [kernel-release]
set -euo pipefail

ROOTFS=${1:?usage: mkinitramfs.sh ROOTFS OUTPUT INITRD [KVER]}
OUTPUT=${2:?usage: mkinitramfs.sh ROOTFS OUTPUT INITRD [KVER]}
KVER=${3:-$(ls "$ROOTFS/lib/modules" | head -n1)}
MODBASE="$ROOTFS/lib/modules/$KVER"

if [ ! -x "$ROOTFS/bin/busybox" ]; then
  echo "error: $ROOTFS/bin/busybox not found (install busybox-static)" >&2
  exit 1
fi

WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$WORK"/{bin,sbin,proc,sys,dev,tmp,modules,run}

# static busybox + applet symlinks
cp "$ROOTFS/bin/busybox" "$WORK/bin/busybox"
chmod 755 "$WORK/bin/busybox"
for a in sh mount umount mkdir switch_root insmod sleep ls cat echo dmesg \
         poweroff reboot grep head tail findmnt stat; do
  ln -s busybox "$WORK/bin/$a"
done

# Modules that are not built into the Ubuntu 6.8 generic kernel used by
# the prototype.  Decompress them because busybox insmod does not handle
# zstd-compressed modules.
load_modules=(
  "fs/overlayfs/overlay.ko.zst:overlay.ko"
  "fs/isofs/isofs.ko.zst:isofs.ko"
  "drivers/usb/host/xhci-pci-renesas.ko.zst:xhci-pci-renesas.ko"
  "drivers/usb/host/xhci-pci.ko.zst:xhci-pci.ko"
  "drivers/usb/storage/usb-storage.ko.zst:usb-storage.ko"
  "drivers/usb/storage/uas.ko.zst:uas.ko"
)
for entry in "${load_modules[@]}"; do
  src=${entry%%:*}
  dst=${entry##*:}
  if [ -f "$MODBASE/kernel/$src" ]; then
    zstd -q -d -c "$MODBASE/kernel/$src" > "$WORK/modules/$dst"
  else
    echo "warning: module $src not found; skipped" >&2
  fi
done

cat > "$WORK/init" <<'INIT'
#!/bin/busybox sh
# ApenCoreOS initramfs /init - find the live root, mount it through
# overlayfs and hand over to /sbin/init on the new root.
/bin/busybox mkdir -p /proc /sys /dev /run /tmp
/bin/busybox mount -t proc proc /proc
/bin/busybox mount -t sysfs sysfs /sys
/bin/busybox mount -t devtmpfs devtmpfs /dev
/bin/busybox sleep 0.2

# Non-builtin modules (all decompressed).  Failures are non-fatal: if the
# machine only needs builtins, boot still works.
for m in overlay isofs xhci-pci-renesas xhci-pci usb-storage uas; do
  [ -f "/modules/$m.ko" ] && /bin/busybox insmod "/modules/$m.ko" 2>/dev/null
done

fail() {
  echo
  echo "ApenCoreOS initramfs: $*"
  echo "Dropping to a rescue shell.  Available devices:"
  ls -l /dev/sd* /dev/sr* /dev/vd* /dev/nvme* 2>/dev/null
  exec /bin/sh
}

# Wait a little for the CD-ROM / USB disk to appear.
i=0
while [ "$i" -lt 40 ]; do
  [ -e /dev/sr0 ] || [ -e /dev/sda ] || [ -e /dev/sda1 ] && break
  i=$((i + 1))
  /bin/busybox sleep 0.25
done

FOUND=
for dev in /dev/sr0 /dev/sr1 /dev/sda /dev/sda1 /dev/sdb /dev/sdb1 \
           /dev/vda /dev/vda1 /dev/nvme0n1 /dev/nvme0n1p1; do
  [ -b "$dev" ] || continue
  mkdir -p /cdrom
  if mount -t iso9660 -o ro "$dev" /cdrom 2>/dev/null; then
    if [ -f /cdrom/apencore/filesystem.squashfs ]; then
      FOUND=$dev
      break
    fi
    umount /cdrom 2>/dev/null
  fi
done
[ -n "$FOUND" ] || fail "live root image not found on any device"
echo "ApenCoreOS initramfs: live root on $FOUND"

mkdir -p /lower /overlay
mount -t squashfs -o ro /cdrom/apencore/filesystem.squashfs /lower
[ -d /lower/etc ] || fail "squashfs mount failed (overlay/squashfs support missing?)"
mount -t tmpfs -o mode=0755 tmpfs /overlay
mkdir -p /overlay/upper /overlay/work /overlay/merged
mount -t overlay overlay \
  -o lowerdir=/lower,upperdir=/overlay/upper,workdir=/overlay/work \
  /overlay/merged || fail "overlayfs mount failed"

# Make kernel filesystems visible from the new root as well.  apencore-init
# mounts its own /proc, /sys, /dev and /run later, so these moves are a
# convenience for switch_root and for the initramfs' /cdrom reference.
mkdir -p /overlay/merged/proc /overlay/merged/sys /overlay/merged/dev \
         /overlay/merged/cdrom /overlay/merged/run /overlay/merged/tmp
mount --move /proc /overlay/merged/proc 2>/dev/null
mount --move /sys  /overlay/merged/sys  2>/dev/null
mount --move /cdrom /overlay/merged/cdrom 2>/dev/null
# Move /dev last: after this the initramfs has no device nodes, but nothing
# else is needed before switch_root.
mount --move /dev /overlay/merged/dev 2>/dev/null

exec switch_root /overlay/merged /sbin/init
INIT
chmod 755 "$WORK/init"

mkdir -p "$(dirname "$OUTPUT")"
(
  cd "$WORK"
  find . -print0 | cpio --null -o --format=newc 2>/dev/null | gzip -9
) > "$OUTPUT"
echo "initramfs written: $OUTPUT ($(du -h "$OUTPUT" | cut -f1))"
