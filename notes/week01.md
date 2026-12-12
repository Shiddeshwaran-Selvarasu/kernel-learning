# Week 1: Build and boot my own kernel
 
**Goal:** a kernel I built myself, booting in QEMU with KVM, with a one-command build-and-boot loop.
**Result:** Linux 7.4.0-rc5 (mainline) boots to a BusyBox shell in a couple of seconds.
 
## What I did
 
1. **Cloned mainline, shallow** (latest code only, about 290 MB instead of several GB):
```bash
git clone --depth=1 https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git
make kernelversion   # 7.4.0-rc5
```
   History can be fetched later with `git fetch --unshallow` when I start sending patches.
 
2. **Configured and built the kernel:**
```bash
make x86_64_defconfig
make kvm_guest.config                            # virtio drivers for QEMU
scripts/config -e DEBUG_INFO_DWARF5 -e GDB_SCRIPTS   # debug symbols for later gdb work
make olddefconfig
make -j$(nproc)                                  # -> arch/x86/boot/bzImage
```
 
3. **Built a static BusyBox 1.37.0** for the userspace:
   - `CONFIG_STATIC=y`: one self-contained binary, no shared libraries needed in the initramfs.
   - Disabled `CONFIG_TC`: BusyBox's `tc` no longer compiles against new kernel headers (`TCA_CBQ_*` undeclared, because CBQ was removed from the kernel).
 
4. **Made an initramfs** from BusyBox's `_install/` plus my own `/init`:
```sh
#!/bin/sh
mount -t proc none /proc
mount -t sysfs none /sys
mount -t devtmpfs none /dev
mount -t debugfs none /sys/kernel/debug
echo "Booted $(uname -r) in $(cut -d' ' -f1 /proc/uptime)s"
exec setsid cttyhack sh
```
   Packed with `find . -print0 | cpio --null -o --format=newc | gzip -9`.
 
5. **Wrapped everything in scripts** (`scripts/build-kernel.sh`, `build-initramfs.sh`, `run.sh`):
```bash
./scripts/build-kernel.sh && ./scripts/build-initramfs.sh && ./scripts/run.sh
```
 
## Things I learned
 
- **What the initramfs is for:** a small temporary root filesystem the kernel unpacks into RAM and runs `/init` from. Here it *is* the whole system; on a real machine it loads drivers to find the real root disk, then hands over with `switch_root`.
- **`/init` runs as PID 1.** If PID 1 exits, the kernel panics with `Attempted to kill init!`. So never type `exit` in that shell; use `poweroff -f` (the `-f` is needed because BusyBox has no full init system to manage shutdown).
- **`setsid cttyhack sh`** gives the shell a real controlling terminal, so Ctrl+C and job control work.
- **QEMU flags that matter:**
  - `-nographic`: the guest's serial console becomes my terminal (`console=ttyS0` on the kernel command line).
  - `-no-reboot` + `panic=1`: on a panic the kernel reboots after 1 s and QEMU quits instead, so a crash doesn't leave QEMU hanging.
  - Exit QEMU from outside: **Ctrl+A, then X**.
- **`kvm_guest.config`** adds the virtio drivers so the guest boots fast under KVM.
 
## Problems I hit
 
| Problem | Cause | Fix |
| --- | --- | --- |
| `git log` printed nothing after a pasted command | zsh doesn't treat `#` as a comment when typing, so the comment became git arguments | Don't paste trailing comments, or `setopt interactivecomments` |
| BusyBox build failed in `networking/tc.c` | New kernel headers removed CBQ | Disable `CONFIG_TC` |
| Kernel panic after typing `exit` | Killed PID 1 | Use `poweroff -f` or Ctrl+A X |
| `git push`: "Repository not found" | Remote pointed at the wrong host alias, and the repo didn't exist yet | `git remote set-url origin git@github.com-per:...`, create the repo on GitHub first |
 
## Setup notes
 
- Two GitHub accounts, separated by SSH host aliases (`github.com-per` = personal). Check with `ssh -T git@github.com-per`.
- Set per-repo identity with `git config user.name / user.email` so commits don't use my work email.
 