# Week 4: Kernel debugging tools

**Goal:** debug my own driver with gdb, ftrace and KASAN.
**Status so far:** gdb works end to end on `rmemory` (breakpoints in the driver, stepping, inspecting the ring buffer and the syscall registers). ftrace traces the `read()` call path and `rmem_read`'s timing. KASAN/lockdep covered in theory; the hands-on is moved to later.

## What I did

1. **Booted without KASLR** so `vmlinux` addresses match the running kernel:
   ```
   -append "console=ttyS0 panic=1 nokaslr"
   ```
   Without it, `lx-symbols` failed with `Cannot access memory at address 0xffffffff82f47b20`. The kernel was loaded at a random offset (PC was `0xffffffffbc9bc15f`), so every address from `vmlinux` was wrong.

2. **Added a gdb mode to `run.sh`:**
   ```bash
   if [ -n "$GDB" ]; then
     ACCEL="-accel tcg -cpu max -smp 1"   # exact control for gdb
   else
     ACCEL="-enable-kvm -cpu host -smp 2" # fast
   fi
   ```
   `GDB=1 ./run.sh` for debugging, `./run.sh` otherwise. `-s` opens the gdb server on port 1234.

3. **Attached gdb and loaded module symbols:**
   ```gdb
   gdb vmlinux                     # run from ~/kernel/linux
   (gdb) target remote :1234
   (gdb) lx-symbols /home/shiddesh/kernel/kernel-learning/modules
   (gdb) b rmem_ioctl
   (gdb) c
   ```
   `lx-symbols` with no argument only scans the current folder (`~/kernel/linux`), so it reported `no module object found for 'rmemory'`. Pass the module folder.

4. **Hit a breakpoint in my driver** by running `ioctl_helper get_size` in the guest, then stepped through and inspected state.

## Problems and fixes

### insmod oopsed only when gdb + lx-symbols was attached (KVM)
- Symptom: `BUG: unable to handle page fault ... supervisor instruction fetch`, with RIP `ffffc900002459b4`, an address in the stack/vmalloc area. Module init had already printed success.
- Narrowed down one step at a time:
  - no gdb → fine
  - gdb attached, no `lx-symbols` → fine
  - gdb with `lx-symbols` → oops
  - `hbreak` instead of `b` → still oops
- Cause: `lx-symbols` sets its own hidden **software** breakpoint on `do_init_module` (`scripts/gdb/linux/symbols.py`) to catch module loads. Continuing past it means:
  1. restore the original byte
  2. single-step one instruction
  3. write `0xCC` again
  4. continue

  Under KVM that step goes through the real CPU and went wrong. A corrupted instruction left the stack out of step, and `ret` jumped into the stack. My `hbreak` didn't help because the hidden breakpoint is still a software one.
- Fix: use TCG when debugging. QEMU emulates every instruction, so breakpoints and single-step are exact. `-smp 1` also stops a second vCPU from running while gdb is mid-step.

### `b memory_init` never stopped
- The breakpoint resolved to `0xe0`, not `0xffffffffc00000e0`.
- Cause: `lx-symbols` passes real addresses for only some sections (`.text`, `.data`, `.rodata`, `.bss`, ...), not `.init.text` or `.exit.text`. So `__init`/`__exit` functions stay at their offset inside the `.ko`.
- Workarounds:
  - break on normal `.text` functions (`rmem_read`, `rmem_ioctl`)
  - drop `__init` while debugging
  - add `.init.text` and `.exit.text` to the section list in `symbols.py`. That might be worth sending upstream.
- Earlier, a module that was already loaded when I ran `lx-symbols` also showed this. Set breakpoints before `insmod`, as pending (`y`).

### Guest shell freezes while gdb has control
Expected behaviour: the gdbstub pauses the whole VM, including the serial console. Type `c` in gdb before typing in the guest.

## gdb cheat sheet (coming from the VS Code debugger)

| VS Code | gdb |
|---|---|
| Source view | `layout src` / `Ctrl-x a` |
| Continue / Step over / Into / Out | `c` / `n` / `s` / `finish` |
| Call stack | `bt`, `frame N` |
| Variables | `info locals`, `info args` |
| Hover / Watch | `p head`, `p/x cmd`, `display head - tail` |
| Breakpoints | `b file.c:LINE`, `b fn if cond`, `info b`, `delete N` |
| Data breakpoint | `watch tail` |

