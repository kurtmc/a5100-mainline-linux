# How it was found

The order things were worked out in, with the wrong turns, in case it helps with another model.

1. **Ways in.** Sony's cameras run Android 2.3 on Linux 3.0.27. OpenMemories tools give a root shell from update mode and from service mode. Sony's kernel accepts unsigned modules, so a small module can replace the running kernel.
2. **Emulator first.** A QEMU model of the chip boots Sony's real kernel. Every loader change ran there before it ran on the camera.
3. **First start, from update mode.** Mainline came up over a serial console on the first try, with a small USB driver written for it. Buttons and Wi-Fi followed. Wi-Fi needed one more pin (6.2) that only Sony's settings table mentions.
4. **The dark screen.** Every display register could be set exactly as Sony sets it, and the panel stayed dark. The cause was outside the display. In update mode the power chip is told a different state and never powers the panel. No display code can fix that, so the kernel has to start from a normal power-on.
5. **Start from a normal power-on.** Service mode gives a shell on Sony's running system. The kernel is copied to unused memory through `/dev/mem` and a module switches to it. Two traps: a wrong cache command, and a 500 ms watchdog on each core that update mode does not have.
6. **The black picture.** After the switch, about 175 display registers read the same as when Sony's picture was visible, and the screen was still black. What finally showed the difference:
   - copying the camera's memory and running Sony's own per-frame display code on it in an emulator (`tools/ram_dump.py`, `tools/real_frame.py`)
   - sampling a few registers thousands of times a second while Sony's picture was up (`mainline/initramfs/sample.c`)

   One control register went from 2 to 3 and back every 20 ms. A slow snapshot almost never catches that. The picture reader has to be started again for every frame.
7. **The driver.** `mainline/drivers/cxd90014_drm.c` wakes the panel, copies the picture and restarts the reader on the frame interrupt. The interrupt was found by watching the interrupt controller's pending bits from user space while mainline ran.

## Wrong turns worth knowing

- **Blaming the display registers in update mode.** Two fixes failed for the same reason. The power chip should have been checked earlier.
- **Reading many unknown registers at once.** One batch froze the camera. After that, one block at a time with its clock on first.
- **Replaying values read back from set and clear registers.** That switched the display signal off and gave a solid white screen.
- **Judging the screen from a webcam by brightness alone.** A reflection of a person passed the test once. The test now needs white to be brighter than black, several times in a row.
- **Restarting the wrong reader.** There are two that look the same. Only sampling Sony's running system showed which one it uses.
