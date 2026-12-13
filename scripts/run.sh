#!/bin/bash
KDIR=${KDIR:-~/kernel/linux}

# KVM single-step corrupts lx-symbols' module-load breakpoint; use TCG for gdb
if [ -n "$DEBUG" ]; then
  ACCEL="-accel tcg -cpu max -smp 1"
else
  ACCEL="-enable-kvm -cpu host -smp 2"
fi

qemu-system-x86_64 $ACCEL -m 1G \
  -kernel "$KDIR/arch/x86/boot/bzImage" \
  -initrd ~/kernel/initramfs.cpio.gz \
  -append "console=ttyS0 panic=1 nokaslr" \
  -nographic -no-reboot -s
