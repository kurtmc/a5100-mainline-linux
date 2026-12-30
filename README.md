# Mainline Linux on the Sony a5100

Linux 7.4 running on a Sony a5100 (ILCE-5100) camera, with its own drivers for the screen, buttons, Wi-Fi and USB.
It loads into the camera's memory over USB from a normal power-on. The camera's flash is not reflashed, and taking the battery out brings Sony's software back.

This is a hardware port in progress, not a replacement for Sony's software. **It runs Android with a camera app that has live view, autofocus, and full-size photos (6000x4000) in modes P, A, S and M with shutter times down to 1/4000 s.** The lens' power zoom works, too. The flash does not yet.

## What works

| Part | State | How it was tested |
|---|---|---|
| Start from Sony's running system | works | repeated on the camera, about 38 s from Sony's software to a Linux prompt |
| 4 processor cores, timers, restart | works | on the camera |
| USB | works | serial console and file transfer, checksums match |
| Screen | works | kernel console at 640x480, 50 frames a second, after a normal start |
| Shutter (half and full), movie, centre, arrows, help, zoom lever | works | each pressed in a fixed order, kernel started from update mode |
| Wi-Fi (Atheros AR6003) | works | joined a network, 13 Mbit/s each way, kernel started from update mode |
| Menu, playback, flash, wheel | all report | each pressed by hand, 10 clicks of the wheel each way, none lost. That showed Menu and centre swapped and the wheel turning the wrong way in Android. Both are fixed in the code, the fix has not run on the camera yet. The flash button only releases a spring and works with the camera off, too. What the chip reports is that the flash is up. They sit behind the power chip, `mainline/drivers/front-cxd90014.c` |
| Image sensor (Sony IMX210) | live view and full-size photos | 25 pictures a second in colour on the camera's screen after a switch from Sony's software during live view. Photos of 6000x4000 take 0.5 s, and 3 s for the JPEG file while live view goes on. Exposure is automatic or by hand. They use register lists from a recording of Sony's software. See `docs/hardware.md` |
| Lens (tried: E PZ 16-50mm F3.5-5.6 OSS) | aperture, focus and power zoom | f/3.5 to f/16 in photos, autofocus in 0.7 to 1.4 s by contrast in the live picture, zoom over the whole range at two speeds. No stabilizer |
| Mechanical shutter | works | light within 5% from 1/160 to 1/2000 s, 1/4000 s is 10 to 26% too bright. The camera uses it up to 8 s, longer times end with the electronic one. From 0.15 s on the power chip asks a question every 50 ms during the exposure and restarts the camera if nobody answers (`mainline/initramfs/shutter.h`) |
| Memory card | works | 128 GB SDXC card with exFAT, photos saved and read back with the same checksums after a power cycle of the card |
| Touch panel | works | taps and swipes in Android on the camera |
| Android 13 (LineageOS 20) | runs | from files on the memory card, with a camera app that takes full-size photos. Wi-Fi finds networks. No Google apps in it yet. See `docs/android.md` |
| Battery level | works | from the power chip, falls in step with use |
| Flash | not yet | the code for charging and firing is there and switched off. At the one try the camera stood still, and the cause is not known |
| Speaker and microphones | work | a tone from the speaker was recorded with the camera's own two microphones, `mainline/drivers/sound-cxd90014.c`. Android's part ran in the emulator only |
| HDMI, sleep | not started | |

Everything here was tried on **one camera with firmware 3.10**. Other models use the same chip (CXD90014, "BIONZ X"), but nothing has been tried on them.

## Before you try it

- You can damage your camera. There is no warranty of any kind.
- The kernel only goes into memory, but getting there uses Sony's service mode, and Sony's code for entering it can write a small flag to the settings partition.
- During development the camera reset itself several times and froze several times, which needed the power switch or the battery out. It always came back. Two freezes came when the lens got its power while the memory card was read a lot. The cause is not known, so the start scripts do one after the other. With the kernel of 31 December it also stopped once right after Android's start, see `docs/android.md`.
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
| `mainline/drivers`, `mainline/dts`, `mainline/mach` | the kernel port: screen, graphics chip, USB, pins, analogue buttons, clocks, device tree. `mainline/apply.sh` adds them to a kernel tree |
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
