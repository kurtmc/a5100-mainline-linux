# a5100 hardware notes

Addresses are physical. "Measured" means seen on a camera, "traced" means read from Sony's code or run in an emulator, "inferred" means it fits but is not proven.

## Main chip and memory

- Sony CXD90014, 4x Cortex-A5. RAM starts at 0x80000000, GIC at 0xf8001000, L2 cache controller (PL310) at 0xf8002000.
- Sony runs Linux 3.0.27 on it with a real-time system ("LIRO") inside. The camera program is `av-cam.bin`, position-independent Thumb-2.
- After a normal start Sony's Linux uses 0x80000000-0x8fffffff and 0x9c000000-0xbfffffff. The camera program owns 0x82d90000-0x84141000 and 0x8e680000-0x90000000. 0x90f00000-0x912fffff was unused.
- A normal start turns on two kinds of watchdog, 500 ms each (`wdt.c` in Sony's kernel). Every core has its own (0xf8000620). A second one watches the whole camera (0xf2402000), and only core 0 feeds it, from its timer tick. All must be fed or stopped during the switch.
- Sony's kernel log at 0x834e0000 (128 KB) survives restarts. It shows how far a failed switch got.
- Writing the L2 controller's offset 0x77c throws away unsaved data. 0x7fc saves it first. On a running system the first one resets the camera.
- Measured (`tools/memory_speed.c`): an instruction takes 2.0 ns. An access that depends on the one before takes 6 ns in the first-level cache, 42 to 52 ns in the second-level cache and 190 to 300 ns in memory.
- Restart: write 0x11 to 0xf2915044.

## Clocks and pins

- Clock block 0xf2a30000. Each register has a value word, a set word at +4 and a clear word at +8.
- SD slots: 0x70 bits 0-3 for the memory card, bits 8-11 for Wi-Fi. Serial port 1 (screen): 0x30 bit 25 and 0xb0 bit 12.
- Pin banks at 0xf2910000 + 0x100 x bank: direction +0x00, input +0x10, input enable +0x20, function +0x30 (1 = plain pin, 0 = built-in function), output +0x40. Set and clear words as above.

| Pin | Use |
|---|---|
| 0.1 / 0.13 | shutter half / full, active low |
| 10.10 | movie button, active low |
| 1.2 | screen serial select |
| 1.3 | sound chip select, on the same serial port |
| 1.4 | Wi-Fi chip reset |
| 6.2 | Wi-Fi power. Without it the chip answers but never becomes ready |
| 2.5, 10.6 | SD card power: 2.5 on, wait, then 10.6. Off in the other order |
| 0.6 | use unknown, do not drive |
| 3.20 | flash unit. **Do not drive** |
| 5.4, 0.5 | lens link: high while the camera (5.4) or the lens (0.5) talks. Only `lens.h` drives 5.4 |
| 5.14, 0.12, 3.17, 0.16 | power chip: select, its request line, and two lines of the shutter (`shutter.h`) |

## Buttons

Most buttons are resistor ladders on converter 1 (0xf2407000), channels 0, 1 and 3. The values are in the device tree.
The shutter button (half and full) and the movie button are pins. `ilce5100-keys.c` reads them every 4 ms from a timer interrupt: two equal looks make a press, ten a release.
Menu, playback, the switch of the raised flash and the battery level come from the power chip, `front-cxd90014.c`. The wheel is a counter of the main chip at 0xf2404000 +0x14, 4 counts for each click, upwards when it turns clockwise. All of this was pressed and turned by hand on 30 December 2026, 10 clicks each way without a lost one. The flash button is mechanical: the flash pops up with the camera off, too. The bit says that the flash is up. It was on for 4 s until the flash was pushed down, the other buttons for about 0.4 s.

## Touch panel

Read from Sony's programs, not yet tried by us on a camera (29 Dec 2026).

- An I2C chip with the 7-bit address 0x1b. Its registers look like those of a Synaptics RMI4 chip.
- Reset is pin 5.10, low = reset. The interrupt is pin 0.2, GIC 123.
- After power-on: pin 5.10 high, 150 ms, set bit 0 of register 0x6c, 100 ms, set bit 7 of register 0x37, 20 ms.
- Finger data: 32 bytes from register 0x12. Byte 1 is the state of the chip, bytes 3 and 4 have two bits for each finger (1 = pressed). Finger n starts at byte 5 + 5n: x bits 11:4, y bits 11:4, low four bits of both (x in the low half), widths, pressure. Five fingers, 0 to 1023 in both directions.
- The I2C controller is at 0xf2401000, GIC 199. All registers have 16 bits. Before a write, wait until bit 15 of that register is 0. `mainline/drivers/i2c-cxd90014.c` has the register list.
- Its clock and reset bits: 0xf2a30040 bit 1, 0xf2a30060 bit 17, 0xf2a300b0 bit 3. Which is which is not known.

## Screen

- Display block 0xf3440000, timing 0xf3402000 (frame counter 0xf3402098), panel serial port 0xf2405200.
- 640x480 at 50 frames a second after a normal start. 16 bits a pixel: red, green, blue, opacity, 4 bits each, red in the top bits. 1280 bytes a line.
- **The picture reader at 0xf3441300 works through one picture and stops.** Writing 3 to it starts the next one. This has to happen every frame, or the screen repeats the last line it was given.
- Reader registers: +0x00 control, +0x10 current read address, +0x20 picture address, +0x24 bytes a line, +0x2c lines minus one.
- GIC interrupts 96 and 97 (SPI 64 and 65) pulse for about 60 us at every frame, together with the frame counter.
- The panel needs 8 serial commands to wake up (`mainline/panel-start.txt`), two frames apart. In them, `fd` selects a page and the rest are register and value pairs.
- 0xf3440040/48/50/58 set bits and 0xf3440044/4c/54/5c clear them. Reading gives the current state, so writing back what you read switches things off. Doing that to 0xf344004c turned the panel solid white.
- 0xf3440414 bit 0 selects 32 bits a pixel. 0xf3445538 holds the layer switches.
- The reader at 0xf3441380 looks the same but belongs to the other output.
- **The reader at 0xf3441200 is the camera picture under the menus.** It reads the packed 1024x684 picture that the raw engine makes (step 1 below), not the 640x360 one, and the display scales it. Like the other reader it needs its address (0xf3441220, a full address) and a 3 for every frame. The upper layer must be transparent there, all bits 0. `mainline/initramfs/view.c` does this: live view under mainline, 251 of 251 pictures in 10 seconds with 500 screen frames (measured 28 December 2026 19:01, seen with a webcam).

## Graphics chip

SUGILITE by Digital Media Professionals (DMP), an OpenGL ES 2.0 chip. Its registers have the layout of DMP's PICA200, the chip of the Nintendo 3DS, which [3dbrew](https://www.3dbrew.org/wiki/GPU/External_Registers) describes. All of this comes from Sony's kernel module and libraries, and fills, copies and draws were tried on a camera on 29 Dec 2026. The driver is `mainline/drivers/sugilite`, and `tools/gpu_test.sh` tests it in an emulated machine in which a program plays the chip.

- Registers: 0xf1000000 to 0xf1003fff. Interrupt 76 (44 in the device tree). Memory: physical addresses, with nothing that checks them.
- On: the lowest 4 bits of 0xf28040c4, 0xf28041a8, 0xf28050b8 and 0xf280518c become 6, then 0x15 to 0xf3400080, and after 1 µs 0x10 to 0xf3400280. Off: 0x15 to 0xf3400084, 0x10 to 0xf3400284, and the four get 7. The start-up values of the chip's own registers are in `core_setup()` of the driver.
- 0x0034 says which part has finished: bit 26 fill, bit 30 copy, bit 31 draw. Writing 0 to 0x001c, 0x0c18 or 0x1000 takes the bit away.
- Fill: start and end divided by 8 to 0x0010 and 0x0014, the value to 0x0018, and 0x0f100001 to 0x001c for 2 bytes a pixel, 0x0f100101 for 3, 0x0f100201 for 4. The upper byte says which bytes are written.
- Copy: addresses divided by 4 to 0x0c00 and 0x0c04, two sizes (height << 16 | width) to 0x0c08 and 0x0c0c, the kind to 0x0c10, then 1 to 0x0c18. Kind: bit 0 upside down, bit 1 lines to tiles instead of tiles to lines, bit 3 plain copy with the length in 0x0c20, bits 8 to 10 and 12 to 14 the formats (0 RGBA8, 1 RGB8, 2 RGB565, 3 RGB5A1, 4 RGBA4). A tile has 8x8 pixels in Z order.
- Measured on the camera: 4 MB copied in 3.6 ms, 8 MB filled in 3.2 ms, a picture of 640x368 to tiles in 0.87 ms, and from tiles to lines with 4 bits a colour in 0.67 ms.
- For formats with 2 bytes a pixel, a copy takes red from the highest byte of the word. With two different sizes, the lines of the source are as long as those of the result.
- A job with wrong settings can stop the processors as well. The camera's own watchdog then restarts it after about a minute.
- Draw: the address of a list to 0x1804, the number of its entries to 0x1800. An entry is a word with register << 16 | 0xf000 and a word with the value. Register n is also at 0x1000 + 4n. A list ends with 0x12345678 for register 0x010. Floating point numbers are ordinary 32-bit ones, unlike those of the PICA200, and there is a second program for the pixels. `docs/graphics-chip.md` describes the lists and the instruction set.

## Power chip ("Darwin")

- A separate Cortex-M controller on serial port 3 (0xf2405600), with its own firmware.
- It is told a state at start: 7 = normal, 4 = update mode. In state 4 it never powers the screen (traced), which is why a kernel started from update mode has a dark screen. The sensor is probably the same (inferred).
- States 1 and 3 switch off or restart. **Do not send it anything you have not traced.**
- It also drives the shutter's magnets and the lens' power supply. A photo with the mechanical shutter is a talk of 10 steps with it (`shutter.h`). If the talk breaks off, it resets the main chip after about 29 s and Sony's software starts (measured).
- So a photo whose picture is lost has to finish its talk, with the same pins and messages as a good one (`shutter_finish()`). Nothing was recorded that ends a talk earlier. If the power chip itself is silent or asks for something else, all pins go low, and whether it comes to rest then is not known.

## Lens

- A serial link of its own: port 0xf2001000 (ARM PL011) with an ARM PL080 at 0xf0102000. The messages and the start are described in `lens.h`, `glass.h` has the autofocus.
- **Power zoom** (E PZ 16-50mm, recorded under Sony's software while the lever was moved): part `1e`, the end to go to (`ff ff` long, `00 00` short), then the speed as 16 bits. It goes behind part 04 with every picture, 50 times a second, as long as the lever is held. A light push is 700 (2.7 s from end to end), a full one 1465 (1.4 s). `1e 00 00 00 00` once stops the lens on its way, and at the ends the orders just cease. The focal length in message 05 goes from 16.5 to 48.5 mm. Meanwhile Sony's software asks for a smaller aperture with every picture, because the lens opens less at the long end: 1.3 stops less at 48.5 mm. `tools/live_lens.py` makes such a recording.
- From power to the first answer the 16-50 mm needs about 3 s, because its tube drives out (measured, 12 starts).
- **Two times the whole chip stopped when the lens got its power while the memory card was read a lot**, in about 12 tries. USB stays connected then and nothing answers, not even the watchdog. Without card traffic it has not happened. The cause is not known. Taking care that the port is never touched without its clock did not cure it. On 31 December it was repeated on purpose, without the card and without Android: the fifth time that the supply was cut, everything stopped. It was in the 0.2 s in which the port is parked and the supply goes off. A start of the lens without a cut went well 15 times out of 15. Nothing answered any more, USB neither, no processor reported its neighbour as hung (`CONFIG_BOOTPARAM_HARDLOCKUP_PANIC`), and the watchdog did not come in three minutes. So everything stands still, probably the clocks as well. `mainline/initramfs/lens_try.c` does the two halves, the port and the supply, by themselves.
- The two halves of that step by themselves (`lens_try.c`, 31 December, 18:58), with a lens that did not answer: 97 times the port was opened and parked without any trouble. The supply was cut and came back 40 times. From the 41st cut on it did not come back, seven times in a row (about one cut a second), and then the camera restarted by itself, 10 s after the first of them. So the power chip stops obeying at some point. What started the camera again is not known. Do not repeat this: that many cuts in a row could damage something. It does not show yet which half stops the chip in the other case.
- Sony's kernel serves the interrupts of the camera program itself, inside the interrupt, also when the program is stopped with SIGSTOP: in a recording of 500,000 register writes 24,370 of the program's came while a processor was idle. Three of them touch the lens's port or its DMA: 126, 151 and 174. In live view they come 100, 200 and 100 times a second.
- To put the lens to sleep on Sony's system, right before the takeover (`goodnight.c`), stopped the whole camera at the first try (19:21:41), although the program was stopped and these three interrupts were switched off. The supply was not touched there. Likely, not proved: other parts of Sony's camera program still run in the kernel and use the port, too. `live_takeover.py` only takes it along with GOODNIGHT=FILE.

## Memory card

Works with mainline: a 128 GB SDXC card with exFAT, read and written, files intact after the card was switched off and on. What follows comes from Sony's `mmc_drv.ko` and `mcmn_drv.ko` and the settings store.

- The first Fujitsu SD controller, 0xf0300000, interrupt 186 (SPI). The same kind as the one for Wi-Fi, so mainline's `sdhci_f_sdh30` drives it.
- Power: settings 00f9043d to 00f90440 name pins 2.5 and 10.6, both on when high.
- Base clock: 768 MHz divided by n. n - 1 goes to 0xf2a32130, n / 4 - 1 to 0xf2a32140, 0x3f to 0xf2a32150, then 1 to 0xf2a32030, which reads 0 again when the clock has changed. The clock gate is off meanwhile. The registers for Wi-Fi are 0x30 lower. 0xf2a30010 has a bit for each slot that selects another PLL.
- The controller's power register must name the voltage (0x0f for 3.3 V on), as Sony's driver writes it. With only the "on" bit, which mainline writes when a regulator supplies the card, the bit does not stay set and the first command ends with a line conflict (interrupt status 0x00038000). `mainline/apply.sh` sets `sdhci_set_power_and_bus_voltage` for this. The Wi-Fi slot does not need it, but works with it too.
- Card and lock switch: 0xf2915010 bits 24 and 25.
- Pulls of the card's pins: Sony's software writes 0x2f00 to 0xf2912348 and 0xf2912354 and 0x1000 to 0xf2912344 when it starts.

## Wi-Fi

- Atheros AR6003 hw 2.1.1 (SDIO 0271:0301) on the second Fujitsu SD controller, 0xf0301000. Mainline `ath6kl` and `sdhci_f_sdh30` drive it.
- 0xf2912350 bit 6 must be clear for the pads to work.
- It needs Sony's firmware files from the camera or its update. `tools/wifi_bundle.sh` packs them.
- If the kernel cannot map a transfer for this controller or the card's, the driver copies the data by hand in its interrupt. With a wrong address that is a panic.

## Sound

From Sony's camera program, compared step by step in an emulator (`tools/av_sound.py`). Not tried on a camera yet (30 Dec 2026).

- The audio block is 0xf3420000 to 0xf3423fff. Its clock goes on like this: 0xf28040c8 and 0xf28041ac keep only bit 3, 0x21 to 0xf340214c, clock off once, 0x3c0014 to 0xf3400148 (divider), 1 to 0xf2a20024, then 1, 4, 0x10, 0x100, 0x400 to 0xf3400340 and the same to 0xf3400140. Off: the same five to 0xf3400144 and 0xf3400344, 1 to 0xf2a20028. Its PLL is 0xf2a21000, bit 0 of +4 says that it runs. Do not read 0xf2a20020: Sony's software never does.
- The upper half of what is written to 0xf3400148 is a mask: 0x3c0014 turns bits 2 to 5 into 0x14, and the register then reads 0x114 (read on a camera on 30 Dec 2026). The other registers at +8 in the bank 0xf3400000 work the same way.
- Sony's software was never seen to switch this clock off. It is still on after the takeover, and no caller was found for the code that would do it. So the driver leaves it on if it finds it on, because it is not known whether anything else needs it.
- Rings in memory at 0xf3421000 + 0x400 x n: 0 records, 1 plays, 2 is a second player, 3 is for system sounds. +0x00 address, +0x04 size, +0x0c start, +0x14 position, +0x18 stop address (0xc0000000: never), +0x1c bits 0 and 1 busy, +0x2c execute, +0x30 order (0x7c start, 0x0c stop, 0x55 stop at the address). Physical addresses, 16 bit, stereo, 48 kHz. Sony uses no interrupt and reads the position once a frame.
- 7 in 0xf3420c3c plays through the mixer. While it records it is 0xa (straight from the play ring), with 4 in 0xf3420c30 for the two microphones. 0xf3420c10 gets 0x30001, and 1 a frame later.
- The codec chip has 49 registers that can only be written. It is on the serial port of the screen, with select pin 1.3 and 4 MHz: 44 pairs of 0x80 | register and value in one transfer. At rest: 0 = 40, 3 = 01, 4 = 1e, 5 = 25, 6 = 18, 8 = 10, 0e = 20, 0f = 27, 10 = 25, 12 = 02, the others 0 (all hexadecimal).
- Speaker on, one step a frame: 0 = 60 and 0e = 24, then 1 = 0c, then 4 = 16, then 6 frames of waiting. Off: 4 = 1e and 0e = 20, then 1 = 00 and 0 = 40. Bit 3 of register 4 mutes. Volume is register 0f: 00 04 0d 11 16 1b 1e 1f 20 21 22 23 24 25 26 27.
- Microphones on: 0 = 70, bit 1 of register 1, 8 = 50, 0a = 08, 0e = 28.

## USB

Fujitsu F_USB20HDC at 0xf0210000. The driver here uses plain register transfers, no DMA.

| USB id | Camera state |
|---|---|
| 054c:0994 | off or charging |
| 054c:08e7 | on, MTP |
| 054c:07cd | on, mass storage |
| 054c:0336, 054c:02a9 | service mode |
| 054c:03e2 | update mode |
| 0525:a4a7 | mainline Linux from this project |

## Image sensor

- Sony IMX210. Its driver in the camera program is `Camera::Imager::C_Imager_IMX210`: power-on at file offset 0x18f994, power-off at 0x19038c (firmware 3.10).
- Its control lines are bits in a block at 0xfc029000: level +0x00, direction +0x10, mode +0x20. `tools/av_sensor_pins.py` prints which bit is which.
- **Live view shows 16:9, not all of the photo.** Fitted against a photo of the same scene, it has all of the width and the middle 85% of the height (measured). 570 lines of the sensor's 4000, every sixth one, would be 85.5%, so it is probably the readout. Sony's own live view fills the whole 16:9 screen on this camera, so its aspect ratio setting is probably 16:9 and the mainline kernel inherits that readout. Not tried: a switch from Sony's software set to 3:2.
- Start order in Sony's program: power on, setup (0x19026c), live view mode (0x190e68). Replaying all of it from mainline runs without errors, but that alone brings no picture.

## Live view pictures

`mainline/initramfs/photo.c` is a small camera: live view, and a colour picture of 640x360 saved as a JPEG file for each press of the shutter button or on a timer. Both have been used on the camera, with files saved on the memory card. `liveview_sim.h` is a pretend camera to test it on a PC. Full resolution is not started. `tools/live_takeover.py` switches to mainline while Sony's live view runs, so the sensor and the picture hardware are already set up. Live view only runs with the USB cable out. Nobody has to pull it: `mainline/nloader/unplug.c` calls the function that Sony's USB driver calls when the cable's power goes away (fusb_notify_vbus, 0x401da614 in the normal 3.10 kernel, 0x401781b8 in the update kernel). The driver looks at the power line again only when it changes, when it starts and after sleep. Then `livesnap.c` pulls GPIO 0.1 low for 0.4 s, which is a half press. This works on the camera (run 22, 18:24): live view came up 20 to 30 seconds later with the cable in and nobody near the buttons, and mainline followed. Switching off the USB port of the laptop is not enough: the camera stays on its USB screen (tried).

Measured on the camera, under Sony's software:

- 25 pictures a second. Colour picture 640x360, UYVY, two buffers at 0x93022000 and 0x930ed800. Raw picture 1728x570, compressed, 1152 bytes per line, two buffers at 0x94a28800 and 0x94cd9000.
- The front end is a separate chip at 0xfc000000 on the static memory bus. Sony's class names call it DFE. Event 10 is its error interrupt: Sony's handler (0x188d98) only logs the bits of 0xfc0a0020.
- Its picture unit is at 0xfc010000. 0xfc01ff00 reads as the number of the waiting event, write 1 when it is handled. Event 12 is a 20 ms tick (0xfc080110), event 8 a finished picture, event 0 a sent sensor message.
- 0xfc080108 goes 8, 0x18, 8 with every picture (40 ms), and 0xfc0100fc shows a request for the next picture.

Measured under mainline: clocks, power and the 20 ms tick go on, but no picture starts. 0xfc080108 stays 8. The front end takes requests and keeps waiting for a first picture.

From Sony's code:

- Each picture must be started. 0xfc016fd0 is a table of five address and value pairs that the hardware writes by itself at the next frame sync. Sony fills entries 2 to 4 (0xfc0a2210 = 1 and a pulse on 0xfc02a00c), clears 0xfc080104 bit 4 and sets 0xfc080108 bit 4. After they have fired it clears both again (0x56d732).
- 0xfc0a2210 bit 0 is the start request of the frame timing generator, bit 16 says that it runs. Under Sony it reads 1 for about 50 us, then 0x10000 for about 9 ms of every picture, then 0 (measured at full speed).
- **A start that fires while no capture chain waits jams it.** The register then stays 1 and no later start runs, with or without a sensor restart (measured in two runs, before the switch). Sony arms the start 14 ms before it starts the chain, so stopping its software in between is enough. No code in Sony's program clears the register directly. A restart of the camera does.
- The last frame pulse (sync capture 4 at 0xf3c30030) always comes less than 40 ms before the first tick that nobody handled. So pictures stop within about 20 ms of the switch.
- When nothing is armed, the last picture completes by itself after the software stops, and the 20 ms sync goes on (measured).
- The switch is not the reason. The same table and request, done before the switch with Sony's software stopped, brought no picture either (measured with `mainline/nloader/check.h`).

- A request is 0xfc0100fc bit 0, with the settings bank in bit 4 (0x5c0724). It is not enough by itself, see the next list.

What was missing, from Sony's code run offline on the memory of a camera in live view. Not yet proven on the camera. The run of 13:44 on 28 December 2026 began with a jammed start. In the run of 14:19 the start and the capture chain ran once under this cycle, as under Sony, but the front end took nothing: it reported event 10 at 8.5 ms, and the next start jammed. The first two points of the list were missing in that run. With them (14:39) every logged register matched Sony's picture to within 0.2 ms up to 8.46 ms, and then the same thing happened: 0xfc0a0020 bit 7 comes up every 55 us until the start ends at 8.9 ms, the front end takes nothing, and the next start jams. So Sony's software does one more thing that is not known. Its interrupts 83, 84, 126, 133, 151, 163, 174, 202, 204, 215 and 216 also fire in every picture and the cycle here does not handle them. The run of 15:00 looked for the moment: the loader froze Sony's software for a part of single pictures, always until 9.3 ms, each time 0.5 ms earlier (the code is in commit 7993565). With the freeze from 8.0 down to 5.0 ms all pictures were complete, so nothing after 5.0 ms is needed. With 4.5 ms the picture itself was still taken and event 10 did not come, but the next start jammed. Interrupts 47 and 73, which end a later pass over the picture before, came 0.35 ms late in that picture, so a delayed job of Sony's is the likely reason. So the missing step comes before 4.5 ms. The next test (`swap_test` in `mainline/nloader/check.h`) freezes Sony's software in single pictures and replaces its steps by those of this cycle one after another.

The run of 15:32 did that. The picture was complete when the front end was asked again, when its settings were copied again, and when this cycle did the disarm, the copy and the request alone from 2.1 ms on. It was spoiled, with event 10 at 8.44 ms, when the same was done from 0.32 ms on. **So the disarm, the copy and the request are right, and the missing step lies between 0.32 and 2.1 ms after the start** (measured). In that time Sony's software does three things that the cycle lacked, found by running its code offline:

- The sync interrupt starts a chain of 13 jobs, the same in both halves. Four of them write to hardware: a tone curve of 96 values to 0xf3015300 with 13 values around it, 0xf30317e0, the bits of 0xf3003c28, 0xf3003c2c and 0xf3003c00, then 0xf3c04100 to 0xf3c04108 and 0xf3020b84/88. What these registers do is not known.
- It acknowledges the frame pulse at 0.95 ms (0xf3c30008 = 0x10) and a mark at 1.19 ms (0x20).
- Some of the jobs send messages to three other tasks. One reads analog inputs and the flash shoe, one is probably for the lens, the third is not identified. What these tasks write was not traced.

`picture.h` now does the first two. The run of 16:23 moved the freeze from 2.1 to 0.3 ms in steps, with the writes of the jobs replaced. All pictures were complete down to a freeze at 0.72 ms, and the one with a freeze at 0.49 ms was spoiled in the same way. **So those writes are not enough, and the missing step lies between 0.49 and 0.72 ms after the start** (measured). Interrupt 72 comes at 0.49 ms, but its job (0x4a2084) only writes to memory.

The run of 16:35 took a profile of Sony's software in that time. The loader freezes it about 360 times for a few microseconds, and every held processor records its task, its program counter and the calls on its stack (`mainline/nloader/profile.h`, `tools/live_profile.py`). In the same run a freeze at 0.70 ms gave a complete picture, and one that was due at 0.64 ms spoiled it.

**Between the two, Sony's sync job 0x25468c starts the phase data of the front end** (0x258fb0, seen in 11 of the records from 0.64 to 0.68 ms). That is the phase detect autofocus. Its flag was 0 in the memory snapshot that the offline traces used, so they skipped it. With the flag set, the same code makes these extra writes for every picture, and no others:

| when | register | write |
|---|---|---|
| when it arms the start, half 0 | 0xfc0a2710, 0xfc0a2610, 0xfc0a2310 | bit 0 = 1: three more outputs wait for the start |
| 0.65 ms after the start | 0xfc0982a0 | where a table for the phase detection is in memory |
| | 0xfc098280 | bit 0 = 1: load that table (0xfc098284 bit 0: busy) |
| | 0xfc099110 | bit 0 = 1: start |

Bit 0 and bit 16 of the start registers seem to mean the same as in 0xfc0a2210: waits, and runs. `picture.h` now makes these writes if 0xfc0a2710 showed that phase detection was on, except for the address of the table, which stays as Sony left it. All runs so far were made after a half press of the shutter button, which starts the autofocus. Without it the camera shows the playback screen after the cable is out, and no live view runs.

**The run of 16:50 took a complete picture without Sony's software** (measured): it was stopped 3.3 ms before a start, and `picture.h` did everything after that. The front end took the picture and reported event 8 at 12.3 ms, and the writer finished. The next picture did not come, START stayed 1. Two things were different from Sony's pictures:

- The sensor message that was loaded before the start did not go out. This was a wrong reading, see the run of 17:04.
- Sony starts one more generator for every picture, 0xfc0a1110 bit 0, in the same job that loads the sensor message (0x2551a0). Its messages call it DrvSGC, so it probably drives the sensor. `picture.h` lacked it.

For the next run `picture.h` started that generator, and sent the message by software (0xfc088808 = 1, 0, 1, as in 0x18e37c) if it is still there at 17 ms. The loader also marks both raw picture buffers after it stopped Sony's software, so a raw picture without marks is from this loop.

**The run of 17:04 took pictures in a row under mainline Linux** (measured): 25 pictures in each 4 second test, 80 ms apart, with event 8 for every one. In the first four tests the engine at 0xf3880000 also wrote them to memory, and the raw data shows the scene. Three problems are left:

- Every second picture is missed. START stays 1 in that cycle and the picture comes in the next one. The cause (found in Sony's code and in the log of this run): the drive generator runs for one half of 20 ms, and Sony's software starts it in both halves, at 15.6 ms and at 36.0 ms after the start. `picture.h` started it once.
- The sensor message was loaded only once. 0xfc088300 bit 0 is not a sign from the hardware, as this file said before. Sony's software writes 1 when it loads a message in half 0, and at 15.6 ms in half 1 it clears the 128 data registers, the count in 0xfc08830c and that bit (0x18e308, 0x18e340). `picture.h` waited for the hardware to clear it and so never loaded another one.
- From the fifth test on (`frames mn`, which does not copy the front end's settings) the front end still reported its pictures, but the capture units and the writer reported almost nothing and no new data came. A later `frames m` did not repair it.

`picture.h` now starts the drive in both halves, clears the message like Sony, and begins with a picture only after a half in which the sensor was driven.

**The run of 17:17 took every picture** (measured): 50 of 50 in 2 seconds under mainline Linux, 25 a second, each with event 8, and new raw data in both buffers. But only every second test took pictures at all. The starts of the drive explain it: a test made 101 of them. The sensor gives a picture at every second start and counts on over a rest, so after an odd number the next test asked for pictures in the wrong half. `picture.h` now ends a loop after an even number of starts. If a start waits and no picture comes, it leaves out one start of the drive, which brings the two in step again. Not yet run on the camera.

The run of 16:18 gave nothing. The program that waits for live view took the start of the camera for it. It now also counts interrupt 40, which only comes with pictures.

- At every sync (interrupt 83, 0x186998) Sony's code writes four values to 0xf3c08280 and sets five one-shot timers in the sync unit at 0xf3c30000. A timer is a pair of registers from 0xf3c30110 + 8 n: a mask of outputs, and the time on the 2 MHz counter at 0xf3c300e0. Timers 1, 2 and 3 run out 2.5 ms after the sync, timer 0 after 7.0 and timer 5 after 8.5. Timers 0, 1 and 5 use output 0, which is interrupt 84 (status 0xf3c300f4, acknowledge 0xf3c300fc). Timers 2 and 3 use the outputs 0x20 and 0x400 and have no handler, so they probably drive other hardware directly. The runs up to 15:00 did not set them. The run of 15:17 did, and still failed in the same way at 8.46 ms, so they are not the missing step, or not the only one.
- The front end's settings must be copied into its bank again for every picture, before the request. After event 12 in half 1 Sony's code (0x3a24a0, 0x3a1b68) writes the picture's name and a control word into a block in memory, and a DMA controller copies four blocks: 0x500 bytes to 0xfc09a400 for both banks, then 0x40, 0x350 and 0xa70 bytes to 0xfc010100, 0xfc010140 and 0xfc010490 for bank 0 or 0xfc010f00, 0xfc010f40 and 0xfc011290 for bank 1. The copy commands are at 0x9391b100 and 0x9391b1e0. When the copy is complete, 0x3a1750 sends the request.
- After event 8 Sony's code (0x5c0804) writes 0 to 0xfc0100f4 and clears bit 0 of the request. The hardware does not clear it.
- 0xfc0100f0 is the name of the last picture, the first word of its settings. Sony uses the address of an entry in a ring of 16, 0x537afa00 to 0x537b01f8.
- The capture units must be set up and started again for every picture. The live view task (0x9738) does it: about 550 register writes for the setup and 350 for the start, the last of them being the start bits 0xf3000c10 to 0xf3000410, 0xf3120410 and 0xf3120310. `tools/live_chain.py header` writes them to `mainline/initramfs/chain.h`.
- A second engine at 0xf3880000 takes the picture from the capture chain and writes it to memory. A job of the live view task (0x2d8fb4) sets it up and starts it for every picture with 183 register writes. 0xf38812a0 is the buffer, 0x14a28800 or 0x14cd9000, counted from 0x80000000. Interrupt 40 says that it is done: write 0xf0 to 0xf3881000, then set bit 0 of 0xf3880034.
- The buffer holds 1024x570 pixels, 1024 bytes and a gap of 128 per line, compressed in blocks of 64 bytes. The format is not decoded. What is known (from the data): read as 8-byte words with the high bit first, a unit has a head in its first 128 bits, one stream that grows from the front, one that grows from the back, and zeros between them. The first stream goes from word 0 to word 2, word 1 is a part of its own. A black unit is always fffc13f0d54d4d4f 0000000000380700 8787800000000000 and zeros. The first 14 bits look like seven 2-bit codes that fall as the picture gets brighter. Sony's engines read it in two more passes for every picture (found in Sony's code and in the DMA lists, not tried under mainline):
  1. Vertical correction to 1024x684, by the same engine in 16 strips. About 15 register writes, then DMA channel 0 at 0xf0103100 walks one of two lists, mostly at 0x96190180 and 0x96199980. Sony's software has places for lists every 0x9800 bytes and takes others when live view starts again, seen were also 0x9617d180 and 0x961dc180, each with the one after it. `correct.h` looks for them. Each list entry is source, register, next entry and control word. Interrupt 41 says that it is done. **The result goes to 0x8ec34000 or 0x8ee9c000, and the first list entry reads 0x83f8f780. Both are memory that mainline uses.** The source address of each strip is one word in that memory (0x96191c04 + 0x70 n and 0x9619b404 + 0x70 n, n = 0 to 15). The two lists form a ring. `mainline/initramfs/develop.c` pointed them at raw pictures that mainline took before, so that Sony's live view would make the colour pictures. **That failed on the camera (run 21):** the colour pictures showed the scene of that moment. Sony's software probably builds the lists again for every picture, with the same values. Repeated looks at the memory cannot show that: the lists of the writing engine (0x9617d180 and 0x96186980) also never seemed to change, but Sony's code run offline writes them for every picture. Under mainline nothing writes these lists. **Changing the lists all the time instead of once works (run 23, 18:32).** Sony's live view made colour pictures of two raw pictures that mainline had taken 75 and 6 minutes earlier. Both show the scene of that time, not the scene of the moment, and the two colour buffers were identical to the last bit, which live pictures never are. In about a second the lists were found rebuilt 41 and 111 times.
  2. Scaling to 640x360 by the engine at 0xf30b0000 (0xf30a0000 is a second one like it, idle in live view). 49 register writes start it, interrupt 47 says it is done. Its output goes through a link inside the chip, not to memory: bits 16 and up of 0xf30b1280 are its number.
     For each point it makes, the scaler takes one of its picture: the first at 0xf30b2020 (across) and 0xf30b2024 (down), the next one a step further, 0xf30b2018 and 0xf30b201c, all in 1/4096 of a point. 0xf30b200c and 0xf30b2010 hold 256 / step twice, at most 256. The formulas give Sony's numbers exactly (`tools/closer_test.c`). A smaller step and a later start show a part of the picture larger. On the camera it does that at 2x and 4x, with a start of 0xfff66, much later than any in the recordings.
  3. The unit at 0xf3040000 takes the picture from the link named in 0xf3041200 and writes the colour picture (UYVY) to 0xf3040128, and four smaller copies to the next four registers. Unlike the other units it takes full addresses, not addresses from the start of the RAM. Interrupt 73 says it is done.

  **Each picture on its way between two units needs a link of its own.** Sender and receiver name the same number in bits 16 and up, next to bit 11 (0x800). Known places: 0xf3002400 and 0xf3881200 (raw pictures of the sensor), 0xf3891200 and 0xf3102400 (the development of a photo), 0xf30b1280 and 0xf3041200 (this step). Sony's software hands out free numbers: beside a development on link 1 its live view takes 2, beside one on 5 it takes 6. Here the sensor has 0, the development 1, live view's small picture 2.
  With live view and the development both on link 1 (1 January 2027) every photo had four bands of noise, one for each picture of live view. Nothing reported an error. With all processors busy one development did not end, and the camera stopped during the next photo.

  **All three steps run under mainline (measured, take25, 28 December 2026 18:58).** `mainline/initramfs/colour.c` turned a raw picture into a colour picture in 3.3 + 3.6 ms. For two raw pictures that Sony's live view had developed in the same session, the results were equal to the last byte. What had to be right:
  - DMA channel 0 must keep 0x100c800 in 0xf0103110. Those bits make it wait for the raw engine. With only bit 0 it ran through the whole list at once and only the last of the 16 strips was made.
  - The scaler's start must name the picture's size (0xf30bd028, 0xf30bd02c), and 0xf30b0008 must be 0x715. With 0 there the scaler read the whole picture and its output got lost. 0xf3040124 must be 0. One of these last two, or both, made the difference; they were changed together.
  - Sony's list leads to a buffer in the memory that Linux uses. colour.c replaces those addresses and refuses to start if any is left.
- Memory ports. Sony's code sets up every transfer of these units with one function (0x3a5ddc, it calls the ports AIF) and a port number. Run offline for each number it shows the registers: address at +0x20, size at +0x24, in blocks of 0x80. Ports 0 to 5: 0xf3002200, 6 to 11: 0xf3102200, 12: 0xf3131200, 17 to 20: 0xf3020200, 21 and 22: 0xf3041200, 23 to 26: 0xf3881200, 0xf3881300, 0xf3881280, 0xf3881380 (25 writes the raw picture), 27 to 30 and 31 to 34: the same order at 0xf3891200 and 0xf3981200, 35 and 36: 0xf30a1200, 37 and 38: 0xf30b1200, 39: 0xf31a1200.
- The unit at 0xf3040000 (interrupt 73) reads the colour picture and makes smaller brightness pictures of it, 640, 320, 160 and 80 pixels wide.
- 0xf3002400 reads 0x803 from the setup until the picture starts and 0x802 otherwise (measured).
- The register writes are the same for every picture, apart from the buffer in memory and two buffer addresses inside the chip (0xf30022a0 and 0xf30024a0) that swap. The registers match samples taken under Sony's live view.
- A picture lasts two syncs of 20 ms. 0xf3402028 bit 0 tells which half it is. The start waits for the beginning of half 1. The units must be started in half 0, with bit 16 set in 0xf3120038 and 0xf3000038.

The cycle, in ms after the start fires:

| Time | Step |
|---|---|
| 0 | half 1 begins, the table fires |
| 0.1 | set the timers of the sync unit and make the writes of the sync jobs, in both halves |
| 2.4 | disarm the table |
| 2.5 | copy the settings into the front end's bank |
| 3.1 | request the picture |
| 8.9 | the front end begins to take the picture |
| 12.3 | event 8, picture done: clear the request |
| 15.6 | start the sensor's drive again, clear the sensor message |
| 20 | half 0 begins |
| 21.8 | arm the table |
| 22.5 | set up the capture units, set up and start the engine that writes to memory |
| 36 | start the capture units and the sensor's drive, then load the sensor message |
| 40 | next picture |

`mainline/initramfs/picture.h` is this cycle, with one change: it starts the chain first and arms afterwards, so a late program cannot jam the start. The loader (`mainline/nloader/check.h`) stops Sony's software in the 4 ms when a chain and a start are both ready, and takes over that picture in Sony's order. `frames.c` runs it under mainline and `check.h` runs it before the switch. `frames_sim.h` is a pretend camera that stops at any write that was not traced and at any step in the wrong half, and jams like the real one. Code addresses are file offsets in `av-cam.bin`, firmware 3.10.

## How Sony's software takes a photo

Recorded on the camera on 28 December 2026 with `tools/live_still.py`. A kernel module (`mainline/nloader/trace.c`) makes the pages of the picture hardware read only. Each write then stops in the module, which notes the time, address, value and code address, and does the write. One recording holds the 500,000 writes from 0.2 s before a full press of the shutter button to 3 s after it. `tools/still_log.py` prints them. Reads are not recorded.

Times are in ms after the press, for the first photo. All of this is measured, the meaning of the blocks is inferred.

| Time | Step |
|---|---|
| 10 to 26 | the sensor gets the settings for a full picture, twice, by the same message link as live view |
| 27 | port 0xf3002380 is set to write the picture: 3024 bytes per line, 4024 lines, to 0x97800000 (the next photo goes to 0x98400000) |
| 29 | the port at 0xf3881280 also writes a small picture, 1024x1242, to 0x94fc8200 |
| 113 | the sensor gets the settings for live view again |
| 150 | the raw picture is read through 0xf3102200 once, for a measurement |
| 240, 289, 337 | the picture is developed in three strips. 0xf3102200 reads the raw strip, 0xf3891280 writes the finished one |
| 420 to 675 | sharpening, scaling and JPEG, in columns of 128 pixels |

- The raw picture has 6048x4024 pixels in 12 MB, 4 bits per pixel. 16 pixels are packed in 8 bytes, read with the high bit first. The packing is not decoded, and need not be:
- **The developed picture is not packed.** It is 6000x4000, UYVY, 12000 bytes per line, at 0xa9800000. A copy of that memory was the whole photo, before sharpening. The strips are 2104, 2046 and 1850 pixels wide, and the hardware reads some more at each side.
- With two photos in a row the raw picture and the developed one go to a second place: 0x98400000 and 0xac800000.
- After each photo Sony switches bits 28 and 30 of the clock register 0xf2a300b0 off (0xf2a300b8 = 0x50000000). Live view runs without them.

### The same under mainline

`tools/still_replay.py` makes lists of register writes from a recording, and `mainline/initramfs/still.c` plays them. Measured on the camera on 28 December 2026:

- **Developing gives exactly Sony's result.** Sony's raw picture, played through the develop list under mainline, gave the same 48,000,000 bytes as Sony's software.
- **Mainline takes a full 6000x4000 photo**, without the mechanical shutter. The sensor runs two frames: the electronic front curtain, then the picture.
- The front curtain is a table at 0xfc0a1b90 with the time from one line to the next (minus one clock of 54 MHz), on when 0xfc0a1b80 is 1. Without it the lines stay empty until just before they are read, and the picture is almost black, no matter how long one waits.
- The frame generator at 0xf3120200 has a start mode (Sony's routine at 0x181828): 0xf3120208 = 1 and 0xf3120258 = 0 start at once, 0 and 1 wait for a signal from outside. Sony's curtain uses the second one. Under mainline that signal never comes, and a start that waits blocks all later ones. The source of the signal is not known.
- 0xf3120048 reports the start of a frame and 0xf312004c its end. Sony's curtain ran for 5.0 ms and the picture for 66.8 ms.
- The front end takes one picture for each request. With another full readout before the wanted one the chain got nothing, so that one probably used up the request.
- Sony's analog gain field (the four values from offset 8 in block 0x0001 of the sensor message) works as 4096 / (4096 - value): 0 is ISO 100, 0xe12 is ISO 800.
- Making the JPEG file takes 2.0 to 2.7 s on the four cores, the picture itself 0.48 s with its development.
- **A picture that did not begin** (2 January 2027, the second photo of a quick row): bit 24 of 0xf302042c comes 2.3 ms after the start of the picture's frame, and once it never came. Nothing of ours clears that bit in this time, and the chain was still set up for a picture afterwards (0xf3002400 = 0x803). The photo before was still being developed, and its third strip was set up and started in just these 2.3 ms. That was so in 31 good photos, too, so it is only a guess that it disturbs the start. Sony's software does not touch the development from the end of live view until 2.4 ms after that bit, and since then ours does not either. If it happens again, the line "entry 2788 is late" in the log of `serve` says whether the sensor ran (sensor 10000) or not (sensor 1).

### Light

Measured on the camera on 29 December 2026.

- **Amount of light = time x gain, the same number in live view and in a photo.** Sony's software goes by that too: live view at 1/100 s and gain 5.15, then a photo of 1/160 s at ISO 800. `mainline/initramfs/light.h` has the sums.
- Live view: the shutter value is in the sensor's registers 5 and 6, low byte first. Light falls on each line for 1500 minus this many lines of 13.3 us. The gain is in registers 9 to 16, the same two bytes four times. Sony sends them in a message of its own just before the one that waits for the sync (0xfc088800 = 2: at once, 0: at the next sync).
- Photo: the shutter value has no effect. The time is from the front curtain to the readout of a line. Three things make it adjustable:
  - The curtain must be as slow as the readout, 16 us a line. Then every line gets the same light, 80 ms if the curtain starts at Sony's line.
  - The lower half of 0xfc0a1b84 is the line of the curtain's frame at which it starts. 1250 lines later is 20 ms less light. This works up to line 4175, which leaves 13.8 ms. After the end of the frame it does not start at all.
  - Sony switches the curtain off (0xfc0a1b80 = 0) before the picture frame. Without that it goes on into the picture frame, ahead of the readout.
- **The table at 0xfc0a1b90 holds the clocks per line minus one**, like 0xfc0a1120. With 864 instead of 863 the curtain is one clock a line slower than the readout. Its pulses then move through the readout of a line, and the photo has a thin bright and a thin dark line 229 lines apart, again every 864 lines, about 1% of full brightness at ISO 375.

### White balance

- Red and blue are multiplied, green is not. 256 is 1. Sony writes the gains into its own photos (tags 0x2010 and 0x9408 of the maker note, with a simple substitution cipher), and the same numbers stand in the register writes of that moment.
- Live view has them in unit 0xf3010000, a photo in 0xf3110000, at the same offsets: red at 0x1900 and 0x4900, blue at 0x1908 and 0x4908, red with green above it at 0x4200, green with blue above it at 0x4204. 0x4000 divided by the gain is at 0x1400 and 0x4400 for red, 0x140c and 0x440c for blue.
- `mainline/initramfs/white.h` changes all ten between two pictures. Live view makes the nearly grey parts of its small picture grey, and a photo gets the same gains. In a room with lamps and a window it chose 617 and 538, Sony had 664 and 479 there (29 December 2026).

### Back to live view

- The capture resets the correction half of the raw engine (unit 2 of 0xf3880000, all its registers read 0). `back.ops` switches it on again: 0xf3880004 = 0x202, 0xf3880008 = 0x77f00 and its memory ports.
- **The first correction after that waits for the next frame pulse**, about 1 ms after the next sync, and is done up to 22 ms after its start. The same happens with Sony's software (start at 199.7 ms, done at 221.5 ms).
- 0xf3881008 has the interrupt enable bits of both halves of the engine, 0xf0 for the writer and 0xf000 for the correction. 0xf3881000 shows only what is enabled. So the writer's setup must not clear the other half.
- Sony's software blanks the screen for the 200 ms of a photo. That is not necessary for the picture (measured with the layers on and off, 0xf3440144 bits 0 and 1).

### Memory

- The camera has 1 GB of memory, 0x80000000 to 0xbfffffff. Sony's kernel manages about 200 MB of it, the picture hardware uses much of the rest. Port addresses are counted from 0x80000000, and 0x60000000 there means a link inside the chip.
