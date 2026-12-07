"""Validate the two files that actually ship in the arm64 ROM (no Android device needed)."""
from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
import re
import struct
import subprocess
import zipfile
import zlib

SONAME = 'libcandlebootstrap.so'
SYSTEM_LIBS = {'libc.so', 'libdl.so', 'liblog.so', 'libm.so', 'libz.so'}
BOOT_CLASSES = {'Lcom/candle/framework/' + name + ';' for name in
                ('CandleBootstrap', 'NativeModuleHook', 'NativeBridge', 'HookBridge', 'HookHandle',
                 'ProcessInfo', 'ApplicationBindHook', 'SystemServerHook', 'ModuleRegistry', 'ModuleSpec', 'DexKitSupport')} | {
                'Lorg/luckypray/dexkit/DexKitBridge;', 'Lorg/luckypray/dexkit/util/NativeReflect;',
                'Lkotlin/jvm/internal/Intrinsics;', 'Lcom/google/flatbuffers/FlatBufferBuilder;'}


def check(condition, message):
    if not condition:
        raise ValueError(message)


def validate_elf(path: Path):
    data = path.read_bytes()
    check(len(data) >= 64 and data[:7] == b'\x7fELF\x02\x01\x01', 'Expected a little-endian ELF64: ' + str(path))
    kind, machine, version = struct.unpack_from('<HHI', data, 16)
    check((kind, machine, version) == (3, 183, 1), 'Expected an AArch64 shared object (ET_DYN, EM_AARCH64)')
    phoff, = struct.unpack_from('<Q', data, 32)
    ehsize, phsize, n = struct.unpack_from('<HHH', data, 52)
    check(ehsize == 64 and phsize == 56 and n and 64 <= phoff <= len(data) - n * phsize, 'Bad ELF program header table')
    loads = []
    for i in range(n):
        typ, flags, off, va, _, fsize, msize, align = struct.unpack_from('<II6Q', data, phoff + i * phsize)
        if typ == 1:  # PT_LOAD
            check(fsize <= msize and off + fsize <= len(data), 'Invalid ELF load segment')
            check(flags & 3 != 3, 'Writable executable segment')
            check(align >= 16384 and align & (align - 1) == 0 and (va-off) % align == 0, 'ELF not 16 KiB compatible')
            loads.append(flags)
        elif typ == 0x6474E551:  # PT_GNU_STACK
            check(not flags & 1, 'Executable stack')
    check(any(flags & 1 for flags in loads), 'Missing executable ELF load segment')


def validate_jar(path: Path):
    with zipfile.ZipFile(path) as archive:
        check(archive.namelist().count('classes.dex') == 1 and archive.testzip() is None, 'Invalid DEX JAR')
        dex = archive.read('classes.dex')
    check(len(dex) >= 112 and re.fullmatch(rb'dex\n0[0-9]{2}\x00', dex[:8]), 'Invalid classes.dex magic')
    check(struct.unpack_from('<III', dex, 32) == (len(dex), 112, 0x12345678), 'Bad DEX header')
    check(dex[12:32] == hashlib.sha1(dex[32:]).digest() and
          struct.unpack_from('<I', dex, 8)[0] == zlib.adler32(dex[12:]), 'Bad DEX signature/checksum')

    def table(at, width):
        n, off = struct.unpack_from('<II', dex, at)
        check(n > 0 and 112 <= off <= len(dex) - width * n, 'Bad DEX index table')
        return n, off
    ns, so = table(56, 4)
    nt, to = table(64, 4)
    nc, co = table(96, 32)
    classes = set()
    for i in range(nc):
        ti, = struct.unpack_from('<I', dex, co + i * 32)
        check(ti < nt, 'Bad DEX class index')
        si, = struct.unpack_from('<I', dex, to + 4 * ti)
        check(si < ns, 'Bad DEX string index')
        pos, = struct.unpack_from('<I', dex, so + 4 * si)
        for _ in range(5):  # ULEB128 UTF-16 length
            check(pos < len(dex), 'Bad DEX string offset')
            pos += 1
            if not dex[pos-1] & 128:
                break
        else:
            raise ValueError('Bad DEX string length')
        end = dex.find(b'\0', pos)
        check(end >= pos, 'Unterminated DEX class name')
        classes.add(dex[pos:end].decode('ascii', errors='replace'))
    check(not BOOT_CLASSES - classes, 'Framework classes missing from DEX: ' + str(BOOT_CLASSES - classes))


def validate_linkage(path: Path, readelf: Path, soname=None):
    report = subprocess.check_output([str(readelf), '--wide', '--dynamic', '--dyn-syms', str(path)], text=True)
    needed = set(re.findall(r'\(NEEDED\).*?\[(.*?)\]', report))
    check(needed and not needed - SYSTEM_LIBS, 'Unexpected Android dependencies: ' + str(needed))
    if soname:
        check(re.search(r'\(SONAME\).*?\[' + re.escape(soname) + r'\]', report), 'Incorrect SONAME')
    check(not re.search(r'\((?:TEXTREL|RPATH|RUNPATH)\)', report), 'Unexpected relocations or search path')
    check('BIND_NOW' in report or re.search(r'FLAGS_1.*NOW', report), 'Missing immediate binding')
    exports = set(re.findall(r'\bFUNC\s+GLOBAL\s+DEFAULT\s+\d+\s+(\S+)\s*$', report, re.M))
    if path.name == SONAME:
        check('_ZN7android14AndroidRuntime8startRegEP7_JNIEnv' in exports, 'Missing startReg interposer')
        check('JNI_CreateJavaVM' not in exports, 'Obsolete VM interposer')
    elif path.name == 'libdexkit.so':
        jni = {e for e in exports if e.startswith('Java_org_luckypray_dexkit_')}
        check(len(jni) == 35, 'DexKit native ABI changed: ' + str(len(jni)))
    return {'needed': sorted(needed), 'exports': sorted(exports)}

def validate_bundle(jar, lib, dexkit, launcher):
    validate_jar(jar)
    for path in (lib, dexkit, launcher): validate_elf(path)
    entry, = struct.unpack_from('<Q', launcher.read_bytes(), 24)
    check(entry != 0, 'Launcher is not an executable PIE')

if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--artifacts', type=Path, required=True)
    parser.add_argument('--readelf', type=Path, required=True)
    a = parser.parse_args(); out = a.artifacts
    validate_bundle(out/'candle-framework.jar', out/SONAME, out/'libdexkit.so', out/'candle-zygote64')
    for name in (SONAME, 'libdexkit.so', 'candle-zygote64'):
        print(name, validate_linkage(out/name, a.readelf, name if name.endswith('.so') else None)['needed'])
    print('DEX checksums/classes and all AArch64 ELF/16 KiB segments verified.')
