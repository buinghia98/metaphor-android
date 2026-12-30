#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""A tiny synthetic fake PKG (and a "retail" one) with random data, for testing ps4-pkg-tool and the app's unpacking.

  make_fake_pkg.py <keys.h of ps4-pkg-tools> <out dir> [TITLE_ID CATEGORY APP_VER CONTENT_ID]

The public moduli are read from the tool's own keys.h at run time (nothing of them is kept here). AES goes through the
openssl command. Writes <out>/fake.pkg, <out>/retail.pkg (its image key does not open) and <out>/expect/ (the files)."""
import hashlib, hmac, os, re, struct, subprocess, sys

BLOCK = 0x10000

def modulus(keys, cls):
    body = keys[keys.index('class ' + cls):]
    m = re.search(r'Modulus\[\]\s*=\s*\{(.*?)\}', body, re.S).group(1)
    return int.from_bytes(bytes(int(x, 16) for x in re.findall(r'0x([0-9A-Fa-f]{1,2})', m)), 'big')

def rsa(n, msg):
    pad = bytes(b % 255 + 1 for b in os.urandom(256 - 3 - len(msg)))
    return pow(int.from_bytes(b'\0\2' + pad + b'\0' + msg, 'big'), 65537, n).to_bytes(256, 'big')

def aes(mode, key, data, iv=None):
    cmd = ['openssl', 'enc', '-aes-128-' + mode, '-nopad', '-K', key.hex()] + (['-iv', iv.hex()] if iv else [])
    return subprocess.run(cmd, input=data, stdout=subprocess.PIPE, check=True).stdout

def xor(a, b):
    return (int.from_bytes(a, 'little') ^ int.from_bytes(b, 'little')).to_bytes(len(a), 'little')

def xts(data_key, tweak_key, data, first_sector):
    sectors = len(data) // 0x1000
    starts = aes('ecb', tweak_key, b''.join((first_sector + i).to_bytes(16, 'little') for i in range(sectors)))
    tweaks = bytearray()
    for i in range(sectors):
        t = int.from_bytes(starts[16 * i:16 * i + 16], 'little')
        for _ in range(256):
            tweaks += t.to_bytes(16, 'little')
            t = ((t << 1) & ((1 << 128) - 1)) ^ (0x87 if t >> 127 else 0)
    return xor(aes('ecb', data_key, xor(data, bytes(tweaks))), bytes(tweaks))

def sfo(values):
    keys, data, entries = b'', b'', b''
    for k, v in values.items():
        raw = v.encode() + b'\0'
        entries += struct.pack('<HHIII', len(keys), 0x0204, len(raw), len(raw), len(data))
        keys += k.encode() + b'\0'
        data += raw
    key_start = 20 + len(entries)
    data_start = (key_start + len(keys) + 3) & ~3
    return b'\0PSF' + struct.pack('<IIII', 0x101, key_start, data_start, len(values)) + entries + keys + b'\0' * (data_start - key_start - len(keys)) + data

def dirent(ino, kind, name):
    size = (16 + len(name) + 1 + 7) & ~7
    return struct.pack('<iiii', ino, kind, len(name), size) + name.encode().ljust(size - 16, b'\0')

def inode(mode, size, blocks, loc):
    # Mode, Nlink, Flags, Size, SizeCompressed, 4 times, 4 nsec, Uid, Gid, Unk1, Unk2, Blocks, loc: 0xA8 bytes
    return struct.pack('<HHIqq4q6IQQII', mode, 1, 0, size, size, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, blocks, loc).ljust(0xA8, b'\0')

def build(files, keys, title, category, version, content_id, retail):
    blocks = []
    names = list(files)
    inodes = [inode(0x4000, 0, 1, 0), inode(0x8000, 0, 1, 2), inode(0x4000, 0, 1, 3)]
    loc = 4
    for name in names:
        count = (len(files[name]) + BLOCK - 1) // BLOCK
        inodes.append(inode(0x8000, len(files[name]), count, loc))
        loc += count
    superblock = bytearray(BLOCK)
    struct.pack_into('<I', superblock, 0x30, len(inodes))
    fpt = dirent(1, 2, 'flat_path_table') + dirent(2, 3, 'uroot')
    uroot = dirent(2, 4, '.') + dirent(1, 5, '..') + b''.join(dirent(3 + i, 2, n) for i, n in enumerate(names))
    blocks = [bytes(superblock), b''.join(inodes).ljust(BLOCK, b'\0'), fpt.ljust(BLOCK, b'\0'), uroot.ljust(BLOCK, b'\0')]
    for name in names:
        d = files[name]
        for at in range(0, len(d), BLOCK):
            blocks.append(d[at:at + BLOCK].ljust(BLOCK, b'\0'))
    # PFSC: the header, the block offsets, then the blocks from +0x10000
    offsets = [BLOCK * (i + 1) for i in range(len(blocks) + 1)]
    head = struct.pack('<iiiiqqQq', 0x43534650, 0, 0, BLOCK, BLOCK, 0x400, BLOCK, BLOCK * len(blocks))
    pfsc = (head.ljust(0x400, b'\0') + struct.pack('<%dq' % len(offsets), *offsets)).ljust(BLOCK, b'\0') + b''.join(blocks)
    image = bytearray(0x20000) + pfsc + bytearray(0x20000)
    cache = 0x38000
    seed = os.urandom(16)
    ekpfs = os.urandom(32)
    mac = hmac.new(ekpfs, struct.pack('<I', 1) + seed, hashlib.sha256).digest()
    encrypted = bytes(image[:0x1000]) + xts(mac[16:32], mac[:16], bytes(image[0x1000:]), 1)
    encrypted = bytearray(encrypted)
    encrypted[0x370:0x380] = seed

    sfo_bytes = sfo({'TITLE_ID': title, 'APP_VER': version, 'CATEGORY': category, 'CONTENT_ID': content_id})
    dk3 = os.urandom(32)
    dk3_n, fake_n = modulus(keys, 'PkgDerivedKey3Keyset'), modulus(keys, 'FakeKeyset')
    entry_keys = os.urandom(32) + os.urandom(7 * 32) + os.urandom(3 * 256) + rsa(dk3_n, dk3) + os.urandom(3 * 256)
    TABLE, ENTRY_KEYS, IMAGE_KEY, SFO, PFS = 0x1000, 0x2000, 0x2900, 0x2b00, 0x10000
    table = [(0x10, ENTRY_KEYS, len(entry_keys)), (0x20, IMAGE_KEY, 256), (0x1000, SFO, len(sfo_bytes))]
    raw = [struct.pack('>IIIIII', i, 0, 0, 0, off, size) for i, off, size in table]
    ivkey = hashlib.sha256(raw[1] + bytes(8) + dk3).digest()
    img_key = os.urandom(256) if retail else rsa(fake_n, ekpfs)
    image_key = aes('cbc', ivkey[16:32], img_key, ivkey[:16])

    out = bytearray(PFS) + encrypted
    for i, r in enumerate(raw):
        out[TABLE + 32 * i:TABLE + 32 * i + 24] = r
    out[ENTRY_KEYS:ENTRY_KEYS + len(entry_keys)] = entry_keys
    out[IMAGE_KEY:IMAGE_KEY + 256] = image_key
    out[SFO:SFO + len(sfo_bytes)] = sfo_bytes
    out[0:4] = b'\x7fCNT'
    struct.pack_into('>I', out, 0x10, len(table))
    struct.pack_into('>I', out, 0x18, TABLE)
    cid = content_id.encode()
    out[0x40:0x40 + len(cid)] = cid
    struct.pack_into('>Q', out, 0x410, PFS)
    struct.pack_into('>Q', out, 0x418, len(encrypted))
    struct.pack_into('>Q', out, 0x430, len(out))
    struct.pack_into('>I', out, 0x43C, cache)
    return bytes(out)

def main():
    keys = open(sys.argv[1]).read()
    out = sys.argv[2]
    title, category, version, content_id = sys.argv[3:7] if len(sys.argv) > 3 else ('CUSA00000', 'gd', '01.00', 'XX0000-CUSA00000_00-SYNTHETIC0000000')
    os.makedirs(os.path.join(out, 'expect'), exist_ok=True)
    files = {'eboot.bin': os.urandom(100), 'base.cpk': os.urandom(5 * BLOCK + 123), 'empty.dat': b''}
    for n, d in files.items():
        open(os.path.join(out, 'expect', n), 'wb').write(d)
    for name, retail in (('fake.pkg', False), ('retail.pkg', True)):
        open(os.path.join(out, name), 'wb').write(build(files, keys, title, category, version, content_id, retail))

if __name__ == '__main__':
    main()