- `p *ring_buffer@rmem_size` dumps the whole buffer. `@` turns a pointer into an array of N items.
- `hbreak` uses one of the CPU's 4 debug registers and never writes to memory. `b` writes `0xCC` (`int3`) into the code.

## Reading a backtrace across the syscall boundary

```
#0 rmem_ioctl          rmemory.c:94
#1 vfs_ioctl           fs/ioctl.c:52
#2 __do_sys_ioctl
#4 __x64_sys_ioctl
#6 do_syscall_64       (regs=..., nr=16)
#7 entry_SYSCALL_64    entry_64.S
#8.. ?? ()             <- junk
```

- Frames below `entry_SYSCALL_64` are junk. On a syscall the CPU switches to the kernel stack, and the entry code saves the user registers in a `struct pt_regs`. gdb doesn't know that layout and keeps unwinding through it as if it were normal frames.
- The real user-side context is in `pt_regs`:
  ```gdb
  (gdb) frame 6
  (gdb) p/x *regs
  ```
- What my dump showed:
  - `orig_ax = 0x10`: syscall 16, `ioctl`
  - `di = 3` (fd), `si = 0x80047302` (cmd), `dx = 0x7ffc...` (pointer to the user `int`). Syscall arguments go in `rdi, rsi, rdx, r10, r8, r9`. The fourth is `r10`, not `rcx`.
  - `ip = cx = 0x426cdd`: the `syscall` instruction saves the return RIP in `rcx`
  - `flags = r11 = 0x246`: it saves RFLAGS in `r11`
  - `ax = 0xffffffffffffffda` = `-ENOSYS`: set before dispatch, and overwritten by the real return value
- Decoding `cmd = 0x80047302`:
  - direction `2` = `_IOR`
  - size `4` = `sizeof(int)`
  - type `0x73` = `'s'`
  - number `2`

  So it's `_IOR('s', 2, int)`: `CMD_GET_SIZE`.
- `add-symbol-file .../ioctl_helper` names user addresses (the binary is static and not PIE, so addresses are fixed). It needs `-DCMAKE_BUILD_TYPE=Debug` for line info; I haven't done that yet.

## ftrace

### What it is
- The kernel's built-in tracer. With `CONFIG_FUNCTION_TRACER`, the compiler puts a small hook at the start of every kernel function.
- While tracing is off, the hooks are patched to no-ops (dynamic ftrace), so they cost almost nothing. Turning tracing on patches the selected hooks to record calls into an in-memory buffer.
- It's controlled entirely by reading and writing files in **tracefs**: plain `echo` and `cat` are enough, which suits the BusyBox VM.
- Unlike gdb, it never stops the kernel. It records what happened while everything keeps running.

### Setup
```bash
scripts/config -e FTRACE -e FUNCTION_TRACER -e FUNCTION_GRAPH_TRACER -e DYNAMIC_FTRACE
make olddefconfig && make -j$(nproc)
```
And in `initramfs/init`:
```sh
mount -t tracefs none /sys/kernel/tracing
```

### The files I used (in `/sys/kernel/tracing/`)

| File | What it does |
| --- | --- |
| `available_tracers` | Tracers I can pick: `function`, `function_graph`, `nop` (off) |
| `current_tracer` | Write a tracer name to choose it |
| `tracing_on` | `1` records, `0` pauses |
| `trace` | Read to see what was recorded; write empty to clear |
| `trace_pipe` | Same, but live; blocks until Ctrl+C |
| `set_ftrace_filter` | Only trace matching functions, e.g. `rmem_*` |
| `set_graph_function` | `function_graph`: trace this function and everything it calls |
| `options/func_stack_trace` | `function`: also print the call stack for each hit |
| `events/` | Ready-made trace points, e.g. `sched/sched_switch` |

