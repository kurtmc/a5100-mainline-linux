#!/usr/bin/env python3
"""Does cost.c know how long instructions wait for each other? Pieces of code, in ARM and in Thumb, against cycles worked out by hand from what the camera measured (cost_loops.txt), and for floating point that is not in it from GCC's description of the Cortex-A5 (gcc/config/arm/cortex-a5.md): cost_test.py. Needs arm-none-eabi-as."""
import subprocess, struct, re, os
os.chdir(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))); D="build/cost/test"; os.makedirs(D,exist_ok=True)
CASES=[ # code, cycles of waiting, less one for each instruction that starts together with the one before
 ("vadd.f32 s0,s1,s2; vadd.f32 s3,s4,s5",0),            # nobody waits
 ("vadd.f32 s0,s1,s2; vadd.f32 s3,s0,s5",3),            # result after 4, one has passed
 ("vadd.f32 s0,s1,s2; mov r0,r1; mov r0,r1; vmul.f32 s3,s0,s5",1),
 ("vmla.f32 s0,s1,s2; vadd.f32 s3,s0,s5",7),
 ("vmla.f32 s0,s1,s2; vmla.f32 s0,s3,s4",4),            # what is added to comes in later: 5 cycles on the camera
 ("vmul.f64 d0,d1,d2; vadd.f64 d3,d0,d5",6),
 ("vmul.f64 d0,d1,d2; vmul.f32 s20,s21,s22",3),         # the multiplier is taken for 4
 ("vdiv.f32 s0,s1,s2; vadd.f32 s3,s4,s5",0),
 ("vdiv.f32 s0,s1,s2; vadd.f32 s3,s0,s5",17),
 ("vdiv.f32 s0,s1,s2; vdiv.f32 s3,s4,s5",17),           # not measured: the divider is taken until the result is there
 ("vsqrt.f64 d0,d1; vmov r0,r1,d0",32),
 ("vmov d0,r0,r1; vadd.f64 d1,d0,d2",1),
 ("vsqrt.f32 s0,s1; vmov r0,s0",17),
 ("vcmp.f32 s0,s1; vmrs APSR_nzcv,fpscr",1),
 ("vldr s0,[r0]; vadd.f32 s1,s0,s2",1),
 ("vldr d0,[r0]; vadd.f64 d1,d0,d2",1),                 # 3, two words have passed
 ("vmov s0,r0; vadd.f32 s1,s0,s2",1),
 ("vcvt.f32.s32 s0,s0; vadd.f32 s1,s0,s2",3),
 ("vcvt.f64.f32 d0,s5; vadd.f64 d1,d0,d2",3),
 ("vcvt.s32.f64 s7,d0; vmov r0,s7",3),
 ("vmov.f32 s0,#1.0; vadd.f32 s1,s0,s2",2),
 ("vadd.f32 s0,s1,s2; vstr s0,[r0]",3),
 ("mov r0,r1; ldr r2,[r3]; add r0,r0,r2",1),
 ("add r0,r1,r2; add r3,r0,r4",0),
 ("add r0,r1,r2; add r3,r4,r0,lsl #2",1),
 ("add r0,r1,r2; add r3,r0,r4,lsl #2",0),               # only the shifted one is needed early
 ("mul r0,r1,r2; add r3,r0,r4",1),
 ("ldr r0,[r1]; add r2,r0,r3",1),
 ("ldr r0,[r1]; ldr r2,[r0]",2),
 ("add r0,r1,r2; ldr r3,[r0]",2),
 ("add r0,r1,r2; str r0,[r3]",0),
 ("ldr r0,[r1],#4; ldr r2,[r1]",2),
 ("ldr r0,[r1]; mov r4,r5; ldr r2,[r0]",1),
 ("ldmia r1,{r2,r3,r4,r5}; add r0,r5,r6",1),
 ("ldmia r1,{r2,r3,r4,r5}; add r0,r2,r6",0),
 ("cmp r0,r1; bne .",-1),
 ("cmp r0,r1; add r2,r3,r4; bne .",-1),
 ("ldr r0,[r1]; dmb ish",4),
]
src='#include "%s/tools/cost.c"\nstatic unsigned char code[64][4]; static int sizes[64]; static char *text[64];\nsize_t qemu_plugin_insn_data(const struct qemu_plugin_insn *i, void *d, size_t l) { size_t k = (size_t)i - 1; memcpy(d, code[k], 4); return sizes[k]; }\nchar *qemu_plugin_insn_disas(const struct qemu_plugin_insn *i) { return strdup(text[(size_t)i - 1]); }\nint main(int c, char **v) { struct block b = { 0 }; struct wait t = { 0 }; int arm = v[1][0] == 97; for (int k = 2; k < c; k++) { u32 w = strtoul(v[k] + 1, 0, 16); int n = v[k][0] - 48; memcpy(code[k - 2], &w, 4); text[k - 2] = strchr(v[k], 58) + 1; sizes[k - 2] = n; } for (int k = 2; k < c; k++) look((void *)(size_t)(k - 1), arm, &b, &t); printf("%%d %%d\\n", b.waits, b.words); }\n' % os.getcwd()
open(D+"/t.c","w").write(src)
g=subprocess.run("pkg-config --cflags --libs glib-2.0",shell=True,capture_output=True,text=True).stdout.split()
subprocess.run(["gcc","-O1","-w","-o",D+"/t",D+"/t.c",*g,"-lm","-ldl","-no-pie","-Wl,-z,lazy","-Wl,--unresolved-symbols=ignore-all"],check=True)
bad=0
for mode in ("arm","thumb"):
    for code,want in CASES:
        open(D+"/a.s","w").write(f".syntax unified\n.cpu cortex-a5\n.fpu vfpv4-d16\n.{mode}\n"+code.replace(";","\n")+"\n")
        subprocess.run(["arm-none-eabi-as","-mfloat-abi=softfp","-o",D+"/a.o",D+"/a.s"],check=True)
        out=subprocess.run(["arm-none-eabi-objdump","-d",D+"/a.o"],capture_output=True,text=True).stdout
        words=[]
        for l in out.splitlines():
            m=re.match(r"\s+[0-9a-f]+:\s+([0-9a-f ]+?)\s*\t(.*?)\s*(@.*|;.*)?$",l)
            if not m: continue
            h,t=m[1].replace(" ",""),":"+re.sub(r"\br9\b","sb",m[2].replace("\t"," "))
            if mode=="arm": words.append("4"+h+t)
            elif len(h)==4: words.append("2"+h+t)
            else: words.append("4"+h[4:8]+h[0:4]+t) # memory order: first half first
        got=subprocess.run([D+"/t",mode,*words],capture_output=True,text=True).stdout.split()
        ok=int(got[0])==want; bad+=not ok
        if not ok: print("WRONG",mode,code,"| want",want,"got",got)
print(f"{2*len(CASES)-bad} of {2*len(CASES)} right")
raise SystemExit(bad > 0)
