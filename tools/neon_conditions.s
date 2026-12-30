@ Functions with instructions under a condition and other cases that went wrong once: neon_functions_test.py conditions
@ And with neon_translate.py c.so d.so --seeds FILE, where FILE has each instruction for NEON ("OFFSET t", offsets in hexadecimal): the camera's profile names places in the middle of IT blocks, too.
.syntax unified
.fpu neon-vfpv4
.arch armv7-a
.macro fn n
.globl \n
.type \n, %function
.thumb_func
\n:
.endm
.thumb
.text
fn between	@ a value that begins between the write of s2 and its use
vldr s0, [r0]
cmp r1, r2
itttt hi
vldrhi s2, [r0, #4]
vldrhi d16, [r0, #8]
vaddhi.f32 s0, s0, s2
vstrhi d16, [r0, #16]
vstr s0, [r0, #24]
bx lr
fn copies	@ what is copied without a condition is needed if the condition is not true
vldr d16, [r0]
vldr d19, [r0, #8]
cmp r1, r2
vmov.f64 d17, d19
itt mi
vmovmi.f64 d17, d16
vmovmi.f64 d16, d19
vstr d17, [r0, #24]
vstr d16, [r0, #32]
bx lr
fn half	@ s1 comes from outside, s0 does not
vldr s1, [r0]
vldr d17, [r0, #8]
vadd.f32 d17, d17, d17
vstr d17, [r0, #16]
cmp r1, r2
itt hi
vldrhi s0, [r0, #4]
vaddhi.f32 s2, s1, s0
it hi
vstrhi s2, [r0, #24]
bx lr
fn upper	@ the same register all along
vldr d18, [r0, #40]
cmp r1, r2
itttt hi
vldrhi d16, [r0]
vldrhi d17, [r0, #8]
vaddhi.f64 d18, d16, d17
vmulhi.f64 d18, d18, d16
vstr d18, [r0, #16]
bx lr
fn ending	@ the function ends under the condition
push {r4, lr}
sub sp, #8
vpush {d8}
vldr d16, [r0]
vldr d17, [r0, #8]
vadd.f64 d16, d16, d17
vstr d16, [r0, #16]
cmp r1, r2
itttt hi
vldrhi s0, [r0, #4]
vldrhi d18, [r0, #8]
vstrhi d18, [r0, #32]
vstrhi s0, [r0, #44]
itttt hi
vaddhi.f32 s0, s0, s0
vpophi {d8}
addhi sp, #8
pophi {r4, pc}
vpop {d8}
add sp, #8
pop {r4, pc}
fn flags	@ a comparison in the middle: the condition is another one behind it
vldr s0, [r0]
vldr s4, [r0, #12]
cmp r1, r2
itttt hi
vldrhi s2, [r0, #4]
vcmphi.f32 s0, s4
vmrshi apsr_nzcv, fpscr
vaddhi.f32 s0, s0, s2
vldr d16, [r0, #16]
vstr d16, [r0, #24]
vstr s0, [r0, #32]
vstr s2, [r0, #36]
bx lr
fn ran	@ d2 and d3 are written under a condition. The jump goes only when that was so, as the block sets the flags again: here d2 is free in front of it
vldr s0, [r0]
vldr s1, [r0, #4]
vld1.32 {d20, d21}, [r1]
vcmp.f32 s0, s1
vmrs apsr_nzcv, fpscr
itttt mi
vldrmi s4, [r0, #8]
vldrmi s6, [r0, #12]
vcmpmi.f32 s4, s6
vmrsmi apsr_nzcv, fpscr
bmi 1f
vst1.32 {d20, d21}, [r2]
bx lr
1: vadd.f32 s4, s4, s6
vld1.32 {d18, d19}, [r1]
vst1.32 {d18, d19}, [r2]
vstr s4, [r2, #16]
bx lr
fn ran_not	@ the same with the opposite condition: it goes on behind the jump only when the block ran
vldr s0, [r0]
vldr s1, [r0, #4]
vld1.32 {d20, d21}, [r1]
vcmp.f32 s0, s1
vmrs apsr_nzcv, fpscr
itttt mi
vldrmi s4, [r0, #8]
vldrmi s6, [r0, #12]
vcmpmi.f32 s4, s6
vmrsmi apsr_nzcv, fpscr
bpl 1f
vadd.f32 s4, s4, s6
vstr s4, [r2, #16]
1: vst1.32 {d20, d21}, [r2]
bx lr
fn short	@ movs in an IT block leaves the flags alone: the condition of the second block is that of the first, and d0 is free in front of them
vld1.32 {d20, d21}, [r1]
cmp r3, #0
itttt eq
vmoveq s0, r1
vldreq s2, [r0, #16]
vsubeq.f32 s2, s2, s0
moveq r1, #1
itttt eq
strbeq r1, [r0, #40]
vstreq s2, [r0, #20]
vstreq s0, [r0, #24]
addeq r1, r1, #1
vst1.32 {d20, d21}, [r2]
bx lr
fn either	@ s2 is written in both cases, and of d3 only one half is ever set, but all of it copied: d1 and d3 are free at the beginning
vld1.32 {d20, d21}, [r1]
vldr s6, [r0]
cmp r3, #0
ite eq
vldreq s2, [r0, #16]
vldrne s2, [r0, #20]
vorr d5, d3, d3
vadd.f32 s2, s2, s10
vst1.32 {d20, d21}, [r2]
vstr s2, [r2, #16]
bx lr
fn gives_half	@ s0 goes to a function that writes s1 before it reads s0. Something is copied in between
push {r4, lr}
vldr s0, [r0]
vld1.64 {d16, d17}, [r1]!
vld1.64 {d18, d19}, [r1]
vst1.64 {d16, d17}, [r2]!
vst1.64 {d18, d19}, [r2]
bl takes_half
pop {r4, pc}
.type takes_half, %function
.thumb_func
takes_half:
vldr s1, [r0, #28]
vcvt.f64.f32 d16, s0
vcvt.f64.f32 d17, s1
vadd.f64 d16, d16, d17
vstr d16, [r2, #16]
bx lr
fn hands_on	@ the same, but the function in between has no use for s0 and only hands it on
push {r4, lr}
vldr s0, [r0]
bl hands
pop {r4, pc}
.type hands, %function
.thumb_func
hands:
push {r4, lr}
vld1.64 {d16, d17}, [r1]!
vld1.64 {d18, d19}, [r1]
vst1.64 {d16, d17}, [r2]!
vst1.64 {d18, d19}, [r2]
bl takes_half
pop {r4, pc}
fn table	@ the code does not say how long the table is, so the translator does not know who jumps to the places behind it. When the profile names them, it must not take them for a whole function
vld1.32 {d16, d17}, [r1]
vld1.32 {d18, d19}, [r1]
vadd.i16 q8, q8, q9
vld1.32 {d0, d1, d2, d3}, [r0]
lsr r12, r3, #30
tbb [pc, r12]
6: .byte (1f - 6b) / 2, (2f - 6b) / 2, (3f - 6b) / 2, (4f - 6b) / 2
1: vst4.8 {d16, d17, d18, d19}, [r2]
b 5f
2: vst1.32 {d18, d19}, [r2]!
3: vst1.32 {d16, d17}, [r2]!
4: vst1.32 {d0, d1}, [r2]
5: vst1.32 {d2, d3}, [r0]
bx lr
fn between_blocks	@ the same over two IT blocks
vldr d17, [r0, #16]
cmp r1, r2
ittt hi
vldrhi d16, [r0]
ldrhi r3, [r0, #8]
vaddhi.f64 d18, d17, d17
ittt hi
strhi r3, [r0, #40]
vstrhi d16, [r0, #32]
vstrhi d18, [r0, #48]
bx lr
fn puts	@ gives a number in s0 to a function that has no NEON code itself, and copies something in between
push {r4, lr}
vldr s0, [r0]
vld1.32 {d16, d17}, [r1]
vst1.32 {d16, d17}, [r2]
bl gets
vldr d16, [r2]
vstr s0, [r2, #20]
vstr d16, [r2, #24]
pop {r4, pc}
.type gets, %function
.thumb_func
gets:
vadd.f32 s0, s0, s0
vmov r0, s0
bx lr
fn asks	@ no NEON code, and gets a number in s0 from a function that has some
push {r4, lr}
mov r4, r0
bl passes
vstr s0, [r4, #4]
pop {r4, pc}
.type passes, %function
.thumb_func
passes:	@ no numbers here at all
push {r4, lr}
bl answers
pop {r4, pc}
.type answers, %function
.thumb_func
answers:
vldr s0, [r0]
vld1.32 {d16, d17}, [r1]
vst1.32 {d16, d17}, [r2]
bx lr
.arm
.macro armfn n
.globl \n
.type \n, %function
\n:
.endm
armfn arm_between	@ a number that is written and read under the same condition, with something else between the two
vldr d17, [r0, #16]
cmp r1, r2
vldrhi d16, [r0]
ldrhi r3, [r0, #8]
vaddhi.f64 d18, d17, d17
strhi r3, [r0, #40]
vstrhi d16, [r0, #32]
vstrhi d18, [r0, #48]
bx lr
armfn doubled	@ the sum goes past the largest number with a sign: the compiler made x >> 63 from this
vld1.8 {d16, d17}, [r1]
vadd.i64 q9, q8, q8
vshr.s64 q10, q9, #63
vst1.8 {d18, d19}, [r0]!
vst1.8 {d20, d21}, [r0]
bx lr
armfn arm_asks	@ the same in ARM code, where the function that answers ends under a condition
push {r4, lr}
mov r4, r0
bl arm_answers
vcmp.f64 d0, #0
vmrs apsr_nzcv, fpscr
vstreq d0, [r4, #8]
vstrne d0, [r4, #16]
pop {r4, pc}
.type arm_answers, %function
arm_answers:
push {r4, lr}
vldr d0, [r0]
vldr d18, [r1]
vldr d19, [r1, #8]
vadd.f64 d18, d18, d19
vstr d18, [r2]
cmp r3, r4
popeq {r4, pc}
cmp r3, r3
popeq {r4, pc}
bl never	@ as at the end of functions that check the stack
armfn never
udf #0