### Call path from `read()` into my driver (`function` + stack trace)
```sh
cd /sys/kernel/tracing
echo 0 > tracing_on; echo > trace
echo rmem_read > set_ftrace_filter
echo function > current_tracer
echo 1 > options/func_stack_trace
echo 1 > tracing_on
echo hi > /dev/rmem; dd if=/dev/rmem bs=2 count=1
echo 0 > tracing_on; cat trace
```
- Each hit on `rmem_read` prints the stack under it: `entry_SYSCALL_64` → `do_syscall_64` → the `read` syscall → `ksys_read` → `vfs_read` → `rmem_read`.
- Same shape as the gdb backtrace for `ioctl` above, but for `read`, and without stopping anything: the VFS calls my `.read` through `file_operations`.

### What `rmem_read` calls and how long it takes (`function_graph`)
```sh
echo 0 > options/func_stack_trace
echo > set_ftrace_filter
echo rmem_read > set_graph_function
echo function_graph > current_tracer
echo > trace; echo 1 > tracing_on
echo hello > /dev/rmem; dd if=/dev/rmem bs=5 count=1
echo 0 > tracing_on; cat trace
```
My output:
```
# CPU  DURATION                  FUNCTION CALLS
 0)               |  rmem_read [rmemory]() {
 0)   0.341 us    |    mutex_lock_interruptible();
 0)   0.230 us    |    mutex_unlock();
 0)   2.685 us    |  }
```
- `0)` is the CPU. `[rmemory]` marks a function from my module.
- A time on a line is that call's duration. The time on the closing `}` is the total, including everything inside.
- The lock wasn't contended, so `mutex_lock_interruptible` is one line with no calls inside it: 0.34 µs.
- **`copy_to_user` doesn't appear.** On x86 it's inlined: the compiler pastes its code into `rmem_read`, and the copy is a single `rep movsb` instruction. There's no function call for ftrace to hook, so its time is part of `rmem_read`'s own 2.7 µs. A missing function in a trace is usually inlined or marked `notrace`.

Long durations get a marker before the time:

| Marker | Longer than |
| --- | --- |
| `+` | 10 µs |
| `!` | 100 µs |
| `#` | 1 ms |
| `*` | 10 ms |
| `@` | 100 ms |
| `$` | 1 s |

### Gotchas
- **`dd` printed `lo` then `he`** instead of `hello`: `lo\n` was left in the buffer from an earlier test, and `dd` read the first 5 bytes, `l o \n h e`. Correct FIFO behaviour. Run `/root/ioctl_helper reset` before each experiment.
- **Load the module before writing its functions to `set_ftrace_filter`.** Functions from a module that isn't loaded don't exist yet, and the write fails with "Invalid argument".

### Resetting between experiments
```sh
echo 0 > tracing_on
echo nop > current_tracer
echo > set_ftrace_filter
echo > set_graph_function
echo 0 > options/func_stack_trace
echo 0 > events/enable
echo > trace
```

## KASAN and lockdep (theory; hands-on moved to later)

### KASAN is ASan for the kernel
KASAN = **Kernel AddressSanitizer**: the same design and compiler support as the ASan I've used on user programs (`-fsanitize=kernel-address` instead of `-fsanitize=address`).

How both work:
1. **Shadow memory.** One shadow byte per 8 bytes of memory:
   - `0`: all 8 bytes valid
   - `1`–`7`: only the first N bytes valid
   - negative: none valid; the value says why (redzone, freed, ...)
2. **A compiler check before every load and store:** look up the shadow byte at `(addr >> 3) + offset`; report if the access isn't allowed.
3. **The allocator cooperates:**
   - **redzones** (poisoned bytes) around each allocation catch out-of-bounds access
   - freed memory is **poisoned and quarantined** before reuse, which catches use-after-free

### What's different in the kernel

| | ASan (user space) | KASAN (kernel) |
| --- | --- | --- |
| Shadow | Mapped by the runtime library | Fixed region of the kernel address space, 1/8 of memory |
| Allocators watched | `malloc`/`free` | slab (`kmalloc`/`kfree`), page allocator, `vmalloc` (with `KASAN_VMALLOC`), stack, globals |
| User copies | n/a | `copy_to_user`, `copy_from_user`, `memcpy` checked explicitly |
| On a bug | Program aborts | Report, kernel tainted, **keeps running** (unless set to panic) |
| Enable | Compiler flag | `CONFIG_KASAN=y`, rebuild the kernel |

