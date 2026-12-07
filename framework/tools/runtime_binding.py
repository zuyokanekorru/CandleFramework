"""Verify the actual default-visible startReg PLT call, without altering runtime binaries."""
from pathlib import Path
import struct
ENTRY = '_ZN7android14AndroidRuntime8startRegEP7_JNIEnv'

class Elf:
    def __init__(self, data):
        self.data = data
        self.require(data[:7] == b'\x7fELF\x02\x01\x01' and len(data) >= 64, 'ELF64 header')
        self.require(struct.unpack_from('<HH', data, 16) == (3, 183), 'AArch64 ET_DYN')
        off, = struct.unpack_from('<Q', data, 40)
        width, count, strings = struct.unpack_from('<HHH', data, 58)
        self.require(width == 64 and count > 0, 'section table')
        self.range(off, width * count)
        self.sections = [struct.unpack_from('<IIQQQQIIQQ', data, off+i*width) for i in range(count)]
        self.require(strings < count, 'section names')
        self.names = self.section_bytes(self.sections[strings])
    @staticmethod
    def require(ok, what):
        if not ok: raise ValueError('Invalid/unsupported ' + what)
    def range(self, off, size):
        self.require(0 <= off <= len(self.data) and 0 <= size <= len(self.data)-off, 'ELF bounds')
    def section_bytes(self, s):
        self.range(s[4], s[5]); return self.data[s[4]:s[4]+s[5]]
    @staticmethod
    def string(data, at):
        if at >= len(data) or at < 0: raise ValueError('ELF string offset')
        end = data.find(b'\0', at)
        if end < 0: raise ValueError('ELF string terminator')
        return data[at:end].decode('ascii')
    def symbols(self, section):
        self.require(section[-1] == 24 and section[5] % 24 == 0 and section[6] < len(self.sections), 'symbol table')
        data = self.section_bytes(section); strings = self.section_bytes(self.sections[section[6]])
        for at in range(0, len(data), 24):
            name, info, other, shndx, value, size = struct.unpack_from('<IBBHQQ', data, at)
            yield self.string(strings, name), info, other, shndx, value, size
    def va_bytes(self, va, size):
        for s in self.sections:
            if s[1] != 8 and s[3] <= va and size <= s[5]-(va-s[3]):
                return self.section_bytes(s)[va-s[3]:va-s[3]+size]
        raise ValueError('Virtual address outside file sections')

def signed(value, bits): return value-(1<<bits) if value & (1<<(bits-1)) else value

def preload_support(runtime: Path):
    try:
        elf = Elf(runtime.read_bytes()); imports = set(); starts = []
        for index, section in enumerate(elf.sections):
            if section[1] == 6:  # DT_SYMBOLIC or DF_SYMBOLIC forbids preemption
                data = elf.section_bytes(section)
                elf.require(len(data) % 16 == 0, 'dynamic table')
                for at in range(0, len(data), 16):
                    tag, value = struct.unpack_from('<QQ', data, at)
                    if tag == 16 or (tag == 30 and value & 2): raise ValueError('symbolic runtime binding')
            if section[1] != 11: continue
            for i, symbol in enumerate(elf.symbols(section)):
                name, info, other, shndx, value, size = symbol
                if name == ENTRY:
                    elf.require(shndx and info >> 4 in (1, 2) and info & 15 == 2 and other & 3 == 0, 'default-visible startReg')
                    imports.add((index, i))
                if name.startswith('_ZN7android14AndroidRuntime5startE') and shndx and size:
                    starts.append((value, size))
        slots = set()
        for s in elf.sections:
            if s[1] != 4: continue
            elf.require(s[-1] == 24 and s[5] % 24 == 0, 'RELA table')
            data = elf.section_bytes(s)
            for at in range(0, len(data), 24):
                offset, info, _ = struct.unpack_from('<QQq', data, at)
                if (s[6], info >> 32) in imports and info & 0xffffffff == 1026: slots.add(offset)
        plt_targets = set()
        for s in elf.sections:
            if elf.string(elf.names, s[0]) not in ('.plt', '.plt.sec'): continue
            data = elf.section_bytes(s)
            for at in range(0, len(data)-15, 4):
                adrp, ldr, _, br = struct.unpack_from('<4I', data, at)
                if adrp & 0x9f00001f != 0x90000010 or ldr & 0xffc003ff != 0xf9400211 or br != 0xd61f0220: continue
                page = (s[3]+at) & ~4095
                imm = ((adrp >> 5) & 0x7ffff) << 2 | ((adrp >> 29) & 3)
                slot = page + (signed(imm,21) << 12) + ((ldr >> 10) & 4095)*8
                if slot in slots: plt_targets.add(s[3]+at)
        for va, size in starts:
            data = elf.va_bytes(va, size)
            for at in range(0, len(data)-3, 4):
                inst, = struct.unpack_from('<I', data, at)
                if inst & 0xfc000000 == 0x94000000 and va+at+(signed(inst&0x3ffffff,26)<<2) in plt_targets:
                    return True, 'verified AndroidRuntime::start -> startReg PLT call'
        return False, 'No verified AndroidRuntime::start -> default-visible startReg PLT call'
    except (OSError, ValueError, struct.error, UnicodeError) as exc:
        return False, str(exc)

if __name__ == '__main__':
    import argparse
    parser = argparse.ArgumentParser(description=__doc__); parser.add_argument('runtime', type=Path)
    ok, reason = preload_support(parser.parse_args().runtime); print(reason); raise SystemExit(0 if ok else 1)
