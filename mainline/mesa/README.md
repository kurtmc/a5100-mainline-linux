# OpenGL ES 2.0 for SUGILITE with Mesa

A Gallium driver for the graphics chip of Sony's CXD90014 cameras. `docs/graphics-chip.md` describes the chip, `mainline/drivers/sugilite` is the kernel's side.

- `sugilite/`: the driver. `sug_compile.c` makes programs for the chip from NIR, `sug_draw.c` writes the lists, `sug_resource.c` goes between lines and tiles.
- `winsys/`, `mesa.patch`: how it is tied into Mesa 26.3.3. `apply.sh MESA` does it all.
- `video.patch`: Android's pictures that the chip cannot read, YUV or outside its memory, become a copy that it can.
- `start.patch`: less work for each program that starts to use OpenGL ES. Only the functions of OpenGL ES 2 shaders are made (`SUG_ALL_FUNCTIONS=1` makes all), and tables of names take memory when they are used.
- `draws.patch`: a short way for `glVertexAttribPointer` when only the place in the buffer changes, as before almost each drawing of Android's Skia.
- `known.patch`: the list of functions of GLSL is only made when a shader is really translated, not when the cache knows it.
- `pack.patch`: new programs are packed for the cache at the fastest level of zlib. The best one needs ten times the work for 12 % less.
- `ready.patch`: the cache first asks for programs that came with the driver.

## Finished programs

**Not in use: the library on the card has none.** An app translates its programs when it is used for the first time, later it finds them in its own cache. In the emulated Android the first use of Settings (start, pull the list down and up) needed 4 programs. With finished ones its painting thread worked 253 ms (252 to 263) until the first page stood, without them 352 ms (348 to 364), three runs each. That was too little for a step that has to be repeated after every new build of Mesa or `libhwui.so`. A library without programs costs each process 20,000 instructions once.

`tools/gpu/ready.py` puts finished programs behind the end of `libgallium_dri.so`, so that no app has to translate them. All processes share that memory. `tools/gpu/collect.py NAME LIBRARY OUT` collects them in a running machine of `android_card.sh try`: it starts Android again without any saved program, uses the camera app, Playback, Settings, the notification shade, Files, Gallery and the usual dialogs, and writes OUT after each step. It says which window was in front, and whether an app crashed. Then it does all that again with OUT and counts what still had to be translated. The machine needs the final `gpu.erofs`: another `libhwui.so` asks for other programs. OUT then takes the place of `libgallium_dri.so`.

With `SUG_KEEP=FILE` (on Android the property `debug.mesa.sug.keep`) the driver writes what it translates into FILE, and also which finished programs it used. `ready.py count` compares the two.

The names of the programs contain Mesa's build number. After a new build the old ones are not found, and have to be collected again. `SUG_DEBUG=translate` (property `debug.mesa.sug.debug`) switches them off. `tools/gpu/ready_test.py` tests them, damaged collections too.
- `chip/`: the chip as a program. It runs whole lists and complains about everything that was never seen.
- `shim/`: a pretended kernel driver with that program behind it, so that the driver runs on a PC (Mesa's drm-shim).

On a PC: `apply.sh`, then build Mesa with `-Dgallium-drivers=sugilite,softpipe -Dtools=drm-shim -Dplatforms= -Dgles2=enabled` into `build/mesa/x86`, and compile `tools/gpu/es2test.c` to `build/gpu/es2test`.

- `tools/gpu/es2test.py` draws small scenes with the driver on the pretended chip and with Mesa's softpipe, and compares them.
- `tools/gpu/share_test.sh` checks shared pictures: two programs and the processor use one in turns.
- `tools/gpu/replay.py` records the same scenes and runs their jobs on the real chip of a camera.

`SUG_DEBUG=code,nir,draws,sync` prints more. `SUG_DEBUG=lines` keeps lines in shared pictures and `SUG_DEBUG=apart` gives the kernel each job for itself, as before version 1.1 of the kernel driver (in Android: `setprop debug.mesa.sug.debug lines`).

Missing: points and lines, cube maps, derivatives, `gl_FrontFacing`, stencil per side, blend minimum and maximum, depth range and offset.

Tried on a camera on 29 Dec 2026 (`tools/gpu/replay.py`): clearing, clipping, cutting out and triangles come out right. Textures, blending, depth and stencil were only run on the chip as a program so far.

## What a picture of Android costs

`tools/gpu/record_gl.py` puts a layer into an emulated machine that writes down each OpenGL ES call of Android's programs, `tools/gpu/play_gl.sh cost` does them again on a PC and counts the instructions for each picture by function, and `play_gl.sh pictures` calculates the pictures, to compare two builds point by point. The recordings contain what was on the screen, so they are not for publishing.
