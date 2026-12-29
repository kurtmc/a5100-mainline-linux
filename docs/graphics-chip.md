# Programming SUGILITE

SUGILITE is the OpenGL ES 2.0 chip by Digital Media Professionals (DMP) in Sony's CXD90014. DMP sells it as SMAPH-S. No public description of its draw lists or of its instruction set was found, so this is worked out. `docs/hardware.md` has the addresses, clocks, fills and copies.

How each part is known:

- **recorded**: the camera's OpenGL ES 1 library runs on a PC (`tools/gpu/trace.sh`), and one setting was changed at a time.
- **simulated**: `tools/gpu/isa.py` runs the recorded programs, and the results agree with the formulas of the OpenGL ES 1.1 specification (`check_combine.py`: 24 pixel programs, `check_light.py`: 8 lighting cases).
- **drawn**: `mainline/mesa/chip` is the chip as a program. It runs whole recorded lists, and `tools/gpu/check_play.py` compares its pictures with the formulas (22 frames).
- **read**: from the code of the libraries, and it fits the recorded values.
- **on the chip**: tried on a camera on 29 Dec 2026 with `mainline/drivers/sugilite`, `tools/gpu/explore.py` and `tools/gpu/replay.py`.

On the chip so far: fills, copies between lines and tiles, a recorded triangle and a recorded frame, own pixel and vertex programs, constants, the register space below with 2 to 8 outputs and 4 to 13 groups, and the test pictures of the Mesa driver (`mainline/mesa`, `tools/gpu/replay.py`). Of 63 pictures 35 are the same as from the chip as a program (`mainline/mesa/chip`), 28 differ in a few points or by small rounding, and none is wrong. Android's home screen drawn by the chip is right, too.

A list with a wrong setting can stop the processors too, and the camera restarts after about a minute. Seen with vertex type 15 and with 0x40d = 0xa0 (no groups in the upper half).

## Lists

A list is made of entries of 8 bytes. The lowest 3 bits of the first word say what kind it is (recorded):

| | |
|---|---|
| 0 | one register: number << 16, 0xf000 for all four bytes; the value follows |
| 1 | go through another list first: its entries << 3; its address follows |
| 6 | registers in a row, starting with the named one |
| 7 | the first value for the named register, all others for the next one |

For 6 and 7, bits 4 to 11 are the number of entries of two more values that follow. The draw itself is register 0x202, after everything else. More draws can follow in the same list, with only the changed registers before each (recorded). The list ends with 0x116 (the address of a free place >> 4), 0x117 = 1, 0x044 = 0 and 0x010 = 0x12345678.

## Registers

