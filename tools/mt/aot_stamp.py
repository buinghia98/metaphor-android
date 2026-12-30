#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Writes libmtaot.json, the description the app wants beside a libmtaot.so that was made on a computer (the build on the
phone writes its own). Reads the library past the file cache.

  aot_stamp.py <libmtaot.so> <libmtaot.json> [boot-linked.bin: its image must be the one the library was made from]"""
import hashlib, json, os, struct, sys
try:
    import fcntl
except ImportError:
    fcntl = None

def read(path):
    fd = os.open(path, os.O_RDONLY)
    try:
        if fcntl and sys.platform == 'darwin': fcntl.fcntl(fd, 48, 1)   # F_NOCACHE
        parts = []
        while True:
            b = os.read(fd, 1 << 22)
            if not b: return b''.join(parts)
            parts.append(b)
    finally:
        os.close(fd)

def symbols(data):
    """{name: (value, size)} of the defined dynamic symbols of a 64-bit little-endian ELF; {} for anything else."""
    if data[:6] != b'\x7fELF\x02\x01' or len(data) < 64: return {}
    shoff, = struct.unpack_from('<Q', data, 40)
    shentsize, shnum = struct.unpack_from('<HH', data, 58)
    if not shoff or shentsize != 64 or shoff + shnum * 64 > len(data): return {}
    sections = [struct.unpack_from('<IIQQQQIIQQ', data, shoff + i * 64) for i in range(shnum)]
    found = {}
    for s in sections:
        if s[1] != 11: continue
        strings = sections[s[6]]
        for at in range(s[4], s[4] + s[5], 24):
            name, _, _, shndx, value, size = struct.unpack_from('<IBBHQQ', data, at)
            if not shndx: continue
            start = strings[4] + name
            found[data[start:data.index(0, start)].decode('ascii', 'replace')] = (value, size)
    return found

def value(data, syms, name, fmt):
    address, _ = syms[name]
    phoff, = struct.unpack_from('<Q', data, 32)
    phentsize, phnum = struct.unpack_from('<HH', data, 54)
    for i in range(phnum):
        kind, _, offset, vaddr, _, filesz = struct.unpack_from('<IIQQQQ', data, phoff + i * phentsize)
        if kind == 1 and vaddr <= address < vaddr + filesz:
            return struct.unpack_from(fmt, data, offset + address - vaddr)[0]
    raise SystemExit(f'{name} is not in a loaded segment')

def image_hash(boot):
    """bb-recomp's hash of the memory image inside a boot-linked.bin (NativeCpu.imageHash)."""
    if boot[:8] != b'BBPROBE5': raise SystemExit('not a BBPROBE5 game image')
    size, = struct.unpack_from('<Q', boot, 8)
    h = 1469598103934665603
    for b in memoryview(boot)[len(boot) - size:]:
        h = ((h ^ b) * 0x100000001b3) & 0xffffffffffffffff
    return h

def main():
    so, out = sys.argv[1], sys.argv[2]
    data = read(so)
    syms = symbols(data)
    need = ['bbr_units', 'bbr_unit_count', 'bbr_func_count', 'bbr_abi_version', 'bbr_abi_flags', 'bbr_image_hash']
    missing = [n for n in need if n not in syms]
    if missing: raise SystemExit(f'{so} is not a translated library (missing {", ".join(missing)})')
    h = value(data, syms, 'bbr_image_hash', '<Q')
    if len(sys.argv) > 3 and image_hash(read(sys.argv[3])) != h:
        raise SystemExit('the library was not made from that game image')
    info = {'format': 1, 'kind': 'bb-recomp-aot', 'tool': 'aot_stamp.py', 'abi_version': value(data, syms, 'bbr_abi_version', '<I'),
            'abi_flags': value(data, syms, 'bbr_abi_flags', '<Q'), 'game_id': 'CUSA47038', 'game_version': '01.09',
            'game_title': 'Metaphor: ReFantazio', 'image_hash': f'{h:016x}', 'so_sha256': hashlib.sha256(data).hexdigest(),
            'so_size': len(data), 'unit_count': value(data, syms, 'bbr_unit_count', '<Q'),
            'function_count': value(data, syms, 'bbr_func_count', '<Q')}
    with open(out, 'w') as f:
        json.dump(info, f, indent=2); f.write('\n')
        f.flush(); os.fsync(f.fileno())
    if json.loads(read(out)) != info: raise SystemExit(f'{out} does not read back')
    print(f"{out}: ABI {info['abi_version']}, {info['unit_count']} units, image {info['image_hash']}, {len(data)} bytes")

if __name__ == '__main__':
    main()
