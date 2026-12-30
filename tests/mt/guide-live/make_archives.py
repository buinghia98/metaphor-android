# SPDX-License-Identifier: GPL-3.0-or-later
"""Made-up archives in the form of the game's, for bb-guide: make_archives.py GAME_DIR UPDATE_DIR. Nothing in them is the game's."""
import hashlib, pathlib, struct, sys

def table(columns, rows, scrambled):
    """A CRI @UTF table: columns [(name, kind)], kind 4 (u32), 6 (u64) or 10 (text)."""
    text, places = bytearray(b'\0'), {}
    def word(s):
        if s not in places: places[s] = len(text); text.extend(s.encode() + b'\0')
        return places[s]
    head = b''.join(bytes([0x50 | k]) + struct.pack('>I', word(n)) for n, k in columns)
    body = b''.join(b''.join(struct.pack('>Q' if k == 6 else '>I', word(v) if k == 10 else v) for v, (_, k) in zip(r, columns)) for r in rows)
    rows_at, size = 32 + len(head), sum(8 if k == 6 else 4 for _, k in columns)
    d = b'@UTF' + struct.pack('>IHHIII', 0, 0, rows_at - 8, rows_at + len(body) - 8, 0, 0) + struct.pack('>HHI', len(columns), size, len(rows)) + head + body + bytes(text)
    if scrambled:
        with_, out = 0x5f, bytearray()
        for b in d: out.append(b ^ with_); with_ = with_ * 0x15 & 255
        d = bytes(out)
    return d

def packed(d):
    """CRILAYLA with nothing but single bytes and one run at the end."""
    rest, bits = d[256:], ''
    end = len(rest)
    while end > 0:
        n = 0   # a run that repeats what lies three places on
        while n < 7 and end - 1 - n >= 0 and end - 1 - n + 3 < len(rest) and rest[end - 1 - n] == rest[end - 1 - n + 3]: n += 1
        if n >= 3 and n - 3 < 3: bits += '1' + '0' * 13 + format(n - 3, '02b'); end -= n
        else: end -= 1; bits += '0' + format(rest[end], '08b')
    bits += '0' * (-len(bits) % 8)
    p = bytes(int(bits[i:i + 8], 2) for i in range(0, len(bits), 8))[::-1]
    return b'CRILAYLA' + struct.pack('<II', len(rest), len(p)) + p + d[:256]

def archive(path, files, scrambled):
    content, rows = bytearray(), []
    for name, data, pack in files:
        held = packed(data) if pack else data
        folder, file = name.rsplit('/', 1)
        rows.append((folder, file, len(held), len(data), 0x800 + len(content)))
        content += held
    toc = table([('DirName', 10), ('FileName', 10), ('FileSize', 4), ('ExtractSize', 4), ('FileOffset', 6)], rows, scrambled)
    head = table([('TocOffset', 6), ('ContentOffset', 6)], [(0x800 + len(content), 0x800)], scrambled)
    # FileOffset counts from the content here: the smaller of the two places
    rows = [(a, b, c, d, e - 0x800) for a, b, c, d, e in rows]
    toc = table([('DirName', 10), ('FileName', 10), ('FileSize', 4), ('ExtractSize', 4), ('FileOffset', 6)], rows, scrambled)
    first = (b'CPK \xff\0\0\0' + struct.pack('<Q', len(head)) + head).ljust(0x800, b'\0')
    path.write_bytes(first + content + b'TOC \xff\0\0\0' + struct.pack('<Q', len(toc)) + toc)

def put(r, at, *words):
    for i, w in enumerate(words): struct.pack_into('<H', r, at + 2 * i, w)
def md5(s): return hashlib.md5(s.encode()).digest()
def message(*pairs): return ('\ufeff// made up\n' + ''.join(f'#N "1"\n@{n}\r\n{{\n{t}\n<WAIT>\n}}\n\n' for n, t in pairs)).encode()

def enemies(level):
    d = bytearray(100 * 5)
    for i, hp, skills in ((1, 70000, (1, 2, 1)), (2, 30, ()), (3, 0, ()), (4, 9, (3,))):
        put(d, 100 * i + 4, level + i); struct.pack_into('<I', d, 100 * i + 8, hp); put(d, 100 * i + 12, 90 + i); put(d, 100 * i + 22, *skills)
    return bytes(d) + bytes(7)   # what is over is empty

