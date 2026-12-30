#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What the Metaphor APK must hold and must not.   check_apk.py <apk> [present|absent: the runtime]"""
import io, pathlib, sys, tarfile, zipfile
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2] / 'tools/mt'))
from aot_stamp import symbols   # noqa: E402 (run with -I: the path is set here)

apk = zipfile.ZipFile(sys.argv[1])
names = set(apk.namelist())
need = ['AndroidManifest.xml', 'classes.dex', 'lib/arm64-v8a/libbbrecomp.so', 'lib/arm64-v8a/libbbpresent.so', 'assets/runtime.payload',
        'assets/runtime.sha256', 'assets/recomp/VERSION', 'assets/recomp/bundle/helpers-aarch64.o', 'assets/recomp/bundle/libbbcpu-stub.so',
        'assets/recomp/bundle/libm.so', 'assets/recomp/bundle/libclang_rt.builtins-aarch64-android.a', 'assets/THIRD_PARTY_LICENSES.txt']
missing = [n for n in need if n not in names]
tar = tarfile.open(fileobj=io.BytesIO(apk.read('assets/runtime.payload')))
members = tar.getnames()
present = sys.argv[2:3] == ['present']
runtime = ['metaphor/bionic/bin/metaphor-game'] + [f'metaphor/bionic/lib/lib{n}.so' for n in ('bbcpu', 'bbgpu', 'bloodframe', 'c++_shared')]
for n in ['metaphor/run-bionic.sh', 'metaphor/metaphor.default.ini', 'metaphor/bionic/bin/bb-prepare', 'metaphor/bionic/bin/bb-guide', 'metaphor/bionic/bin/ps4-pkg-tool',
          'metaphor/bionic/bin/kgsl-chip-id', 'metaphor/licenses/ps4-pkg-tool.NOTICE'] + (runtime if present else []):
    if n not in members: missing.append('runtime:' + n)
if 'assets/drivers/Turnip_Gen8_V41_patched.zip' not in names: missing.append('assets/drivers/Turnip_Gen8_V41_patched.zip')
def banned(n):
    """Names of what is made from the game, or is the player's own."""
    base = n.rsplit('/', 1)[-1].lower()
    return base.startswith(('._', 'boot-linked', 'boot.bin', 'libmtaot', 'libbbaot')) \
        or base in ('lossless.dll', 'eboot.bin', 'eboot.elf', 'param.sfo', 'content.bin') \
        or base.endswith(('.prx', '.cpk', '.keystore', '.pkg'))
bad = [n for n in list(names) + members if banned(n)]
# nothing may lie in a data/ or game/ folder of the runtime (empty folders are fine)
bad += [m.name for m in tar.getmembers() if not m.isdir() and m.name.startswith(('metaphor/data/', 'metaphor/game/', 'metaphor/aot/', 'data/', 'game/'))]
home = str(pathlib.Path.home()).encode() + b'/'
def files():
    for n in names:
        if n != 'assets/runtime.payload': yield n, apk.read(n)
    for m in tar.getmembers():
        if m.isfile(): yield 'runtime:' + m.name, tar.extractfile(m).read()
leaks = []
for n, data in files():
    if home in data: leaks.append(n)
    # by content, whatever the name: a game image, a PS4 executable, a translated game, or a file the drive lost
    if data[:7] == b'BBPROBE' or data[:4] in (b'O\x15=\x1d', b'BBCO') or 'bbr_units' in symbols(data): bad.append(n)
    if n.endswith(('.so', 'metaphor-game', 'bb-prepare', 'bb-guide', 'ps4-pkg-tool')) and data[:4] != b'\x7fELF': missing.append(n + ' (not an ELF file)')
# the game's text entry and its input: the keyboard is in the app, and the launch script names the files both sides use
dex = b''.join(apk.read(n) for n in names if n.endswith('.dex'))
for cls in (b'Lcom/ducvd89/metaphor/MtKeyboard;', b'Lcom/ducvd89/metaphor/MtIme;', b'ime.request', b'Lcom/ducvd89/metaphor/MtNotice;', b'dialog.request', b'android-pad.state',
            b'Lcom/ducvd89/metaphor/SaveFolder;', b'Lcom/ducvd89/metaphor/SavesPage;', b'Lcom/ducvd89/metaphor/Updates;', b'Lcom/ducvd89/metaphor/UpdateReceiver;'):
    if cls not in dex: missing.append('classes.dex: ' + cls.decode())
# the updater asks a public repository without a key; none may be in the app
for key in (b'ghp_', b'gho_', b'github_pat_'):
    if key in dex: bad.append('a GitHub key in classes.dex')
script = tar.extractfile('metaphor/run-bionic.sh').read().decode() if 'metaphor/run-bionic.sh' in members else ''
for var in ('BB_IME_FILE', 'BB_DIALOG_FILE', 'BB_PAD_FILE', 'BB_ANDROID_INPUT', 'BB_FPS_LIMIT', 'BB_UPSCALER', 'BB_UPSCALE_PRESET', 'BB_LSFG_STATE_FILE', 'BB_GUIDE_STATE_FILE'):
    if var not in script: missing.append('run-bionic.sh: ' + var)
if missing: print('missing:', ', '.join(missing))
if bad: print('must not be there:', ', '.join(bad))
if leaks: print('names a home folder of this computer:', ', '.join(leaks))
if missing or bad or leaks: sys.exit(1)
print(f'PASS: {len(names)} entries, runtime archive {len(members)} entries')
