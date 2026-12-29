# Mainline Linux on the Sony a5100

Linux 7.4 running on a Sony a5100 (ILCE-5100) camera, with its own drivers for the screen, buttons, Wi-Fi and USB.
It loads into the camera's memory over USB from a normal power-on. The camera's flash is not reflashed, and taking the battery out brings Sony's software back.

This is a hardware port in progress, not a replacement for Sony's software. **It shows live view, takes full-size photos (6000x4000) with automatic exposure and white balance, saves them on the memory card, and goes on with live view.** There is no focus and no mechanical shutter yet, and the shortest time is 1/72 s, so photos in daylight come out too bright.

## What works

| Part | State | How it was tested |
|---|---|---|
| Start from Sony's running system | works | repeated on the camera, about 38 s from Sony's software to a Linux prompt |
| 4 processor cores, timers, restart | works | on the camera |
| USB | works | serial console and file transfer, checksums match |
| Screen | works | kernel console at 640x480, 50 frames a second, after a normal start |
| Shutter (half and full), movie, menu, arrows, help, zoom lever | works | each pressed in a fixed order, kernel started from update mode |
| Wi-Fi (Atheros AR6003) | works | joined a network, 13 Mbit/s each way, kernel started from update mode |
| Centre button, playback, wheel, flash button | not yet | they sit behind the power chip |
| Image sensor (Sony IMX210) | live view and full-size photos | 25 pictures a second in colour on the camera's screen after a switch from Sony's software during live view. Photos of 6000x4000 take 0.5 s, and 3 s for the JPEG file while live view goes on. Exposure is automatic, 1/72 s or longer with an electronic shutter. They use register lists from a recording of Sony's software. No focus yet. See `docs/hardware.md` |
| Memory card | works | 128 GB SDXC card with exFAT, photos saved and read back with the same checksums after a power cycle of the card |
| Touch panel | works | taps and swipes in Android on the camera |
| Android 13 (LineageOS 20) | runs, slowly | from files on the memory card, with a camera app that takes full-size photos. No Wi-Fi and no Google apps in it yet. See `docs/android.md` |
| Battery level, sound, HDMI, sleep | not started | |

Everything here was tried on **one camera with firmware 3.10**. Other models use the same chip (CXD90014, "BIONZ X"), but nothing has been tried on them.

## Before you try it

- You can damage your camera. There is no warranty of any kind.
- The kernel only goes into memory, but getting there uses Sony's service mode, and Sony's code for entering it can write a small flag to the settings partition.
- During development the camera reset itself several times and froze once, which needed the battery out. It always came back.
- The camera probably does not charge from USB while it is on. Start with a full battery.
- Don't read or write hardware addresses at random. Reading a block whose clock is off is the likely cause of the freeze. `tools/play.sh` checks scripts against the known rules first.

## Try it

You need a Linux computer with `clang`, `lld`, `llvm`, `make`, `flex`, `bison`, `bc`, `curl`, `git`, `libusb` and either `uv` or Python 3.12.

```sh
tools/setup.sh            # downloads into vendor/, checksums verified, nothing installed
tools/build_all.sh        # ramdisk, kernel, loader
sudo tools/allow_usb.sh   # lets your user talk to the camera until the next reboot
```

On the camera, set *Menu > Setup > USB Connection* to **MTP**. Plug in the USB cable, switch the camera on, then:

```sh
tools/takeover.sh
```

The screen goes dark for a few seconds, then shows the kernel's boot messages. To use the camera from the computer:

```sh
python3 tools/camsh.py run 'uname -a; free'    # run a command
python3 tools/camsh.py push FILE /tmp/FILE     # copy a file over
tools/reload.sh                                # start a newly built kernel without restarting the camera
python3 tools/camsh.py run 'reboot -f'         # back to Sony's software
```

`reboot -f` usually brings Sony's software back in about 10 seconds. Twice, about 20 minutes after power-on, it left the camera switched off instead. The cause is not known. A press of the power switch starts it again.

## What is where

| Path | Contents |
|---|---|
| `mainline/drivers`, `mainline/dts`, `mainline/mach` | the kernel port: screen, graphics chip (not tried on a camera yet), USB, pins, analogue buttons, clocks, device tree. `mainline/apply.sh` adds them to a kernel tree |
| `mainline/nloader` | module that replaces Sony's running kernel after a normal start |
| `mainline/loader` | the same from update mode. The screen and sensor have no power there, so use `nloader` |
| `mainline/reload` | module that replaces one mainline kernel with another |
| `mainline/neon` | runs programs that need NEON on this processor, which has none |
| `mainline/android` | LineageOS 20 on this kernel: how it starts, drawing with the processor, a camera service and app. See `docs/android.md` |
| `mainline/initramfs` | the command prompt and small programs that run on the camera |
| `emulator` | QEMU model of the chip, enough to boot Sony's kernel and rehearse the switch |
| `tools` | build, USB and tracing tools. Each file says what it does at the top |
| `app` | an Android app for Sony's own software that uploads new photos to Google Photos. Tested in an emulator only, with no real Google account |
| `docs/hardware.md` | what is known about the chip and the camera |
| `docs/graphics-chip.md` | how to program the graphics chip: draw lists, registers, instruction set |
| `docs/android.md` | Android on the camera: what works, how it fits together, how to build it |
| `docs/how-it-was-found.md` | how each part was worked out, including the wrong turns |
| `docs/boot-log.txt` | a full boot log from the camera |

`tools/setup.sh trace` also downloads Sony's firmware update and published kernel source, for the tools that study them. `tools/setup.sh emulator` builds the emulator.
Some tracing tools also need files from your own camera: a copy of its settings (`build/part/Backup.bin`) or of its memory (`tools/ram_dump.py`).

## What is not here

Sony's firmware, anything extracted from it, and copies of camera memory. Those are Sony's, or contain private data. The setup script fetches Sony's public files from Sony.

## Thanks

[OpenMemories](https://github.com/ma1co) by ma1co made this possible: `Sony-PMCA-RE` opens the USB service mode and `fwtool.py` unpacks the firmware.
Sony's published GPL kernel source for this model gave many of the addresses.

The work was done with [Claude Code](https://claude.com/claude-code).

## Licence

GPL-2.0, see `LICENSE`. Files with their own licence line follow that line.
This project has no connection with Sony.
