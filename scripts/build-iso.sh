#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Assemble the ApenCoreOS hybrid (BIOS + UEFI) live ISO.
#
# usage: build-iso.sh ROOTFS SRCDIR OUTPUT.iso
#
# The rootfs must be clean (no /proc, /sys, /dev bind mounts) and the
# tools themselves must contain the ApenCore userspace, the
# apencore_core module and a matching Ubuntu 6.8 generic kernel.
set -euo pipefail

ROOTFS=${1:?usage: build-iso.sh ROOTFS SRCDIR OUTPUT.iso}
SRC=${2:?usage: build-iso.sh ROOTFS SRCDIR OUTPUT.iso}
OUT=${3:?usage: build-iso.sh ROOTFS SRCDIR OUTPUT.iso}
KVER=${KVER:-$(ls "$ROOTFS/lib/modules" | head -n1)}
VOLID=${VOLID:-APENCORE_ISO}

if findmnt -no TARGET "$ROOTFS/proc" >/dev/null 2>&1; then
  echo "error: $ROOTFS/proc is still a mount point; unmount /dev /proc /sys first" >&2
  exit 1
fi

WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$WORK/iso/boot/grub" "$WORK/iso/boot/apencore" "$WORK/iso/apencore"
cp "$ROOTFS/boot/vmlinuz-$KVER" "$WORK/iso/boot/apencore/vmlinuz"
cp "$SRC/iso/boot/grub/grub.cfg" "$WORK/iso/boot/grub/grub.cfg"
mkdir -p "$WORK/iso/boot/grub/fonts"
if [ -f /usr/share/grub/unicode.pf2 ]; then
  cp /usr/share/grub/unicode.pf2 "$WORK/iso/boot/grub/fonts/unicode.pf2"
fi
if [ -f "$SRC/kernel/ark/ark.elf" ]; then
  cp "$SRC/kernel/ark/ark.elf" "$WORK/iso/boot/apencore/ark.elf"
elif [ -f "$ROOTFS/boot/apencore/ark.elf" ]; then
  cp "$ROOTFS/boot/apencore/ark.elf" "$WORK/iso/boot/apencore/ark.elf"
fi

# Live root: read-only squashfs, overlaid with tmpfs by the initramfs.
mksquashfs "$ROOTFS" "$WORK/iso/apencore/filesystem.squashfs" \
  -comp zstd -Xcompression-level 15 -b 256K -no-xattrs -noappend -quiet
SIZE=$(stat -c %s "$WORK/iso/apencore/filesystem.squashfs")
printf '%s\n' "$SIZE" > "$WORK/iso/apencore/filesystem.size"
echo "$SIZE" > "$WORK/iso/apencore/filesystem.size"

# Boot initramfs (busybox + six modules + /init).
"$SRC/scripts/mkinitramfs.sh" "$ROOTFS" "$WORK/iso/boot/apencore/initrd.img" "$KVER"

mkdir -p "$(dirname "$OUT")"
grub-mkrescue -o "$OUT" "$WORK/iso" -- -volid "$VOLID" >/dev/null
sha256sum "$OUT" > "$OUT.sha256"
echo "ISO written: $OUT"
cat "$OUT.sha256"