| | |
|---|---|
| 0x041 | faces left out: 0 none, 1 front, 2 back |
| 0x042, 0x043 | half of the view's width and height, floating point |
| 0x047, 0x048 | the part that may be drawn, for a view at x with width w and scissors from a to b: 2(a - x) - w and 2(b - x) - w; the same for the height in the upper 16 bits |
| 0x049 | the middle of the view: 2x + w, and 2y + h in the upper 16 bits |
| 0x04a | depth offset factor |
| 0x100 | 0x100 blending, 0 logic operation |
| 0x101 | blending: equation for colour in bits 0-2 and alpha in 8-10 (0 add, 1 subtract, 2 reverse subtract), then four functions of 4 bits, numbered as in the PICA200 |
| 0x102 | logic operation |
| 0x103 | constant blending colour |
| 0x104 | alpha test: bit 0 on, bits 4-6 function, bits 8-15 reference |
| 0x105, 0x106 | stencil: bit 0 on, bits 4-6 function, 8-15 write mask, 16-23 reference, 24-31 mask; the three operations |
| 0x107 | bit 0 depth test, 4-6 function, 8-11 colours written, 12 depth written |
| 0x10a, 0x10f | 11 and 3 with a depth buffer of 24 bits and 8 bits of stencil |
| 0x10b, 0x10c | 15 to read (for blending) and to write the colour buffer |
| 0x10d, 0x10e | read and write the depth buffer: 1 stencil, 2 depth |
| 0x110 | format of the colour buffer << 16: 5 RGBA8, 4 RGBA4 (R<<12, G<<8, B<<4, A), 3 RGB565, 2 RGB5A1 |
| 0x111, 0x112 | addresses of the depth and the colour buffer >> 4 |
| 0x113 | their size, height << 16 \| width |
| 0x115 | 1 dithering for colour buffers with 16 bits: before the lower 4 bits of a colour are cut off, 12, 0 (even lines) or 4, 8 (odd lines) is added at even and odd points. 0 only cuts them off |
| 0x202 | number of vertices; bit 28: numbers of 16 bits; bit 31: use the vertex numbers at 0x203. Starts the draw |
| 0x203 | address of the vertex numbers, 0 without |
| 0x204, 0x205 | for each vertex element, 4 bits: the register it goes to |
| 0x206, 0x207 | for each element, 4 bits: 0 byte, 1 unsigned byte, 2 short, 3 floating point, 7 unsigned short; add 8 to scale bytes and shorts to 1, 11 unsigned short scaled to 1. 15 stops the chip and with it the whole camera |
| 0x208 | for each element, 2 bits: components - 1 |
| 0x209-0x20c | for each element, 8 bits: its place in the stream's vertex |
| 0x20d | streams - 1. Bit 15 + streams when the last stream holds one value for all vertices |
| 0x20e, 0x20f | for each stream, 4 bits: elements - 1 |
| 0x210, 0x211 | for each stream, 4 bits: its first element |
| 0x212-0x215 | for each stream, 8 bits: bytes from one vertex to the next - 1 |
| 0x216... | for each stream: its address |
| 0x400 | 0x1000000 |
| 0x401 | 0x3020 single triangles, 0x20 strip or fan |
| 0x403 | 0xa0304 |
| 0x404 | 0x20 single triangles, 0x21 strip, 0x22 fan |
| 0x405 | 0x10000 \| (outputs - 1) << 4 \| (inputs - 1) of the vertex program |
| 0x406 | (kept registers of the pixel program - 1) << 24 \| (those of the vertex program - 1) |
| 0x408-0x410 | how 256 registers are shared, see below |
| 0x440, 0x441 | 0xf0004, 0 |
| 0x442, 0x443 | first instruction of the vertex and of the pixel program |
| 0x450-0x454 | number of a constant, then x, y, z, w for it and the next ones |
| 0x458, 0x459 | number of an instruction, then the words, low one first |
| 0x460, 0x461 | number in the operand table, then the values |
| 0x580 | 1 with textures, 0 without. 9 while the registers below are written |
| 0x581, 0x582 | 4 bits for each unit in use: the settings that it uses. 0x3210 for four units |
| 0x583 | the units in use, a bit for each, and again << 16 |

For texture unit u, from 0x581 + 11u: +3 0x11 (only for unit 0), +5 and +6 the size, width << 16 | height, +7 (smaller pictures) << 16, +8 the address >> 3, +14 the format (0x19 RGBA8, 3 RGB565, 2 RGB5A1, 4 RGBA4, 5 brightness and alpha, a byte each in this order, 7 brightness, 8 alpha). 0x5dd + u: bit 0 on, bit 1 and 2 smooth when larger and smaller, bit 24 smooth between sizes, bits 8-11 and 12-15 outside the picture for t and s (0 last point, 2 repeat, 3 mirror). The smallest size of a texture has 8 points.

Register space (read, fits the recorded values). With `in`, `out` and `v` for the vertex program and `p` kept registers for the pixel program, n = 256 / (in + out + v + 4p) groups run at a time. 0x408 = n << 16, 0x409 = n << 16 | n in, 0x40a = 0, 0x40b = 0, 0x40c = 0, 0x40d = n << 16 | n (in + out), 0x40e = 0, 0x40f = 0, 0x410 = 4n << 16 | n (in + out + v).

Pictures are stored in tiles of 8x8 points in Z order. A point of RGBA8 is the word 0xAABBGGRR.

The copy engine converts between tiles and lines only right if the width is a multiple of 16 (heights: 8). With other multiples of 8 the picture is scrambled. A picture of 8 points also spoils the copies after it, until the chip has had a rest. `tools/gpu/copies.py` shows it. The kernel driver refuses such sizes, and the Mesa driver and `gralloc.c` give shared pictures lines of a multiple of 16 points.

The chip has no memory protection. The kernel driver only lets fills, copies and lists start and end in RAM, but it does not read the addresses inside of a list.

