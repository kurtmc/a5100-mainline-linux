# Android on the a5100

LineageOS 20 (Android 13) runs on the camera, on the mainline kernel of this repository. It lives in files on the memory card. The camera's flash is not touched, and taking the battery out brings Sony's software back.

| Part | State |
|---|---|
| Start | 99 s from the start script to the home screen, measured on the camera |
| Touch, home screen, Settings, Files, Gallery | work |
| Camera app of this repository | live view and full-size photos, 3 to 4 s until a photo is saved |
| Photo viewer of this repository ("Playback") | works in the emulator, not on the camera yet. LineageOS's own Gallery draws with OpenGL, which takes very long as long as the processor has to do it |
| The camera's shutter button in Android | wired up, not tested on the camera |
| Wi-Fi under this kernel | not yet |
| Google Play services and Google Photos | not on the camera yet. In the emulator Google Photos opens, signing in fails |
| Focus, short exposures, sound, sleep | not yet |

It is slow. The processor has four 504 MHz cores and no NEON, and it draws everything itself. The camera does have a graphics chip. The kernel driver for it is new and has only met an emulated chip so far, and Android does not use it yet (`docs/hardware.md`, Graphics chip).

## How it fits together

- **Image.** The 32-bit ARM image of [Waydroid](https://waydro.id), made for running Android in a container. `mainline/android/boot.sh` starts it in namespaces of its own, next to a small Alpine system. The images are EROFS files, loop mounted from the card.
- **NEON.** Android 13 needs a processor with NEON, and this one has none. `mainline/neon` emulates it in the kernel, which is slow because each instruction is a trap. `tools/neon_translate.py` translates the image's programs and libraries ahead of time, so that few traps are left. `tools/neon_patch_image.py` does that for a whole image. The result does not run on a processor that has NEON.
- **Screen.** `screen.c` is a display module (HWC2) that puts the windows together with the processor and hands them to the kernel driver. SurfaceFlinger draws only what the module cannot. `renderengine_cpu.cc` and `hwui_cpu.cc` replace slow parts of Android's own drawing.
- **Camera.** `mainline/initramfs/serve.c` drives the hardware and shares live view and photos through a folder. `camera/service.cc` is an Android camera service on top of it, so any app that uses Android's camera interface can work with it.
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
tools/android_card.sh try NAME 760          # in an emulated machine, without a camera
```

On the camera, with a memory card (exFAT) in it:

```sh
tools/build_android_kernel.sh camera && tools/build_reload.sh k-camera
.venv/bin/python tools/live_takeover.py 43200 now stay   # the switch happens during live view
.venv/bin/python tools/android_camera.py kernel          # the kernel with what Android needs
.venv/bin/python tools/android_camera.py files           # onto the card, into a folder ANDROID
.venv/bin/python tools/android_camera.py data            # once: an empty data disk. It replaces an older one
.venv/bin/python tools/android_camera.py start
.venv/bin/python tools/android_camera.py stop            # before the camera is switched off or restarted
```

On a new data disk the status bar's program crashes about a dozen times in the first minute, then it stays up. The cause is known in part: an empty list of permissions that it does not expect.

This path was only used on the one computer it was made on. Steps may be missing.
