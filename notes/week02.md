# Week 2: Kernel modules

**Goal:** write, load and debug out-of-tree modules in my QEMU setup.
**Result:** a hello module with parameters and dynamic debug, plus a deliberate crash decoded back to the exact source line.

## What I did

1. **Hello-world module, built out of tree** against my own 7.4-rc5 tree:
   ```make
   obj-m += hello.o
   KDIR ?= $(HOME)/kernel/linux

   all:
   	$(MAKE) -C $(KDIR) M=$(PWD) modules
   ```
   `-C $(KDIR)` runs the kernel's own build system; `M=$(PWD)` tells it to build my module from this folder. The `.ko` only loads in a kernel built from that tree, so it runs in QEMU, not on Ubuntu's kernel.

2. **Got modules into the guest:** `build-initramfs.sh` copies every `*.ko` from `modules/` into `/root` of the initramfs.

3. **Loaded and unloaded it:** `insmod hello.ko`, `lsmod`, `rmmod hello`, and read the messages with `dmesg`.

4. **Added module parameters:**
   ```c
   static int count = 1;
   module_param(count, int, 0644);    /* writable at runtime */
   static char *name = "world";
   module_param(name, charp, 0444);   /* read-only */
   ```
   ```
   insmod hello.ko count=3 name=Shiddesh
   cat /sys/module/hello/parameters/count
   echo 5 > /sys/module/hello/parameters/count
   ```

5. **Dynamic debug:** enabled `CONFIG_DYNAMIC_DEBUG` and rebuilt the kernel. `pr_debug()` lines are compiled in but off until enabled:
   ```
   insmod hello.ko dyndbg=+p                                    # at load time
   echo 'module hello +p' > /sys/kernel/debug/dynamic_debug/control   # at runtime
   ```

6. **Crashed it on purpose** with a `crash=1` parameter that writes through a NULL pointer, then decoded the oops.

## Things I learned

- **`__init` / `__exit`:** init code is freed after loading; exit code is dropped if the module is built in. `module_init()` / `module_exit()` register them.
- **`MODULE_LICENSE("GPL")`** is required to use GPL-only kernel symbols; without it the kernel is marked tainted.
- **Parameter permissions** (`0644`, `0444`) become the file mode under `/sys/module/<name>/parameters/`. `0` means no sysfs file at all.
- **`pr_info` vs `pr_debug`:** `pr_info` always logs; `pr_debug` is controlled per line by dynamic debug, so debug output can stay in production code and be switched on in the field.
- **An oops is not a panic.** The NULL write killed only the `insmod` process; the kernel kept running. (It becomes a panic only with `panic_on_oops`.) The half-loaded module can't be removed afterwards, so reboot.

## Reading the oops

The key lines:
```
BUG: kernel NULL pointer dereference, address: 0000000000000000
RIP: 0010:hello_init+0xe/0xff0 [hello]
```
- `RIP` is the instruction that faulted: function `hello_init`, offset `0xe`, function size `0xff0`, in module `hello`.
- Decoded on the host with:
  ```bash
  cd ~/kernel/linux
  ./scripts/faddr2line ~/kernel/kernel-learning/modules/hello/hello.ko hello_init+0xe
  # hello_init at .../modules/hello/hello.c:23   <- the NULL write
  ```

### Why `faddr2line` rejected `+0xe/0xff0`

- The oops gets the function **size** from the running kernel's symbol table, which only stores where functions start. It guesses size as "up to the next symbol".
- `hello_init` is `__init`, so it sits alone in the module's init section, which gets a full 4 KB page. With nothing after it, the guess runs to the end of the page: `0x1000 − 0x10 = 0xff0` (the `0x10` is the 16-byte padding stub before every function).
- The `.ko` has the real size: `0x76`. `faddr2line` compares the two to make sure I'm decoding the same build that crashed, and refused.
- Fix: pass the real size (`+0xe/0x76`) or drop it (`+0xe`). Only safe if the `.ko` hasn't been rebuilt since the crash.
- This only happens for `__init` functions and the last function in a section; normal functions show the correct size.