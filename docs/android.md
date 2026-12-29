# Android on the a5100

LineageOS 20 (Android 13) runs on the camera, on the mainline kernel of this repository. It lives in files on the memory card. The camera's flash is not touched, and taking the battery out brings Sony's software back.

| Part | State |
|---|---|
| Start | 99 s from the start script to the home screen, measured on the camera |
| Touch, home screen, Settings, Files, Gallery | work |
| Camera app of this repository | live view on the whole screen, autofocus, modes Auto, P, A, S and M, ISO, exposure compensation, focus modes and areas, metering, white balance, self-timer, bracketing, 3:2 and 16:9, 24 or 6 megapixels, JPEG quality, power zoom with the lever at both speeds, focus by touch, and for focusing by hand peaking and a magnifier. 3 to 4 s until a photo is saved, the JPEG file alone takes 2.4 to 3 s with 24 megapixels and 0.9 s with 6 |
| Photo viewer of this repository ("Playback") | works |
| The camera's buttons in the camera app | the shutter button, half and full, was pressed by hand. Menu, arrows, wheel, playback and zoom lever were tested on the camera with presses made by software (`mainline/initramfs/press.c`) |
| Wi-Fi | Android's own settings page finds networks on the camera. Joining one with a password works in the emulator, not tried on the camera yet |
| Google Play services and Google Photos | not on the camera yet. In the emulator Google Photos opens, signing in fails |
| Flash, sound, sleep | not yet |

It is slow. The processor has four 504 MHz cores and no NEON, and a memory access that misses both caches takes 200 to 300 ns (`tools/memory_speed.c`).

The camera's graphics chip draws the apps and puts the windows together (`docs/graphics-chip.md`). Measured on the camera, medians:

| | graphics chip | processor (`a.gpu=off`) |
|---|---|---|
| Flick through Settings, painting a picture | 31 ms | 36 ms |
| Press on a row, painting a picture | 19 ms | 27 ms |
| Start of Gallery, files in memory / from the card | 1.7 to 2.1 s / 2.5 s | 3.0 s / 4.4 s |
| Start of Files | 2.8 to 3.5 s / 3.5 s | 2.5 s / 3.3 s |
| Start of Settings | 3.5 s / 5.6 s | 3.2 s / 5.4 s |

During a slow swipe a new picture comes every 26 ms. The chip is not the limit: the painting thread computes for 19 ms per picture, and the screen shows 50 per second. A start of Settings is 3.4 s of work in the app's main thread, nearly all of it Android's Java code. `cmd package compile -m speed-profile -f com.android.settings` shortens the start from the card to 4.6 s.

## How it fits together

- **Image.** The 32-bit ARM image of [Waydroid](https://waydro.id), made for running Android in a container. `mainline/android/boot.sh` starts it in namespaces of its own, next to a small Alpine system. The images are EROFS files, loop mounted from the card.
- **NEON.** Android 13 needs a processor with NEON, and this one has none. `mainline/neon` emulates it in the kernel, which is slow because each instruction is a trap. `tools/neon_translate.py` translates the image's programs and libraries ahead of time, so that few traps are left. `tools/neon_patch_image.py` does that for a whole image. Where a profile shows that a translated function costs much, it is written anew: `hwui_matrix.cc` has Skia's arithmetic with matrices, 14 to 35 times faster than the translation. The result does not run on a processor that has NEON.
- **Graphics chip.** `mainline/drivers/sugilite` is the kernel driver, `mainline/mesa` the OpenGL ES driver for Mesa. `tools/android_gpu_files.py` packs what Android needs into `gpu.erofs`, and `boot.sh` lays these files over the image if the chip's driver is loaded. `a.gpu=off` starts without it.
- **Screen.** `screen.c` is a display module (HWC2). With the graphics chip, `compose.c` lets the chip put the windows together, in the format of the screen, and the kernel driver shows the result without a copy. Without the chip the processor does it. SurfaceFlinger draws only what the module cannot. `renderengine_cpu.cc` and `hwui_cpu.cc` replace slow parts of Android's own drawing for the processor.
- **Camera.** `mainline/initramfs/serve.c` drives the hardware and shares live view and photos through a folder. `camera/service.cc` is an Android camera service on top of it, so any app that uses Android's camera interface can work with it.
- **Wi-Fi.** `card.sh` loads mainline's `ath6kl` with Sony's firmware from `wifi.erofs` (`tools/android_wifi_files.sh`). Waydroid's image has Android's Wi-Fi system, but not `wpa_supplicant`, so `tools/build_android_wifi.sh` builds Android's. There is no service for the Wi-Fi hardware (HAL). Android then uses the interface that `wifi.interface` names. Networks that need certificates do not work, because this build does not reach Android's key store.
- **Memory.** Linux gets 657 MB. The picture units keep the rest.

`android_fixes.py` corrects a mistake in the image: Waydroid's `libhidlbase.so` lets two threads free the same object, and then all of Android starts again.

## Build and try

Android's images are not in this repository. Download the `waydroid_arm` system (VANILLA) and vendor (MAINLINE) images of LineageOS 20 from [Waydroid's files](https://sourceforge.net/projects/waydroid/files/images/) and unpack them to `vendor/android/img/system.img` and `vendor.img`. The files of the system image also have to be in `vendor/android/tree2`, because our programs are built against its libraries. Then, with what the comments at the top of each script ask for:

```sh
tools/fetch_android_interfaces.sh
tools/build_android_files.sh
.venv/bin/python tools/neon_patch_image.py vendor/android/img/system.img build/android/img/system.img
.venv/bin/python tools/neon_patch_image.py vendor/android/img/vendor.img build/android/img/vendor.img /vendor
tools/android_card.sh build
.venv/bin/python tools/android_gpu_files.py LIBRARIES build/android/card/gpu.erofs   # LIBRARIES: Mesa's, see mainline/mesa/README.md
tools/android_card.sh try NAME 760          # in an emulated machine, without a camera
```

On the camera, with a memory card (exFAT) in it:

```sh
tools/build_android_kernel.sh camera && tools/build_reload.sh k-camera
.venv/bin/python tools/live_takeover.py 43200 now stay   # the switch happens during live view
.venv/bin/python tools/android_camera.py kernel          # the kernel with what Android needs
.venv/bin/python tools/android_camera.py gpu             # the driver of the graphics chip
.venv/bin/python tools/android_camera.py files           # onto the card, into a folder ANDROID
.venv/bin/python tools/android_camera.py data            # once: an empty data disk. It replaces an older one
.venv/bin/python tools/android_camera.py start
.venv/bin/python tools/android_camera.py stop            # before the camera is switched off or restarted
```

On a new data disk the status bar's program crashes about a dozen times in the first minute, then it stays up. The cause is known in part: an empty list of permissions that it does not expect.

This path was only used on the one computer it was made on. Steps may be missing.
