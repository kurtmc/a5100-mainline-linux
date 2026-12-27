"""Run the boot loader's own code (boot5.bin 14500 'Set Reg', 14ed2 'Chg Stat') on this computer and print every message it would send to the power chip.
loader_msg.py BOOTMODE. Settings come from this camera's store. Nothing is sent anywhere."""
import glob, pathlib, struct, sys
from unicorn import *
from unicorn.arm_const import *
R = pathlib.Path(__file__).resolve().parent.parent; sys.path.insert(0, str(R / 'vendor/Sony-PMCA-RE'))
from pmca.backup import BackupFile
code = open(glob.glob(str(R / 'backup/*/boot5.bin'))[0], 'rb').read(); store = BackupFile(open(R / 'build/part/Backup.bin', 'rb'))
mode = int(sys.argv[1])
u = Uc(UC_ARCH_ARM, UC_MODE_THUMB); u.mem_map(0, 0x100000); u.mem_write(0, code); u.mem_map(0xc0000000, 0x400000); u.mem_map(0x20000000, 0x10000)
r = lambda n: u.reg_read(UC_ARM_REG_R0 + n); sent, asked, log = [], [], []
def cstr(a):
    s = bytes(u.mem_read(a, 120)); return s.split(b'\0')[0].decode('latin1').strip()
reply = bytearray(128); reply[0], reply[1] = 0x10, 7
def txrx():
    m = bytes(u.mem_read(r(0), 126)); sent.append(m); a = bytearray(reply); a[124] = m[124]; u.mem_write(r(1), bytes(a)); return 0
def setting():
    ident = r(0)
    try: d = bytes(store.getProperty(ident).data)
    except Exception: asked.append('%x missing' % ident); return 0xffffffff
    asked.append('%x=%s' % (ident, d[:20].hex())); u.mem_write(r(1), d); return len(d)
def mset(): u.mem_write(r(0), bytes([r(1) & 255]) * r(2)); return r(0)
STUB = {0xf0cc: lambda: log.append(cstr(r(1))) or 0, 0xf164: lambda: 0, 0x14214: txrx, 0x1049e: setting, 0xf1b8: lambda: 0, 0x10926: mset, 0xd6b6: lambda: mode, 0x10ad8: lambda: 0}
def hook(uc, a, n, _):
    if a in STUB: v = STUB[a](); uc.reg_write(UC_ARM_REG_R0, v & 0xffffffff); uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
u.hook_add(UC_HOOK_CODE, hook)
def call(f, *a):
    for i, v in enumerate(a): u.reg_write(UC_ARM_REG_R0 + i, v)
    u.reg_write(UC_ARM_REG_SP, 0x2000f000); u.reg_write(UC_ARM_REG_LR, 0x20000001); u.emu_start(f | 1, 0x20000000, count=3000000); return r(0)
u.mem_write(0xc00c0200, bytes(reply))  # where the loader keeps the first reply
def show(name, f, *a):
    sent.clear(); asked.clear(); log.clear(); v = call(f, *a); print('%s -> %x, %d sent' % (name, v, len(sent)))
    for m in sent: print('  ', ' '.join('%d:%02x' % (i, b) for i, b in enumerate(m) if b))
    print('   settings', ', '.join(asked)); print('   log', ' | '.join(log))
show('Set Reg in boot mode %d' % mode, 0x14500); show('Chg Stat 7', 0x14ed2, 7, 0); show('Chg Stat 4', 0x14ed2, 4, 0)
