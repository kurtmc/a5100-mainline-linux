"""Run functions of Sony's camera program on this computer and record every hardware register access.

Nothing here talks to the camera. Settings lookups are answered from build/part/Backup.bin (this camera's own values).
Use as a library (Machine) or: avrun.py ADDRESS[:arg,arg...] ...   (hex addresses are file offsets; an arg "@N" is a zeroed N-byte buffer)
"""
import collections
import glob
import pathlib
import struct
import sys

from unicorn import UC_ARCH_ARM, UC_HOOK_CODE, UC_HOOK_MEM_UNMAPPED, UC_MODE_THUMB, Uc, UcError
from unicorn.arm_const import (UC_ARM_REG_C1_C0_2, UC_ARM_REG_FPEXC, UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2,
                               UC_ARM_REG_R3, UC_ARM_REG_SP)

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'vendor/Sony-PMCA-RE'))
from pmca.backup import BackupFile  # noqa: E402

LINK = 0x43541000
SIZE = 0x2000000
STACK, HEAP, OS, DONE = 0x20000000, 0x30000000, 0x10000000, 0x18000000
IMAGE = glob.glob(str(ROOT / 'vendor/sony-fw/out/firmware.tar_unpacked/0700_part_image/dev/nflasha3_unpacked_unpacked/av-cam.bin'))[0]
# Slots of the operating system's function table, named from how the program uses them
SLOTS = {472: 'send', 476: 'send2', 496: 'alloc', 500: 'free', 664: 'setting_read', 668: 'setting_list', 680: 'setting_write', 736: 'setting_get', 716: 'setting_get2'}

PLL_LOCK = [0xf2a01004, 0xf2a11004, 0xf2a12004, 0xf2a21004, 0xf2a22004]
SET_CLEAR = {b + o for b in (0xf2a00000, 0xf2a10000, 0xf2a20000, 0xf2a30000, 0xf3400000, 0xf3400200) for o in range(0, 0x100, 16)}


