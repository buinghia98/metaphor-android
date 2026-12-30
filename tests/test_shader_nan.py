#!/usr/bin/env python3
# NaN and overflow rules of the translation (Profile::gcn_nan_rules): one hand-assembled pixel
# program (no game data) through tools/shader_host, its SPIR-V checked with the rules on and off.
# Build first: tools/shader_host/build.sh. Needs spirv-dis.
import os
import struct
import subprocess
import sys
import tempfile

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = os.path.join(root, "out", "shader-host", "shader-host")


def vop2(op, dst, src0, src1):
    return op << 25 | dst << 17 | src1 << 9 | (256 + src0)


def vop3(op, dst, src0, src1, clamp=0):
    return [0xD0000000 | op << 17 | clamp << 11 | dst, (256 + src0) | (256 + src1) << 9]


body = []
for chan in range(4):  # v0..v3 = attribute 0
    body += [0xC8000000 | chan << 18 | chan << 8, 0xC8010001 | chan << 18 | chan << 8]
body += [
    *vop3(0x108, 4, 0, 1, clamp=1),  # v_mul_f32 v4, v0, v1 clamp
    vop2(15, 5, 2, 3),               # v_min_f32 v5, v2, v3
    vop2(16, 6, 2, 3),               # v_max_f32 v6, v2, v3
    vop2(47, 7, 4, 5),               # v_cvt_pkrtz_f16_f32 v7, v4, v5
    vop2(47, 8, 6, 0),               # v_cvt_pkrtz_f16_f32 v8, v6, v0
    0xF8001C0F, 0x00000807,          # exp mrt0 compr done vm, v7, v8
    0xBF810000,                      # s_endpgm
]
code = [0xBEEB03FF, 0] + body
if len(code) % 2:
    code.append(0xBF800000)  # s_nop
code[1] = len(code) // 2 - 1

# Gnmx header: magic, version 7.0, type 2 (pixel), common data, twelve registers (RSRC1 with
# DX10_CLAMP, one interpolated input, FP16 export to target 0).
header = b"Shdr" + struct.pack("<HHII", 7, 0, 2, 0) + struct.pack("<II", 0, 0)
header += struct.pack("<12I", 0, 0, 0x2C0042, 0x18, 0, 4, 2, 2, 1, 0, 0x10, 0xF)
header += struct.pack("<I", 0)  # input semantic
program = struct.pack("<%dI" % len(code), *code)
trailer = b"OrbShdr" + struct.pack("<BIBBBBQI", 7, 0 << 2 | len(program) << 8, 0, 0, 0, 0, 2, 0)


def translate(tmp, rules):
    path = os.path.join(tmp, "program.bin")
    with open(path, "wb") as f:
        f.write(bytes(16) + header + program + trailer + bytes(8))
    out = os.path.join(tmp, rules)
    os.mkdir(out)
    env = dict(os.environ, BB_SHADER_NAN=rules)
    run = subprocess.run([host, "--only", "0", "--spv", "--out", out, path], env=env,
                         capture_output=True, text=True, timeout=60)
    if run.returncode or not run.stdout.startswith("ok"):
        sys.exit("translation failed: " + run.stdout + run.stderr)
    module = os.path.join(out, os.listdir(out)[0])
    return subprocess.run(["spirv-dis", module], capture_output=True, text=True,
                          check=True).stdout


with tempfile.TemporaryDirectory() as tmp:
    on, off = translate(tmp, "1"), translate(tmp, "0")

failures = []


def expect(condition, what):
    if not condition:
        failures.append(what)


expect(" NMin " in on and " NMax " in on, "V_MIN/V_MAX are NMin/NMax")
expect(" FMin " not in on and " FMax " not in on, "no FMin/FMax left")
expect("OpIsNan" in on, "the clamp modifier tests for NaN")
expect("65504" in on, "PKRTZ keeps finite values within 65504")
expect(" FMin " in off and " FMax " in off, "BB_SHADER_NAN=0: FMin/FMax as before")
expect("OpIsNan" not in off and "65504" not in off, "BB_SHADER_NAN=0: no new tests")
print("\n".join("FAIL: " + f for f in failures) or "ok")
sys.exit(bool(failures))
