#!/bin/bash

set -e

ROOT=~/kernel/initramfs

MODULE_DIR="$(dirname "$0")/../modules/"
TOOLS_BUILD_DIR="$(dirname "$0")/../initramfs/tools/.build"

cp "$(dirname "$0")/../initramfs/init" "$ROOT/init"
chmod +x "$ROOT/init"

mkdir -p "$ROOT/root"
echo "$(pwd)"
make -C "$MODULE_DIR" all
find "$MODULE_DIR" -name '*.ko' -exec cp {} "$ROOT/root/" \;

rm -rf "$TOOLS_BUILD_DIR" && mkdir "$TOOLS_BUILD_DIR" && cd "$TOOLS_BUILD_DIR"
cmake .. && make
cp ioctl_helper  "$ROOT/root/"

cd "$ROOT"
find . -print0 | cpio --null -o --format=newc 2>/dev/null | gzip -9 > ~/kernel/initramfs.cpio.gz

echo "initramfs ready"

