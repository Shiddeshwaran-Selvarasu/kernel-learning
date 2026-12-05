#!/bin/bash
KDIR=${KDIR:-~/kernel/linux}
qemu-system-x86_64 -enable-kvm -cpu host -m 1G -smp 2 \
  -kernel "$KDIR/arch/x86/boot/bzImage" \
  -initrd ~/kernel/initramfs.cpio.gz \
  -append "console=ttyS0 panic=1" \
  -nographic -no-reboot
