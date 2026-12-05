#!/bin/bash
set -e
KDIR=${KDIR:-~/kernel/linux}
make -C "$KDIR" -j"$(nproc)"