The chip needs memory in one piece. Linux can lend an area for that to other uses until it is needed (CMA), but on this small machine it does not always get it back in time: after 8 to 13 starts of apps under load a window got no memory, and SurfaceFlinger ended itself. So the kernel driver takes 16 MB for uncached and 24 MB for cached buffers when it starts (`pool_mb`), and asks Linux only for what does not fit. Android uses 23 to 35 MB of it. `/sys/kernel/debug/dri/*/memory` shows the use.

## Instructions

Vertex and pixel programs share one set of instructions, the program memory, 256 constants and an operand table of 128 entries. `tools/gpu/isa.py` describes the bits. It is not the instruction set of the PICA200.

- `r` registers are for calculations. `v` registers hold the inputs at the start and the outputs at the end, and can be used in between.
- Vertex program (on the chip): at the start v0 holds in x where the outputs of this vertex are and in y where its inputs are. The first instruction copies it to a0 (`00000000_00c40040`). Input n is operand A with file 2, number n and 2 in bits 24-27 of the low word, which means relative to a0.y. Output n is the result with file 8, number n, 1 in bits 24-27 (relative to a0.x) and bit 31 of the high word. One instruction cannot do both, so inputs go to outputs through an r register. Without a0 the program works on registers of other vertices, and the picture depends on what was drawn before.
- Output 0 is the position. The outputs become the pixel program's v registers of the same number. Components that a vertex array does not have are 0, 0, 0, 1.
- For constants, bits 24-27 mean: bit 0 relative, bits 1 and 2 the component of a0, or of a1 with bit 3.
- Operation 11 makes a whole number for an address register. It cannot be used as a floating point number afterwards (on the chip: rounding with it gave values close to 0).
- Pixel program: v0 holds 0, 0, the depth, 1, and its z is the depth that gets written. The place on the screen is not there, so a program that needs it gets it from the vertex program. The colour goes to v1.
- `sum` adds the components of one operand. With `mul` it makes a dot product.
- `tex` writes a v register, and the first instruction that reads it has bit 29 set. The unit's number is in bits 18-20 of the low word and 14-16 of the high word.
- `cmp` sets four flags. `select` picks between two operands by them. `skipif` and `jumpif` test them.
- `rcp`, `rsq`, `exp` and `log` (base 2) use the first component.
- Operands can be negated, reordered, and replaced by 0, 1/2 or 1 for xyz or for w.

The bit that gives all vertices the same value (0x20d) worked in recorded frames, but in a list of our own the second of three vertices got something else. The Mesa driver writes the value for each vertex instead.

Comparisons (on the chip): 0 `<`, 1 `<=`, 2 `>`, 3 `>=`, 4 `==`, 5 `!=`. `select` takes its first operand where the comparison holds, and `kill` leaves the pixel out where it holds.

Numbers have 16 bits after the point. Adding and subtracting 1.5 * 2^16 rounds to a whole number. 1/0 is infinite, infinite * 0 is 0, and the root or logarithm of -1 shows as 255 in the picture.

An instruction can use one constant and one v register, each with two different orders of components. Two different constants or two different v registers give wrong results. r0 to r7 are eight registers for each pixel, and r8 to r11 are r0 to r3 again. Constants with a number from an address register did not work in pixel programs in any way that was tried.

### When a result may be used

The chip does not check any of this. It just calculates with something else. Measured with whole pictures on the chip (`tools/gpu/timing.py` searches for rules that are missing here):

- A result in an r register: at once.
- A result in a v register: after one empty place.
- An instruction that reads a v register and writes one of the registers it reads, r or v, goes wrong if the second before it wrote a v register, whichever.
- An instruction that reads a v register goes wrong if the two before it both wrote v registers, and also if the one before it read and wrote v registers and the third before it wrote one. `tex` does not count as a write here, and an instruction that waits for a texture may come at once.
- `rcp`, `rsq`, `exp`, `log`: after three empty places. Two of them have to start at least four places apart. The result must go to an r register. It is lost if the instruction three places later also writes an r register. The end of the program does not wait for them.
- While a program waits for a texture, other pixels run and use the same r registers and flags. Both are lost, even for the instruction that waits. v registers are safe. The instruction that waits must write an r register or nothing. If it writes a v register, some pixels go wrong.

Open: sine, derivatives, cube maps, which side of a triangle a pixel is on, and the size of the program memory.
