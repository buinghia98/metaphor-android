#!/usr/bin/env python3
# Runs tools/shader_host over one hand-assembled compute program holding the Neo instructions the
# recompiler was taught (no game data). Build first: tools/shader_host/build.sh
import os
import struct
import subprocess
import sys
import tempfile

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = os.path.join(root, "out", "shader-host", "shader-host")

body = [
    0x996A84C2,              # s_pack_ll_b32_b16 vcc_lo, -2, 4
    0x7D1A1A80,              # v_cmp_ne_i16 vcc, 0, v13
    0x7C000000 | 237 << 17 | 1 << 9 | 0x100,  # v_cmp_neq_f16 vcc, v0, v1
    0x7E08A306,              # v_cvt_f16_i16 v4, v6
    0x7E000000 | 1 << 17 | 84 << 9 | 269,     # v_rcp_f16 v1, v13
    0xD2830002, 0x040A0312,  # v_mad_f16 v2
    0xD21B0013, 0x00022104,  # v_add_nc_i16 v19
    0xD2210010, 0x00022F0E,  # v_sub_co_u32 v16 (no carry)
    0xBF810000,              # s_endpgm
]
code = [0xBEEB03FF, 0] + body
if len(code) % 2:
    code.append(0xBF800000)  # s_nop
code[1] = len(code) // 2 - 1  # the trailer is (imm + 1) * 8 bytes from the start

# Gnmx header: magic, version 7.0, type, one dword of nothing, common data, seven registers.
header = b"Shdr" + struct.pack("<HHII", 7, 0, 4, 0) + struct.pack("<II", 0, 0)
header += struct.pack("<7I", 0, 0, 0x2C0081, 0x9C, 64, 1, 1)
program = struct.pack("<%dI" % len(code), *code)
trailer = b"OrbShdr" + struct.pack("<BIBBBBQI", 7, 4 << 2 | len(program) << 8, 0, 0, 0, 0, 1, 0)

with tempfile.TemporaryDirectory() as tmp:
    path = os.path.join(tmp, "program.bin")
    with open(path, "wb") as f:
        f.write(bytes(16) + header + program + trailer + bytes(8))
    run = subprocess.run([host, "--only", "0", path], capture_output=True, text=True, timeout=60)
    print(run.stdout.splitlines()[0] if run.stdout else run.stderr)
    sys.exit(0 if run.returncode == 0 and run.stdout.startswith("ok") else 1)
