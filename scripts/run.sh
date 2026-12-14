#!/bin/bash
KDIR=${KDIR:-~/kernel/linux}

# KVM single-step corrupts lx-symbols' module-load breakpoint; use TCG for gdb
if [ -n "$GDB" ]; then
  ACCEL="-accel tcg -cpu max -smp 1"
else
  ACCEL="-enable-kvm -cpu host -smp 2"
fi

# PAD=1 passes the gamepad receiver through by physical port (bus 3, port 2),
# so it follows the receiver as it re-enumerates (1a34:f517 -> 413d:2131)
if [ -n "$PAD" ]; then
  USB="-device qemu-xhci -device usb-host,hostbus=${PAD_BUS:-3},hostport=${PAD_PORT:-2}"
fi

qemu-system-x86_64 $ACCEL -m 1G \
  -kernel "$KDIR/arch/x86/boot/bzImage" \
  -initrd ~/kernel/initramfs.cpio.gz \
  -append "console=ttyS0 panic=1 nokaslr" \
  -nographic -no-reboot -s $USB
