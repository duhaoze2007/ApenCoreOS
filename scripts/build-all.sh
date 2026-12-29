#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Full build: rootfs (debootstrap + packages + apps + module + ARK), then ISO.
# usage: scripts/build-all.sh   (run as root; see docs/BUILD.md)
set -euo pipefail
SRC=$(cd "$(dirname "$0")/.." && pwd)
ROOTFS=${ROOTFS:-/srv/apencore/rootfs}
OUT=${OUT:-$SRC/dist/apencoreos-0.1.0-x86_64.iso}

"$SRC/scripts/build-rootfs.sh" "$ROOTFS" "$SRC"
make -C "$SRC/kernel/ark" -j"$(nproc)" >/dev/null
"$SRC/scripts/build-iso.sh" "$ROOTFS" "$SRC" "$OUT"
