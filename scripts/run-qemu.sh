#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Quick QEMU launcher for the ApenCoreOS live ISO.
# usage: scripts/run-qemu.sh [bios|uefi] [path/to.iso]
set -euo pipefail
SRC=$(cd "$(dirname "$0")/.." && pwd)
MODE=${1:-bios}
ISO=${2:-$SRC/dist/apencoreos-0.1.0-x86_64.iso}
[ -f "$ISO" ] || { echo "ISO not found: $ISO" >&2; exit 1; }

if [ -w /dev/kvm ]; then
    ACCEL=(-enable-kvm -cpu host)
else
    ACCEL=(-accel tcg,thread=multi)
fi
COMMON=(-m 2048 -smp 2 -cdrom "$ISO" -boot d -vga std -nic user,model=e1000)
case "$MODE" in
bios)
    exec qemu-system-x86_64 "${ACCEL[@]}" "${COMMON[@]}"
    ;;
uefi)
    if [ -f /usr/share/ovmf/OVMF.fd ]; then
        exec qemu-system-x86_64 "${ACCEL[@]}" "${COMMON[@]}" \
            -bios /usr/share/ovmf/OVMF.fd
    elif [ -f /usr/share/OVMF/OVMF_CODE.fd ] && [ -f /usr/share/OVMF/OVMF_VARS.fd ]; then
        VARS=$(mktemp /tmp/apencore-OVMF_VARS.XXXXXX.fd)
        cp /usr/share/OVMF/OVMF_VARS.fd "$VARS"
        exec qemu-system-x86_64 "${ACCEL[@]}" "${COMMON[@]}" \
            -drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE.fd \
            -drive if=pflash,format=raw,file="$VARS"
    else
        echo "OVMF firmware not found; install the 'ovmf' package." >&2
        exit 1
    fi
    ;;
*)
    echo "usage: scripts/run-qemu.sh [bios|uefi] [iso]" >&2
    exit 2
    ;;
esac
