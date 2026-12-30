"""Corrections of mistakes in Waydroid's libraries, made in their machine code. neon_patch_image.py applies them.

libhidlbase.so: defaultServiceManager1_2() of Android looks for the service manager once and keeps it. Waydroid added a second one, that of a host, and drops the kept object at every call to change between the two. It also copies the
result only after it gave back the lock. Two threads that call it at the same time then use an object that is gone. In system_server this happens now and then while the sounds are loaded, and all of Android starts again.
tools/android_race.c shows it within a second. There is no host here: with this, the object stays once it was found, and a question for the host leaves it alone.

vold: it shows /data/media to the program that serves shared storage, but without what is mounted inside of it. The photo folder of the memory card is mounted there (a5100-card.rc), so this makes vold take it along."""
import struct
import android_hooks, neon_translate as nt

MANAGER = "_ZN7android8hardware24defaultServiceManager1_2Eb"
OLD = bytes.fromhex("35b1 2868 2146 50f80c0c 2844")  # cbz r5, new; ldr r0, [r5]; mov r1, r4; ldr r0, [r0, #-12]; add r0, r5


def keep_service_manager(data, report=print):
    elf = nt.Elf(data)
    start = elf.offset(android_hooks.names(elf)[MANAGER] & ~1)
    at = start + 0x50
    if data[at:at + len(OLD)] != OLD or data[at + 0x24:at + 0x26] != b"\x25\x60" or data[at + 0x40:at + 0x46] != bytes.fromhex("05a8 80e8c001"):
        raise ValueError("defaultServiceManager1_2 is not the code that this correction is for")
    out = bytearray(data)
    struct.pack_into("<HHH", out, at, 0xB15D, 0xB957, 0xE01C)  # cbz r5, look; cbnz r7 (host), look; b to the part that gives the lock back and returns what is there
    struct.pack_into("<H", out, at + 0x24, 0xBF00)  # was str r5, [r4]: forget the object
    report("the service manager stays")
    return bytes(out)


def decode_without_neon(data, report=print):
    """The H.264 decoder takes its functions in C and not those written by hand for NEON, which are slower once they are translated: 48 ms for a picture of 640x360 in the emulator, in C 34 ms.
    ih264d_init_arch() writes 1 for the kind of processor, and with 0 ih264d_init_function_ptr() leaves out the second set of functions."""
    old, new = (bytes.fromhex(f"41f67c01 {n}22 4250 7047") for n in ("01", "00"))  # movw r1, #0x187c; movs r2, #1 or #0; str r2, [r0, r1]; bx lr
    if data.count(old) != 1:
        raise ValueError("ih264d_init_arch is not the code that this correction is for")
    report("the H.264 decoder works without the functions for NEON")
    return data.replace(old, new)


BIND = bytes.fromhex("4ff48053 4ff00002")  # mov.w r3, #MS_BIND; mov.w r2, #0


def bind_all(data, report=print):
    if data.count(BIND) != 1:
        raise ValueError("vold is not the program that this correction is for")
    report("vold takes mounts along")
    return data.replace(BIND, bytes.fromhex("4ff4a043") + BIND[4:])  # MS_BIND | MS_REC


FIXES = {"/system/bin/vold": bind_all, "/system/lib/libhidlbase.so": keep_service_manager, "/system/apex/com.android.vndk.current/lib/libhidlbase.so": keep_service_manager,
         "/lib/libstagefright_soft_avcdec.so": decode_without_neon}
