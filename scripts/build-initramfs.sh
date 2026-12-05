#!/bin/bash

set -e

ROOT=~/kernel/initramfs

cp "$(dirname "$0")/../initramfs/init" "$ROOT/init"
chmod +x "$ROOT/init"
cd "$ROOT"

find . -print0 | cpio --null -o --format=newc 2>/dev/null | gzip -9 > ~/kernel/initramfs.cpio.gz

echo "initramfs ready"