Modes:
- **Generic:** software only, any architecture, the only option on x86, about 2–3× slower
- **Software tag-based:** arm64, a tag in the pointer's top byte
- **Hardware tag-based:** arm64 MTE, the CPU checks tags; low enough overhead for some production use

### What a report gives you
For my week 3 wrap-around `read` bug, KASAN would have reported roughly:
```
BUG: KASAN: slab-out-of-bounds in rmem_read [rmemory]
Read of size 3 at addr ... by task dd/...
Call Trace: ... rmem_read ... vfs_read ... ksys_read ...
Allocated by task 1: ... memory_init [rmemory]
The buggy address is located 0 bytes to the right of
 allocated 10-byte region
```
- Bug type, exact function and line, access size, the accessing stack, **where the memory was allocated** (and, for use-after-free, where it was **freed**).
- `kzalloc(10)` really comes from a 16-byte slab bucket, so without KASAN reading bytes 10–15 crashes nothing. KASAN poisons from the exact requested size, so it still catches it.

### The sanitizer family

| Bug type | User space | Kernel |
| --- | --- | --- |
| Out-of-bounds, use-after-free, double free | ASan | **KASAN** |
| Uninitialised reads | MSan | KMSAN |
| Data races | TSan | KCSAN |
| Leaks | LSan | kmemleak |
| Undefined behaviour | UBSan | UBSAN |
| Deadlocks, bad lock usage | Helgrind | **lockdep** |

### lockdep
- Doesn't check memory. At runtime it records **which lock is taken while another is held** and builds a graph of those orderings.
- If it sees A-then-B somewhere and B-then-A elsewhere, it warns `possible circular locking dependency detected`, even if the deadlock never actually happened in that run.
- Also catches sleeping while holding a spinlock, and locks used both in and out of interrupt context without disabling interrupts.
- Enable with `CONFIG_PROVE_LOCKING`.

### Hands-on, for later
```bash
scripts/config -e KASAN -e KASAN_GENERIC -e KASAN_INLINE -e PROVE_LOCKING
make olddefconfig && make -j$(nproc)
```
Then rerun the old wrap-around sequence from `week03.md` (`rmem_size=4`, write 4, read 2, write 2, read 4) on the pre-fix `rmem_read` to see a real report.

**Reading:** the KASAN docs (https://docs.kernel.org/dev-tools/kasan.html: Usage, Error reports, Implementation details), the KCSAN/KMSAN/UBSAN/kmemleak pages in the same `dev-tools` section, lockdep's "Runtime locking correctness validator", and the ASan paper (Serebryany et al., USENIX ATC 2012).

## Things I learned

- **KVM vs TCG:**
  - KVM runs guest code on the real CPU: fast, but gdb has to go through hardware debug features.
  - TCG translates every instruction in software: about 10–50× slower, but exact control.
  - KVM for running, TCG for debugging.
- **`-s` vs `-S`:**
  - `-s` opens the gdb server on `:1234`.
  - `-S` freezes the CPU before the first instruction until gdb says `c`.
  - Use `-s -S` with `hbreak start_kernel` to debug early boot. Software breakpoints get overwritten when the kernel unpacks itself.
- **`__init` code is freed after init**, so you can only break in it while the module is loading.
- **Can't use gdb to stop the host's own kernel.** gdb runs on that kernel, so a breakpoint would freeze gdb too. Options on the host:
  - read-only inspection: `gdb vmlinux /proc/kcore`, or drgn
  - tracing that never stops anything: bpftrace, kprobes, ftrace
  - real stepping: kgdb from a second machine. QEMU + gdbstub is the same idea, with QEMU as the second machine.
- **Long gdb pauses** can cause soft-lockup or RCU stall warnings after continuing, because the guest clock jumped. They're harmless.

## Still to do this week

- [ ] Weekday reading: KASAN and lockdep docs (pointers in the KASAN section)
- [x] ftrace: call path from the `read()` syscall into `rmem_read`, and `function_graph` timing
- [ ] ftrace: trace a read that sleeps (`schedule()` inside `rmem_read`, with a `$` marker), and `events/sched/sched_switch` + `sched_wakeup` to watch `cat` sleep and get woken by `write`
- [ ] Later (moved to the year-end buffer week): rebuild with KASAN and lockdep; plant a use-after-free and a lock-order bug, and read the reports