game, update = map(pathlib.Path, sys.argv[1:3])
game.mkdir(parents=True), update.mkdir(parents=True)
aff = bytearray(38 * 5)
for c, kind in enumerate((8, 16, 1, 2, 4, 0, 8 | 0x20)): aff[38 + 2 * c + 1] = kind
skill = b''.join(struct.pack('<H', 3) + md5(f'SK_{i}') + md5('') for i in range(4))
ids = b'ENEM' + bytes(12) + b''.join(md5(f'EN_{i}') + bytes(2) for i in range(5))
fights = bytearray(28 * 3); put(fights, 28 + 8, 1, 0, 2)
week = [(f'System_General_Week_0{i}', f'W{i}') for i in range(1, 6)] + [(f'System_General_Time_0{i}', f'T{i}') for i in range(1, 8)]
T = 'COMMON/battle/table/'
archive(game / 'initial.cpk', [
    (T + 'Enemy.TBL', enemies(10), False), (T + 'EnemyAffinity.TBL', bytes(aff), False), (T + 'Skill.TBL', skill, False), (T + 'Encount.TBL', bytes(fights), False),
    ('COMMON/init/data/EnemyID.bin', ids, False), ('other/thing.bin', b'x' * 50, False),
    ('EN/message/EnemyName.msg', message(('EN_1', 'Ann "the <i>Big</i>"  one'), ('EN_2', 'Bo\\b'), ('EN_3', 'Nobody'), ('XX', 'y' * 300 + 'abcabcabcabc')), True),
    ('EN/message/system/Skill_Message_1.msg', message(('SK_1', 'Poke'), ('SK_2', 'Shout')), False),
    ('EN/message/system/System_General.msg', message(*week), False),
    ('DE/message/EnemyName.msg', message(('EN_1', 'Änne'), ('EN_4', 'Vier')), False)], True)
archive(update / 'patch.cpk', [(T + 'Enemy.TBL', enemies(20), True)], False)

# For bb-guide --buttons: a sheet of one colour, and an effect file with four flat meshes, the last two of them the prompt's.
dds = bytearray(148 + 128 * 128 * 16); dds[:4] = b'DDS '; struct.pack_into('<2I', dds, 12, 512, 512); dds[84:88] = b'DX10'; struct.pack_into('<I', dds, 128, 98)
for i in range(148, len(dds), 16): dds[i] = 0x40   # mode 6, all black
pack = bytearray(304); pack[:4] = b'PACK'; struct.pack_into('<I', pack, 8, 1); struct.pack_into('<I', pack, 16 + 256, len(dds)); struct.pack_into('<I', pack, 16 + 280, 304)
def word(n): return struct.pack('<H', len(n)) + n
def material(n, *colour): return word(n) + struct.pack('<2I4f', 0x1234, 3, *colour, 1)
def mesh(n, corners, triangles):
    list_ = [k for t in range(triangles) for k in (0, t % (corners - 2) + 1, t % (corners - 2) + 2)]
    return (struct.pack('<3IHI5x', 0x1e, 2, triangles, 1, corners) + struct.pack(f'<{3 * corners}f', *(k / 1000 for k in range(3 * corners))) +
            struct.pack(f'<{3 * triangles}H', *list_) + word(n) + b'\1' * 41)
names = (b'bk', b'wt'), (b'sign', b'disk')
effect = b'junk' + b''.join(b''.join(material(n, .1, .2 * k + .1 * j, .3) for k, n in enumerate(two)) +
                            b''.join(mesh(n, 5 + k + 2 * j, 4 + k + 2 * j) for k, n in enumerate(two)) for j, two in enumerate(names))
archive(game / 'base.cpk', [('COMMON/ui/ss/button.apk', bytes(pack + dds), False), ('COMMON/effect/icon/xbox_icon_0061.epl', effect, False)], True)
(game.parent / 'sheet').mkdir()
archive(game.parent / 'sheet' / 'base.cpk', [('COMMON/ui/ss/button.apk', bytes(pack + dds), False), ('COMMON/effect/icon/xbox_icon_0061.epl', effect[:700], False)], True)
