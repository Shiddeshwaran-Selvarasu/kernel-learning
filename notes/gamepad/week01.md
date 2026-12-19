# Gamepad week 1: Learning the protocol

**Goal:** know exactly what the controller sends and accepts before writing a driver.
**Result:** full input report map, rumble format confirmed, several clone-specific quirks found, the controller passed through to the QEMU test kernel, and a static `evtest` in the initramfs. Week 1 done.

## The device: EvoFox Z Stealth (wireless receiver)

The receiver changes identity as the controller pairs:

```
1a34:f517  Receiver Update   unpaired: vendor HID, likely the firmware-update channel
045e:028e  Controller        ~30 ms: claims to be a genuine Microsoft Xbox 360 pad
413d:2131  Controller        stays: the real working device
```
- My guess: the clone tries the Microsoft identity first (for consoles) and switches when the host doesn't respond like an Xbox. Not confirmed.
- The device number changes on every re-enumeration (also after the controller sleeps), so check `lsusb` before each capture.
- This is why QEMU passthrough should use the **physical port** (`hostbus=3,hostport=2`), not the vendor/product ID.

Full descriptor dump: [`descriptors.txt`](descriptors.txt).

### Interfaces of `413d:2131`

| If | Class | Driver | What it is |
| --- | --- | --- | --- |
| 0 | 255 / `0x5D` / 1 | `xpad` | **The Xbox 360 gamepad.** Interrupt IN `0x81` and OUT `0x01`, 32 bytes. Carries the Xbox 360 vendor descriptor (type `0x21`) like a genuine pad |
| 1 | HID, vendor | `usbhid` | 30-byte report descriptor; probably the receiver's own settings |
| 2 | HID, boot keyboard | `usbhid` | Appears as *Controller Keyboard*, *Consumer Control* (media keys) and *Controller Mouse*: likely a built-in PC mode |

- `xpad` recognises interface 0 by its class/subclass/protocol triple, even with an unknown vendor ID (it shows as **Generic X-Box pad**).
- My driver's ID table should match only interface 0:
  ```c
  { USB_DEVICE_AND_INTERFACE_INFO(0x413d, 0x2131, 0xff, 0x5d, 0x01) },
  ```

## `xpad`'s "magic message" stalls

```
input input25: unable to receive magic message: -32
```
- On open, `xpad` sends a vendor-specific control **read** that some third-party Xbox 360 pads need before they start reporting.
- `-32` = `-EPIPE`: the device **stalled** the request, i.e. doesn't support it. It appeared twice because two programs opened the pad.
- Harmless: `evtest` still shows every button and axis.
- **For my driver:** don't send it, or don't fail if it stalls.

## Capturing with usbmon (text interface)

```bash
sudo modprobe usbmon
sudo cat /sys/kernel/debug/usb/usbmon/3u | grep ':3:010:1'     # bus 3, device 10, endpoint 1
```
- Something must have the pad open (`evtest` or `fftest`), or `xpad` doesn't read it and there's no traffic.
- Line format: `<tag> <time µs> <S|C> <Ii|Io>:<bus>:<dev>:<ep> <status> <length> = <data in 4-byte groups>`
  - `S` submitted, `C` completed; data for input is on `C` lines, for output on `S` lines
  - `Ii` interrupt in, `Io` interrupt out
  - status `-115` (`-EINPROGRESS`) on submit is normal; `0` on completion is success