class Machine:
    def __init__(self, verbose=False, fill=0):
        self.fill = fill  # what a register holds before anything is written to it
        self.uc = uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
        self.verbose, self.io, self.regs, self.calls, self.messages = verbose, [], {}, collections.Counter(), []
        self.reads = {**{a: lambda n: 1 for a in PLL_LOCK}, 0xf2a11030: lambda n: 0}  # register: function(count) giving a value, for polling; f2a11030 is a start bit that clears itself
        self.polls = collections.Counter()
        self.stubs = {}  # file offset: function(machine) returning r0
        self.image = open(IMAGE, 'rb').read()
        uc.mem_map(LINK, SIZE)
        uc.mem_write(LINK, self.image)
        for base, size in ((STACK, 0x100000), (HEAP, 0x1000000), (OS, 0x10000), (DONE, 0x1000)):
            uc.mem_map(base, size)
        uc.mem_write(OS, b'\x70\x47' * 0x8000)
        self.heap = HEAP
        for base, size in ((0xf0000000, 0x6000000), (0xf8000000, 0x1000000), (0xfc000000, 0x1000000)):  # the last one is the image front end
            uc.mmio_map(base, size, self.on_read, base, self.on_write, base)
        uc.reg_write(UC_ARM_REG_C1_C0_2, uc.reg_read(UC_ARM_REG_C1_C0_2) | 0xf << 20)
        uc.reg_write(UC_ARM_REG_FPEXC, 0x40000000)
        uc.hook_add(UC_HOOK_CODE, self.on_os, begin=OS, end=OS + 0xffff)
        uc.hook_add(UC_HOOK_MEM_UNMAPPED, self.on_unmapped)
        self.settings = BackupFile(open(ROOT / 'build/part/Backup.bin', 'rb'))
        self.fault = None
        self.missing = set()

    def setting(self, ident):
        try:
            p = self.settings.getProperty(ident)
            return p.data if hasattr(p, 'data') else p[-1]
        except Exception:
            self.missing.add(ident)
            return None

    def where(self):
        return (self.uc.reg_read(UC_ARM_REG_PC) - LINK) & 0xffffffff

    def on_read(self, uc, offset, size, base):
        addr = base + offset
        word = self.regs.get(addr & ~3, self.fill)
        if addr in self.reads:
            self.polls[addr] += 1
            word = self.reads[addr](self.polls[addr])
        value = word >> 8 * (addr & 3) & (1 << 8 * size) - 1
        self.io.append(('r', addr, size, value, self.where()))
        return value

    def on_write(self, uc, offset, size, value, base):
        addr = base + offset
        if addr & ~0x1ff == 0xf3400000 and addr & 0xf == 8:  # the upper half says which bits of the lower one count (5e0a2e, and the camera reads 0x14 after 0x3c0014)
            self.regs[addr] = self.regs.get(addr, self.fill) & ~(value >> 16) & 0xffff | value & value >> 16
            self.io.append(('w', addr, size, value, self.where()))
            return
        if addr & ~0xf in SET_CLEAR and addr & 0xc:  # +4 sets bits of the register at +0, +8 clears them
            reg = addr & ~0xf
            old = self.regs.get(reg, self.fill)
            self.regs[reg] = old | value if addr & 0xc == 4 else old & ~value
            self.io.append(('w', addr, size, value, self.where()))
            return
        shift, mask = 8 * (addr & 3), (1 << 8 * size) - 1
        self.regs[addr & ~3] = self.regs.get(addr & ~3, self.fill) & ~(mask << shift) & 0xffffffff | (value & mask) << shift
        self.io.append(('w', addr, size, value & mask, self.where()))

    def on_unmapped(self, uc, access, address, size, value, data):
        self.fault = 'bad address %x from %x' % (address, self.where())
        return False

    def on_os(self, uc, address, size, data):
        slot = address - OS
        r = [uc.reg_read(x) for x in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3)]
        name = SLOTS.get(slot & ~1, 'slot%d' % slot)
        self.calls[name] += 1
        result = 0
        if name == 'alloc':
            uc.mem_write(r[1], struct.pack('<I', self.alloc(r[2] + 64)))
        elif name == 'setting_read':
            data = self.setting(r[0])
            if data is None:
                result = 0xffffffff
            else:
                uc.mem_write(r[1], bytes(data))
                result = len(data)
        elif name == 'setting_list':  # (ids ending in a non-id, where each value goes)
            while result < 1024:
                ident, to = (struct.unpack('<I', uc.mem_read(p + 4 * result, 4))[0] for p in r[:2])
                if ident in (0, 0xffffffff) or ident >> 24:
                    break
                uc.mem_write(to, bytes(self.setting(ident) or b'\0')[:4])
                result += 1
        elif name == 'setting_write':  # (owner, id, from): ignored, only reported as done
            result = 1
        elif name in ('setting_get', 'setting_get2'):
            data = self.setting(r[0])
            result = int.from_bytes(data[:4], 'little') if data else 0xffffffff
        elif name in ('send', 'send2'):
            self.messages.append((r[0], bytes(uc.mem_read(r[1], 64)) if r[1] else b'', len(self.io)))
        if self.verbose:
            print('    os %s(%x, %x, %x, %x) = %x' % (name, *r, result))
        uc.reg_write(UC_ARM_REG_R0, result)

    def alloc(self, size, data=b''):
        at, self.heap = self.heap, self.heap + (size + 15 & ~15)
        self.uc.mem_write(at, data.ljust(size, b'\0'))
        return at

    def os_table(self, got_entry):
        """Point the program's operating system table at our trap page. Each slot is its own even address, Thumb bit set."""
        table = self.alloc(0x2000, b''.join(struct.pack('<I', OS + i | 1) for i in range(0, 0x1000, 4)))
        root = self.alloc(64, struct.pack('<16I', *[table] * 16))
        self.uc.mem_write(LINK + got_entry, struct.pack('<I', root))

    def stub(self, offset, function):
        self.stubs[offset] = function
        def hit(uc, address, size, data):
            uc.reg_write(UC_ARM_REG_R0, function(self) or 0)
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
        self.uc.hook_add(UC_HOOK_CODE, hit, begin=LINK + offset, end=LINK + offset + 1)

    def call(self, offset, *args, limit=3000000):
        uc, sp = self.uc, STACK + 0xf0000
        for reg, value in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3), list(args[:4]) + [0] * 4):
            uc.reg_write(reg, value)
        uc.mem_write(sp, struct.pack('<8I', *(list(args[4:12]) + [0] * 8)[:8]))
        uc.reg_write(UC_ARM_REG_SP, sp)
        uc.reg_write(UC_ARM_REG_LR, DONE | 1)
        self.fault, begin = None, len(self.io)
        try:
            uc.emu_start(LINK + offset | 1, DONE, count=limit)
        except UcError as e:
            self.fault = self.fault or '%s at %x' % (e, self.where())
        if not self.fault and uc.reg_read(UC_ARM_REG_PC) & ~1 != DONE:
            self.fault = 'did not finish, at %x' % self.where()
        return uc.reg_read(UC_ARM_REG_R0), self.io[begin:]


def got_slot():
    """Address of the operating system table entry in the program's offset table, from the stub at 1ee70."""
    d = open(IMAGE, 'rb').read()
    lit = struct.unpack_from('<I', d, (0x1ee72 + 4 & ~3) + (struct.unpack_from('<H', d, 0x1ee72)[0] & 0xff) * 4)[0]
    off = struct.unpack_from('<I', d, (0x1ee74 + 4 & ~3) + (struct.unpack_from('<H', d, 0x1ee74)[0] & 0xff) * 4)[0]
    return lit + 0x1ee76 + 4 + off & 0xffffffff


def machine(verbose=False):
    m = Machine(verbose)
    entry = got_slot()
    at = struct.unpack('<I', bytes(m.uc.mem_read(LINK + entry, 4)))[0]
    # The entry holds the address of a structure in the program's own memory, or nothing yet
    m.os_table(entry if not at else entry)
    return m


def show(io, limit=60):
    for kind, addr, size, value, pc in io[:limit]:
        print('    %s %08x%s = %0*x   from %x' % (kind, addr, '' if size == 4 else '.%d' % size, size * 2, value, pc))
    if len(io) > limit:
        print('    ... %d more' % (len(io) - limit))


if __name__ == '__main__':
    m = machine('-v' in sys.argv)
    for item in (x for x in sys.argv[1:] if x != '-v'):
        name, _, rest = item.partition(':')
        args = [m.alloc(int(a[1:])) if a[0] == '@' else int(a, 0) for a in rest.split(',') if a]
        result, io = m.call(int(name, 16), *args)
        writes = [x for x in io if x[0] == 'w']
        print('%s returned %x, %d reads, %d writes, os %s%s' % (item, result, len(io) - len(writes), len(writes), dict(m.calls), ', FAULT ' + m.fault if m.fault else ''))
        show(writes, 40)
