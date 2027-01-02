# Android on the a5100

LineageOS 20 (Android 13) runs on the camera, on the mainline kernel of this repository. It lives in files on the memory card. The camera's flash is not touched, and taking the battery out brings Sony's software back.

| Part | State |
|---|---|
| Start | about 50 seconds from the start script to the home screen, see [How fast it is](#how-fast-it-is) |
| Touch, home screen, Settings, Files, Gallery | work |
| Camera app of this repository | works, see [The camera app](#the-camera-app). A photo begins 0.08 s after the shutter button is pressed if the focus is still right, 0.3 s if the lens has to search. Its 24 megapixel file is ready about 3 s after the press |
| Photo viewer of this repository ("Playback") | works |
| The camera's buttons | the shutter button works the camera directly while the camera app shows live view, and Android gets the photo afterwards ([The shutter button](#the-shutter-button)). It works everywhere, also from the home screen and while the app sleeps. Menu, arrows, wheel, playback and zoom lever were tested on the camera with presses made by software (`mainline/initramfs/press.c`) |
| Wi-Fi | Android's own settings page finds networks on the camera. Joining one with a password works in the emulator, not tried on the camera yet |
| Google Play services and Google Photos | installed on the camera since 1 January 2027, nobody has signed in yet. The first start keeps the processors busy for 17 minutes, then they rest at 3 %. Their encryption is made of NEON instructions, which the kernel has to imitate. It knows those of ChaCha20, Poly1305 and SHA-1 by their code and does them in one go (`mainline/neon/known.h`, off with `neon.known=0`): a byte of a packet takes 0.14 µs instead of 18.7, and a download ran at about 600 KB/s instead of 45 |
| Sound | the driver works on the camera. Android's beeps, volume and microphones ran in the emulator only |
| Videos | play in the emulator, with sound |
| Flash | not yet |
| Sleep | the camera app stops live view and blackens the screen, the camera itself stays on |

## The shutter button

In the camera app the program that drives the camera (`mainline/initramfs/serve.c` with `trigger.h`) hears the button itself. It focuses and takes the photo without asking Android, which hears of it afterwards. In a menu, in playback or in another app the button goes through Android.

Measured on the camera on 1 January 2027 with presses made by software, which hold the button half way for 70 ms. Times in ms after the half press, medians with the range, from the log of the camera program:

| | before | after | presses |
|---|---|---|---|
| Photo begins, the focus is still right | 242 (229 to 331), the button through Android | 78 (72 to 131) | 10 |
| Photo begins, the lens has to search | 796 (267 to 1421), some without a search | 287 (244 to 538) | 15 |
| Live view is back, no search | 1286 (761 to 1892), some with a search | 312 (297 to 335) | 10 |
| Photo begins, all processors busy | not measured | 76 (73 to 214) | 10 |

The light falls 17 to 50 ms after the photo begins. A test of Sony's software by Imaging Resource found 235 ms from the press to the photo with autofocus, 21 ms after a half press. In a row of five photos they are 0.55 to 0.75 s apart. The presses by software go around the driver of the real button (`mainline/drivers/ilce5100-keys.c`), which looks every 4 ms. With the real button and a finger the light fell 39 ms after the full press (median of 11 single photos, 17 to 488). Three of them waited for the focus, 180 ms and more. With five presses a second a photo comes only every 0.8 to 1.2 s.

Whether photos are whole has to be seen in the photos: the first version of this gave the right number of files, no error, and four bands of noise in each photo (`docs/hardware.md`, "Each picture on its way between two units needs a link of its own").

## How fast it is

The processor has four 504 MHz cores and no NEON, and a memory access that misses both caches takes 240 ns (`tools/memory_speed.c`). So the first version was slow. Measured on the camera before and after the work on speed of 30 and 31 December 2026, medians, both times with the graphics chip:

| | before | after |
|---|---|---|
| Android's start, from the start script to the home screen | 102 s | 48 s, three starts. The first one with a new image took 51 s, and with Google's apps starts take 48 to 59 s |
| Flick through Settings, from one picture to the next | 34 ms | 22 ms. The screen shows 50 pictures a second |
| Start of Settings, files in memory / from the card | 3.7 s / 4.9 s | 2.5 s / 3.7 s |
| Start of Files | 3.0 s / 3.7 s | 2.0 s / 2.6 s |
| Start of Gallery | 1.8 s / 2.7 s | 1.2 s / 1.7 s |
| Start of the camera app | 1.7 s / 1.9 s | 1.1 s / 1.2 s |
| Shutter button pressed to the order for the photo | 0.26 s | 0.14 s |
| File of a photo with 24 megapixels ready | 3.0 to 3.8 s | 1.6 to 1.9 s, the photos were 28% smaller |
| Processors busy while nobody touches it | 2.5% | 1.2% |

What brought it, roughly in the order of the gain:

- **Java code compiled ahead of time by a profile** of what the apps really run, and packed with zygote's classes into one small image (`tools/android_dex.py`). A full image is faster to run, but the memory it needs has to be read from the card again and again.
- **Less to start.** Services and apps that a camera has no use for are left out (`*-remove.txt`), and what is left starts in an order that keeps the processors free for zygote.
- **Drawing.** Android's walk through the views, its arithmetic and the ripple are written anew for a processor without NEON (`hwui_*`). The painting thread hands its pictures on beside its work, and everything starts 1 ms after the screen's beat.
- **The graphics chip's driver** prepares its work on another thread and saves translated programs.
- **The kernel** decodes NEON traps on a short way, asks the clock without a slow register, has no high memory (`CONFIG_VMSPLIT_3G_OPT`: a program can have 2.75 GB) and no accounting of memory groups. A module only fits the memory layout it was built for, so after such a change all of them have to be built again. The kernel refuses the old ones.
- **Photos.** Their files are made on all four cores.

**Stops.** The camera stopped three times on 31 December 2026.

- One or two seconds after Android was up. The likely cause is a Wi-Fi driver that had been built for another memory layout. In the emulator such a driver ends in a kernel panic with the first grouped transfer. With the right driver the camera took two grouped transfers and ran on.
- Twice after the lens got its power, once 23 minutes after Android's start and once before it. **Not solved.** In the second one USB still took transfers, but no command was done any more and the watchdog did not come. See `docs/hardware.md`, Lens.

**After a stop.** The kernel keeps its log and its last steps in 1 MB of memory at 0xbb800000 (`mainline/mach/recorder.c`), which is meant to outlive a restart. `tools/recorder.py` reads a copy of it. After a panic the camera restarts after 5 s. If all processors stand still, the watchdog does it after up to 90 s. If only one hangs, its neighbour reports it, which ends in a panic after about 25 s. If the camera takes no commands any more but its USB still answers, `tools/usb_restart.py` makes the kernel write down what every thread and timer does, and restarts it. On the camera the record outlived that restart, and `RECORD=FILE tools/live_takeover.py` read it before mainline was started again, without a press. The power switch cuts the memory's supply, and the record is lost.

An emulated machine cannot tell how fast the camera is. `tools/perf` counts instructions and memory accesses there and works out the time with prices that were measured on the camera.

## The camera app

The app (`mainline/android/app`) follows Sony's menus and names. "Camera" means tried on a real camera. "Laptop" means that the calculations are tested, and that nobody has seen the result on a camera yet.

| Part | What it does | Tried on |
|---|---|---|
| Shutter button | Half way finds the focus, all the way takes the photo. Pressed straight through, the photo waits for the focus only. The photo is taken when the button goes down, 0.2 to 0.3 s after the press | camera, pressed by hand |
| Modes | Auto, P, A, S and M | camera |
| Scenes | Portrait, Sports Action, Macro, Landscape, Sunset, Night Scene. In Auto the camera recognises near things, backlight, movement and low light, and shows which | laptop |
| ISO | 100 to 25600, and Auto with a lowest and a highest value. From 2000 on it is ISO 1600 with the rest of the light added to the developed picture, about 1% more noise than more gain in the sensor | camera |
| Metering | Multi with 144 zones, Center, Spot | camera, zones laptop |
| Focus | AF-S, AF-A, AF-C, DMF and MF. Wide, Zone, Center and Flexible Spot S, M and L. The green frames show what the camera really used. Pre-AF focuses before the button is pressed, once the picture has changed and is calm | AF-S and MF camera, the rest laptop |
| Faces, Center Lock-on AF | Faces are found in live view with whole numbers only, and guide focus and exposure | laptop |
| Drive | Single, Cont., self-timers, brackets of exposure and white balance. A photo does not wait for the file of the one before it: up to six wait, and their files are made in order. In Single the camera remembers up to three presses of the shutter button while it takes a photo. A press that finds six photos waiting, or had to wait for more than a second, is no photo. Another button, the wheel, a touch or letting go of a half press leaves one of them | two in a row camera, the rest laptop |
| Picture | 24, 12 and 6 megapixels, 3:2 and 16:9, Fine and Standard, white balance with fine tuning, lens correction | camera, 12 megapixels and lens correction laptop |
| Creative Style, Picture Effect | Sony's six styles, each with its own contrast, saturation and sharpness, and the effects that need no heavy filter: Toy Camera, Pop Color, Posterization, Retro, Soft High-key, Partial Color, High Contrast Mono. A look is a row of a table in `mainline/initramfs/style.h`, chosen by eye and not measured from Sony's pictures. The same function applies it to live view and to the photo, so both look the same | laptop, live view in the emulator |
| High ISO NR, D-Range Optimizer, Auto HDR | They work on the developed picture before it becomes a file, and cost nothing while they are off | camera, NR Low and most DRO levels laptop |
| Help for the eye | peaking, magnifier, zebra, grids, histogram, level of the battery | camera, zebra in the emulator |
| Buttons | Keys that can be set: left, right, down, centre and "?". After Pwr Save Start Time live view stops, and the press that wakes it does nothing else | camera, presses made by software |
| Movies | 640x360 with up to 25 pictures a second and sound, from an H.264 encoder of this repository that runs on the processor. At most 29 minutes | emulator |
| RAW | DNG files with the sensor's own numbers, alone or together with the JPEG | laptop, app in the emulator |
| Sounds | two beeps for the focus, the self-timer's countdown, and Audio signals to switch them off. The click of a photo is the shutter itself | emulator |
| Power off | "Power off" or "Restart" in Android's menu: the lens goes to sleep, the card is closed, and the camera starts with Sony's software, about 20 s later. There the power switch works as ever, and the camera switches itself off when nobody uses it, as long as no USB cable is in. The order that switches the camera off directly was never seen | emulator |
| Files | Photos, RAW files and movies go into the memory card's DCIM folder, with names like `101MSDCF/DSC01235.JPG`. The numbers go on after the highest one on the card, and no file is ever overwritten. Older photos of this app are inside of `data.img`, and "Photos to Card" in the menu copies them. After a power cut the card keeps a mark until a computer checks it, and at most the photo that was being written is lost | emulator |
| Playback | Wheel and arrows for the next photo, zoom lever to enlarge or for the index, up for facts and histogram, "?" to delete, Menu for the rest. A photo is only deleted after a question that is on the screen, never if it is protected. Rotating changes 12 bytes of the file and does not write the picture again. Plays movies, also picture by picture. It opens over live view, and keeps the photos before and after the shown one ready | emulator |

Missing: flash, movies in Full HD, the other Picture Effects (Soft Focus, HDR Painting, Rich-tone Mono, Miniature, Watercolor, Illustration), panorama, Hand-held Twilight, Anti Motion Blur, Smile Shutter.

## How it fits together

- **Image.** The 32-bit ARM image of [Waydroid](https://waydro.id), made for running Android in a container. `mainline/android/boot.sh` starts it in namespaces of its own, next to a small Alpine system. The images are EROFS files, loop mounted from the card.
- **NEON.** Android 13 needs a processor with NEON, and this one has none. `mainline/neon` emulates it in the kernel, which is slow because each instruction is a trap. `tools/neon_translate.py` translates the image's programs and libraries ahead of time, so that few traps are left. `tools/neon_patch_image.py` does that for a whole image. Where a profile shows that a translated function costs much, it is written anew: `hwui_matrix.cc` has Skia's arithmetic with matrices, 14 to 35 times faster than the translation. Each changed place is compared with the original during the build, and if one differs, no image is made. Compiled Java code stays as it is. The result does not run on a processor that has NEON. The kernel knows BoringSSL's ChaCha20, Poly1305 and SHA-1 by their code and does each in one go (`mainline/neon/known.h`), because with these Google's apps encrypt their connections and nothing that is translated ahead of time reaches apps that update themselves. In the emulator with the cost meter a byte of a TLS packet costs 0.14 µs instead of 15.7.
- **Graphics chip.** `mainline/drivers/sugilite` is the kernel driver, `mainline/mesa` the OpenGL ES driver for Mesa. `tools/android_gpu_files.py` packs what Android needs into `gpu.erofs`, and `boot.sh` lays these files over the image if the chip's driver is loaded. `a.gpu=off` starts without it.
- **Screen.** `screen.c` is a display module (HWC2). With the graphics chip, `compose.c` lets the chip put the windows together, in the format of the screen, and the kernel driver shows the result without a copy. Without the chip the processor does it. SurfaceFlinger draws only what the module cannot. A video's pictures go to the chip as they are, in RGB565 or YUV. SurfaceFlinger's own drawing ends all of Android if it cannot read a picture, so `mainline/mesa/video.patch` gives it a black one instead. `renderengine_cpu.cc` and `hwui_cpu.cc` replace slow parts of Android's own drawing for the processor.
- **Camera.** `mainline/initramfs/serve.c` drives the hardware and shares live view and photos through a folder. `camera/service.cc` is an Android camera service on top of it, so any app that uses Android's camera interface can work with it.
- **Wi-Fi.** `card.sh` loads mainline's `ath6kl` with Sony's firmware from `wifi.erofs` (`tools/android_wifi_files.sh`). Waydroid's image has Android's Wi-Fi system, but not `wpa_supplicant`, so `tools/build_android_wifi.sh` builds Android's. There is no service for the Wi-Fi hardware (HAL). Android then uses the interface that `wifi.interface` names. Networks that need certificates do not work, because this build does not reach Android's key store.
- **Photos on the card.** `card.sh` gives Android the card's DCIM folder, `system-files/system/etc/init/a5100-card.rc` shows it as DCIM/Card, and `android_fixes.py` makes Android's `vold` take it along. The card has to be mounted with `uid=1023`, as `tools/android_camera.py` does. `mainline/initramfs/usb.sh` can also show the card to a computer as a read-only disk, or Android's photos with MTP. Both ran in the emulator only and are off (`tools/usb_test.sh`, `tools/mtp_test.sh`).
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
.venv/bin/python tools/android_camera.py stop            # before a new kernel is started
.venv/bin/python tools/android_camera.py rest            # ends the camera program, and the lens goes to sleep
```

On a new data disk the status bar's program crashes about a dozen times in the first minute, then it stays up. The cause is known in part: an empty list of permissions that it does not expect.

This path was only used on the one computer it was made on. Steps may be missing.