**The clone streams continuously:** a report about every millisecond (`bInterval 1`), even when nothing changes. A genuine 360 pad only sends on change. To see only changes to the button word (look up the device number first, since it changes on every replug):
```bash
DEV=$(lsusb -d 413d:2131 | awk '{print $4}' | tr -d ':')
sudo cat /sys/kernel/debug/usb/usbmon/3u \
  | awk -v a="Ii:3:$DEV:1" '$3=="C" && $4==a && $7=="=" { if ($8!=last) {print $8; last=$8; fflush()} }'
```
- Keep only `C` lines: the `S` lines have no data, so comparing every line with the one before it never matches and everything prints.
- Match the full `Ii:<bus>:<dev>:1` address, not just the bus. Other devices on bus 3 (and the receiver's own HID interfaces) send short reports like `0100` and `02000000`.
- `$8` is the first data word, `0014XXYY`: `XX` is byte 2, `YY` byte 3. Watching only that word ignores stick noise.
- If nothing prints at all, nothing has the pad open (see below).

### Why there's no traffic unless the pad is open
`xpad_open()` submits the interrupt IN URB and `xpad_close()` kills it, so the controller is only polled while some program holds its `/dev/input/eventX`. The receiver's keyboard and mouse interfaces are polled all the time because the desktop keeps them open.
**For my driver:** start the IN URB in the input device's `open` callback and kill it in `close`, the same way.

## Input report
## Input report (20 bytes), confirmed on this pad

| Byte(s) | Content |
| --- | --- |
| 0, 1 | `00 14`: message type 0, length 20 |
| 2 | bit 0 D-pad up, 1 down, 2 left, 3 right, 4 Start, 5 Back, 6 left stick click, 7 right stick click |
| 3 | bit 0 LB, 1 RB, 2 Guide, 4 A, 5 B, 6 X, 7 Y |
| 4 | Left trigger, `00`–`ff` |
| 5 | Right trigger, `00`–`ff` |
| 6–7 | Left stick X, signed 16-bit little-endian |
| 8–9 | Left stick Y |
| 10–11 | Right stick X |
| 12–13 | Right stick Y |
| 14–19 | Unused (always 0) |

- Sticks: full left = `0x8000` (−32768), full right = `0x7fff` (+32767). **Up is positive** (`0x7fff` fully up). Linux expects down positive, so invert Y in the driver.
- Little-endian: the capture shows `ff7f` for `0x7fff`, `0080` for `0x8000`.
- Stick clicks captured: `00144000` left, `00148000` right.
- Matches the standard Xbox 360 layout exactly.

### Stick noise
- At rest the sticks settle to `0x0000` / `0xffff` (0 and −1): very clean.
- While springing back to centre, a few values up to about `0x0a00` (2560) appear before settling.
- Gamepad mode: a small flat zone (like `xpad`'s 128) is enough.
- Mouse mode: use a dead zone of about 3000–4000 so the cursor doesn't creep during spring-back.

## Rumble (output)

From `fftest` with usbmon on `Io` lines:
```
S Io:3:010:1 -115:8 8 = 00080060 00000000    effect 4 (strong) on
S Io:3:010:1 -115:8 8 = 00080000 00000000    off ~5.2 s later
S Io:3:010:1 -115:8 8 = 00080000 90000000    effect 5 (weak) on
S Io:3:010:1 -115:8 8 = 00080000 00000000    off
```
- Format confirmed: `00 08 00 <big motor> <small motor> 00 00 00`.
- The values: fftest asks for strong `0x8000` and weak `0xC000` at 75% gain, so `0x6000` and `0x9000`; `xpad` sends the top byte (motors take 0–255).
- So effect 5 really was stronger (`0x90` vs `0x60`); it also felt higher-pitched because the small motor spins fast.
- `S` to `C` takes about 7 ms, matching the OUT endpoint's `bInterval 8`.

### What `fftest` showed about force feedback
- Supported: **Rumble, Periodic (sine, square, triangle), Gain**; 16 simultaneous effects.
- The pad only has two motors. `xpad` uses the kernel's `ff-memless` helper (`input_ff_create_memless`), which turns periodic effects and gain into rumble strengths in software. My driver gets that by implementing one callback: set big and small motor strength.
- Constant, Spring and Damper fail with "Invalid argument": they need hardware that pushes back, like a force-feedback wheel. Correct behaviour.
- Effect 1 (constant) never played; the vibration I felt then was effect 0 (sine), which runs for about 20 s.

## What the driver will need (from this week)

- Match interface 0 only; ignore interfaces 1 and 2.
- Don't depend on the magic message.
- Handle about 1,000 reports per second. Keep the completion callback short; the input layer drops unchanged values, so reporting every field each time is fine.
- Invert Y on both sticks.
- Keep the mouse-mode timer even though this clone streams continuously: a pad that only sends on change would otherwise stop the cursor.

## Why `xpad` drives it: two tables

`drivers/input/joystick/xpad.c` has two lists, and `413d:2131` is in only one of them:
- **`xpad_table[]`** (the `usb_device_id` table the USB core matches against) has `XPAD_XBOX360_VENDOR(0x413d)` (line 586). That matches **any** `413d` product whose interface is `ff/5d/01`, so the driver binds.
- **`xpad_device[]`** (per-model names, mappings and quirks) lists only `413d:2104` (Black Shark, line 421). No entry for `2131`, so it falls back to the defaults and the name **"Generic X-Box pad"**.
- Possible small upstream patch later: add a `413d:2131` line to `xpad_device[]` with the real name.

## The test kernel

Config checked with `scripts/config -s`:
```
USB_XHCI_HCD=y     QEMU's qemu-xhci controller
INPUT_EVDEV=y      /dev/input/eventX for evtest
JOYSTICK_XPAD=n    so nothing claims interface 0 and xpad-m can
INPUT_FF_MEMLESS=y needed for rumble later
```

## QEMU passthrough

`run.sh` with `PAD=1` adds (override with `PAD_BUS` / `PAD_PORT`):
```
-device qemu-xhci -device usb-host,hostbus=3,hostport=2
```
- By **physical port**, not ID: the receiver goes `1a34:f517` to `045e:028e` to `413d:2131`, and a port match follows it through all three.
- The receiver must be in **that** port. In the QEMU monitor (Ctrl+A C), `info usbhost` shows the host devices with bus and port, and `info usb` shows what the guest has.
- `libusb_release_interface: -4 [NO_DEVICE]` when the receiver re-enumerates is harmless.

### udev rule (so QEMU doesn't need sudo)
`/etc/udev/rules.d/70-gamepad-qemu.rules`:
```
SUBSYSTEM=="usb", ATTR{idVendor}=="413d", ATTR{idProduct}=="2131", MODE="0666"
SUBSYSTEM=="usb", ATTR{idVendor}=="1a34", ATTR{idProduct}=="f517", MODE="0666"
SUBSYSTEM=="usb", ATTR{idVendor}=="045e", ATTR{idProduct}=="028e", MODE="0666"
```
```bash
sudo udevadm control --reload && sudo udevadm trigger    # then replug
ls -l /dev/bus/usb/003/   # should be crw-rw-rw-
```
- My first version also had `ENV{DEVTYPE}=="usb_device"` and the node stayed `crw-rw-r--`. Dropping that condition fixed it.

### What the guest sees
```
lsusb                                  # 413d:2131 listed
ls /sys/bus/usb/devices/1-1:1.0/driver # no such file: nothing bound
cat /sys/bus/usb/devices/1-1:1.0/bInterfaceClass   # ff
```
Interface 0 is free for xpad-m.

## Static `evtest` in the initramfs

```bash
git clone https://gitlab.freedesktop.org/libevdev/evtest.git
cd evtest && gcc -static -O2 -o evtest evtest.c
cp evtest ~/kernel/initramfs/bin/
file ~/kernel/initramfs/bin/evtest     # "statically linked"
```
- It lives in `~/kernel/initramfs/bin` next to BusyBox (not in this repo), and `build-initramfs.sh` packs it with everything else.
- With `JOYSTICK_XPAD=n` the guest has no gamepad event device yet. `evtest` is for testing xpad-m once it registers its input device.

## Wired (USB cable) mode: falls back to HID after ~1 s

Plugged in by cable, the controller first appears as the same `413d:2131` (interface 0 `ff/5d/01`), then disconnects and comes back as a plain HID gamepad:
```
+0.0 s  413d:2131 "Controller"            Xbox 360 mode
+1.2 s  USB disconnect
+1.5 s  0079:181c "EvoFox One Z Stealth"  two HID gamepad interfaces, hid-generic
```
- `0079` is DragonRise, the usual vendor ID of cheap HID pads. The `unknown main item tag 0x0` lines are a sloppy report descriptor on its second interface (harmless).
- **Not caused by xpad:** with xpad unloaded and blacklisted it still switched after the same ~1.2 s. With xpad loaded (magic message, LED command, IN polling) it switched too.
- So the pad waits for something Windows' Xbox driver sends and falls back when it doesn't arrive.
- **Protocol 1 vs 129:** `XPAD_XBOX360_VENDOR()` adds entries for protocol 1 (wired 360 pad) and 129 (Microsoft's Xbox 360 *Wireless Receiver*: 4 pads, presence packets, header before the data). The Z Stealth dongle reports protocol **1**: it pretends to be a wired pad, so xpad-m only needs the protocol 1 entry.

**Decision:** develop xpad-m with the dongle. Wired mode is parked.

**If I come back to it:** capture the cable plug-in on Windows with Wireshark + USBPcap, filter `usb.transfer_type == 0x02`, and find the non-standard control request(s) in the first second (vendor requests, string descriptor `0xEE`, first OUT on EP `0x01`). Sending that from `probe()` should keep it in Xbox mode. Also check for a Home-button mode combo first.

## Done

- [x] Capture the stick-click bits (byte 2, bits 6 and 7)
- [x] Test kernel: `USB_XHCI_HCD` and `INPUT_EVDEV` on, `JOYSTICK_XPAD` off
- [x] QEMU passthrough by port plus a udev rule
- [x] Static `evtest` in the initramfs

Next: milestone 2, the USB skeleton in [xpad-m](https://github.com/Shiddeshwaran-Selvarasu/xpad-m).
