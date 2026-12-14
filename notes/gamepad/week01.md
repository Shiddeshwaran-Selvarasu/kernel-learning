# Gamepad week 1: Learning the protocol

**Goal:** know exactly what the controller sends and accepts before writing a driver.
**Result:** full input report map, rumble format confirmed, and several clone-specific quirks found. QEMU passthrough and the static `evtest` are still to do.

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

**The clone streams continuously:** a report about every millisecond (`bInterval 1`), even when nothing changes. A genuine 360 pad only sends on change. To see only changes:
```bash
sudo cat /sys/kernel/debug/usb/usbmon/3u \
 | grep --line-buffered 'C Ii:3:010:1' \
 | awk '{d=""; for(i=8;i<=NF;i++) d=d" "$i; if(d!=last){print d; fflush(); last=d}}'
```

## Input report (20 bytes), confirmed on this pad

| Byte(s) | Content |
| --- | --- |
| 0, 1 | `00 14`: message type 0, length 20 |
| 2 | bit 0 D-pad up, 1 down, 2 left, 3 right, 4 Start, 5 Back, 6/7 stick clicks (not yet captured) |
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

## Still to do

- [ ] Capture the stick-click bits (byte 2, bits 6 and 7)
- [ ] Test kernel: `USB_XHCI_HCD` and `INPUT_EVDEV` on, `JOYSTICK_XPAD` off
- [ ] QEMU passthrough by port (`-device qemu-xhci -device usb-host,hostbus=3,hostport=2`) plus a udev rule
- [ ] Static `evtest` in the initramfs
