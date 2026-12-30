#!/usr/bin/env bash
# Builds the host program that runs a game's GCN shaders through gpu/shadps4/shader_recompiler on
# the Mac (no GPU, no game run). Needs clang++, boost, fmt, magic_enum, robin-map, xxhash and
# spirv-tools (Homebrew). Objects and program go to out/shader-host. BB_HOST_JOBS (3).
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
out=${BB_HOST_OUT:-$root/out/shader-host}
prefix=$(brew --prefix)
sirit=$root/gpu/third_party/sirit
ps=$root/gpu/shadps4
mkdir -p "$out"
flags=(-std=c++23 -O1 -g0 -DNDEBUG -DMAGIC_ENUM_NO_CHECK_OUT_OF_RANGE -Wno-deprecated-declarations
    -I"$root/tools/shader_host/compat" -I"$root/gpu/shim" -I"$root/gpu" -I"$ps" -I"$root/gpu/third_party/gcn/include"
    -I"$root/gpu/third_party/half/include" -I"$sirit/include" -I"$sirit/src"
    -I"$sirit/externals/SPIRV-Headers/include" -isystem "$prefix/include")
sources=()
while IFS= read -r f; do sources+=("$f"); done < <(find "$ps/shader_recompiler" "$sirit/src" \
    -name '*.cpp' | sort)
sources+=("$ps/video_core/amdgpu/pixel_format.cpp" "$root/tools/shader_host/host.cpp"
    "$root/tools/shader_host/stubs.cpp")
# Opcode names from the decoder's own enum (magic_enum's names come out shifted for it).
sed -n '/^enum class Opcode : u32 {/,/^};/p' "$ps/shader_recompiler/frontend/opcodes.h" |
    sed -nE 's/^ *([A-Z][A-Z0-9_]*) = .*/{Shader::Gcn::Opcode::\1, "\1"},/p' >"$out/gcn_names.inc.new"
cmp -s "$out/gcn_names.inc.new" "$out/gcn_names.inc" 2>/dev/null || mv "$out/gcn_names.inc.new" "$out/gcn_names.inc"
flags+=(-I"$out")
pids=()
objects=()
for s in "${sources[@]}"; do
    n=${s#"$root/"}; o=$out/${n//\//_}.o; objects+=("$o")
    [[ $o -nt $s && -z $(find "$ps" "$root/tools/shader_host" -name '*.h' -newer "$o" -print -quit) ]] && continue
    nice -n 10 clang++ "${flags[@]}" -c "$s" -o "$o" & pids+=($!)
    if (( ${#pids[@]} >= ${BB_HOST_JOBS:-3} )); then wait "${pids[0]}"; pids=("${pids[@]:1}"); fi
done
for p in ${pids[@]+"${pids[@]}"}; do wait "$p"; done
nice -n 10 clang++ "${objects[@]}" -L"$prefix/lib" -lSPIRV-Tools-shared -lfmt -o "$out/shader-host"
echo "$out/shader-host"
