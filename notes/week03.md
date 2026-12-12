# Week 3: Character device driver (`rmemory`)

**Goal:** a character driver backed by a kernel ring buffer, with `ioctl` and a blocking read.
**Result:** `/dev/rmem`, created automatically, with `read`/`write`, two `ioctl` commands, a static userspace test tool, and readers that sleep until data arrives.

## What I built

- **`modules/rmemory/rmemory.c`**: a ring buffer of `rmem_size` bytes (module parameter, default 10) exposed as `/dev/rmem`.
- **`modules/rmemory/rmem_ioctl.h`**: the `ioctl` commands, shared with userspace through a symlink in `initramfs/tools/include/`.
- **`initramfs/tools/ioctl_helper.c`**: a static test tool (`ioctl_helper reset`, `ioctl_helper get_size`), built with CMake by `build-initramfs.sh`.

## Registering a char device (and undoing it)

```c
alloc_chrdev_region(&dev_num, 0, 1, "rmem");   /* get a major/minor */
cdev_init(&cdev, &rmem_ops);                     /* tie it to file_operations */
cdev_add(&cdev, dev_num, 1);                     /* make it live */
class_create("rmem");                            /* /sys/class/rmem */
device_create(class, NULL, dev_num, NULL, "rmem"); /* uevent -> /dev/rmem */
```

- Errors unwind with `goto` labels in **reverse order**, and `exit` tears down in the same reverse order.
- `.owner = THIS_MODULE` pins the module while the file is open, so `rmmod` refuses with "in use".
- `stream_open()` in `open` marks the file as a stream (no seeking, `*pos` unused), which is right for a FIFO.

## `ioctl`

- Commands are built with `_IO(magic, nr)` (no data) and `_IOR(magic, nr, type)` (kernel to user), so the number encodes direction and size.
- Data goes back with `put_user()`; unknown commands return **`-ENOTTY`** (the standard "not supported" for ioctl).
- `.compat_ioctl = compat_ptr_ioctl` lets 32-bit programs use it on a 64-bit kernel.

## The ring buffer

- `head` and `tail` are **free-running `unsigned int` counters**: write at `head % size`, read at `tail % size`.
- Bytes stored = `head - tail`. Unsigned subtraction stays correct even after the counters wrap past 2³², which is why they must be unsigned: signed overflow is undefined behaviour in C.
- Empty: `head == tail`. Full: `head - tail == size`.

## Blocking read

```
lock
while (buffer empty):
    unlock
    O_NONBLOCK?  -> return -EAGAIN
    wait_event_interruptible(read_wq, head != tail)  -> signal? return -ERESTARTSYS
    lock again
copy min(requested, available) bytes, in two pieces if they wrap
unlock
```

- **Never sleep holding the mutex**, or `write` could never get the lock to add data: both sides wait forever.
- **`while`, not `if`:** `wake_up_interruptible` wakes *every* sleeping reader. The first takes the data; the rest must find the buffer empty and sleep again.
- **`-ERESTARTSYS`** means a signal interrupted the sleep; the kernel restarts the call or returns `EINTR`. That's what makes Ctrl+C work on a blocked `cat`.
- `write` calls `wake_up_interruptible()` **after** unlocking, and only when it actually wrote.
- Because `write` adds one byte per call and wakes everyone each time, two blocked readers split `echo hello` between them character by character. That's correct for a shared FIFO.

## Bugs I hit and fixed

| Bug | Why it was wrong | Fix |
| --- | --- | --- |
| `read`/`write` with length 0 still copied 1 byte | Touched a user buffer of size 0 | `if (!s) return 0;` |
| Multi-byte `read` copied past the end of the buffer when data wrapped | Assumed the bytes were contiguous. With size 10, `head=13`, `tail=3`, reading 10 copied positions 3–12, leaking 3 bytes of neighbouring **kernel heap memory** to userspace | Copy in two pieces: `tail` to the end, then from the start |
| `ssize_t size = ...` right after a `case` label | Not valid before C23; only compiled because GCC is lenient | Braces around the case |
| `head`/`tail` were `int` | Signed overflow is undefined | `unsigned int` |
| Log lines without `\n` | Next message joins the same line | Add `\n` |

Reproducing the wrap bug (before the fix):
```
insmod /root/rmemory.ko rmem_size=4
printf abcd > /dev/rmem
dd if=/dev/rmem bs=2 count=1      # "ab"
printf ef > /dev/rmem
dd if=/dev/rmem bs=4 count=1      # expected "cdef"; got "cd" + 2 junk bytes
```
A KASAN kernel (week 4) would report this as `slab-out-of-bounds` in `copy_to_user`.

## Tests

```
insmod /root/rmemory.ko
cat /dev/rmem &          # blocks instead of exiting
cat /dev/rmem &
echo hello > /dev/rmem   # split between the two readers
kill %1 %2
```
- Ctrl+C on a blocked `cat`: exits at once, nothing in `dmesg`.
- `rmmod rmemory` while a `cat` is blocked: refused, module in use.

## Still to do

- Multi-byte `write` with the same two-piece copy (also cuts the number of wakeups).
- `READ_ONCE(head) != READ_ONCE(tail)` in the wait condition, since it's read without the lock (KCSAN would flag it).
- `mutex_lock_interruptible` in `write` and `ioctl`, to match `read`.
- Optional: block `write` when full, with a second wait queue woken by `read`.
