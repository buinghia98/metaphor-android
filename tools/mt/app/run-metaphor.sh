#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Metaphor's launch script, run by the app (MtActivity) with /system/bin/sh. Taken from tools/android/run-bionic.sh, without what is
# Bloodborne's (game patches, texture packs, mods, online play, FSR 4). tools/mt/build-apk.sh packs it as metaphor/run-bionic.sh, unless
# the runtime's folder (tools/mt/build.sh) brings its own run.sh.
# usage: run-bionic.sh [game|vulkan]   env from the app: BB_SCREEN_W/BB_SCREEN_H, BB_GAME_DIR (the game as one folder, with the update)
set -eu
files=${FXD_FILES:-/data/data/com.ducvd89.metaphor/files}
base="$files/metaphor"
bionic="$base/bionic"
export FXD_FILES="$files"
export PATH=/system/bin
export HOME="$files/home/metaphor"
export TMPDIR="$files/tmp" XDG_RUNTIME_DIR="$files/tmp"
mkdir -p "$HOME" "$TMPDIR" "$base/user" "$base/logs" "$base/logs/failed-shaders" "$base/data"
# ---- Settings: metaphor.ini (the app's settings screen writes it) turned into BB_* variables ----
export BB_CONFIG="$base/metaphor.ini"
[ -f "$BB_CONFIG" ] || cp "$base/metaphor.default.ini" "$BB_CONFIG"
setting() { sed -n "s/^$1=//p" "$BB_CONFIG" 2>/dev/null | tail -n 1; }
# The app's pad state file (PadBridge.java) and text requests (the character name: its touch keyboard).
export BB_ANDROID_INPUT=1
export BB_PAD_FILE="$base/android-pad.state" BB_PAD_QUIET=1
export BB_RUMBLE_FILE="$base/android-rumble.state"
export BB_IME_FILE="$base/ime.request"
export BB_DIALOG_FILE="$base/dialog.request"   # the system's messages (save, error), shown by the app
# ---- Aspect ratio, output and scene size ----
# aspect_ratio (auto, 4:3, 16:10, 16:9, 21:9, 32:9; auto when missing, 16:9 when unknown) is the display's: the app
# sizes the game's surface to it and passes the surface's pixel size as BB_SCREEN_W/BB_SCREEN_H; auto is that
# surface's own ratio (any, e.g. 20:9; else display_size, else 16:9). output_res (WxH, any even size; native:
# the surface's size, else display_size fitted to the aspect ratio; 1080p when missing) is the size of the final
# frame and the UI; when its ratio is not the aspect ratio's, the height is kept and the width follows it.
# The preset sets the scene size relative to the output, FSR 3.1 upscales it to the output.
upscaler=$(setting upscaler); preset=$(setting preset); output_setting=$(setting output_res)
# The native output takes the screen's own shape, whatever it is (docs/mt/screen-shape.md): the surface's size is the
# output, and the stored aspect_ratio does not count. screen_shape=0 (or BB_SCREEN_SHAPE=0): 16:9 as before.
screen_shape=$(setting screen_shape)
[ "$screen_shape" = 0 ] && export BB_SCREEN_SHAPE=0
aspect_setting=$(setting aspect_ratio); display_setting=$(setting display_size)
# Defaults when missing: aspect ratio auto, output 1080p (the height kept, the width follows the aspect ratio below).
[ -n "$aspect_setting" ] || aspect_setting=auto
[ -n "$output_setting" ] || output_setting=1920x1080
# size_ok WxH: size_w, size_h (positive, rounded down to even, at most 16384) or fails.
size_ok() {
    case $1 in *x*) ;; *) return 1 ;; esac
    size_w=${1%%x*}; size_h=${1#*x}
    case $size_w in ''|*[!0-9]*) return 1 ;; esac
    case $size_h in ''|*[!0-9]*) return 1 ;; esac
    [ ${#size_w} -le 5 ] && [ ${#size_h} -le 5 ] || return 1
    size_w=$((10#$size_w / 2 * 2)); size_h=$((10#$size_h / 2 * 2))
    [ "$size_w" -ge 2 ] && [ "$size_h" -ge 2 ] && [ "$size_w" -le 16384 ] && [ "$size_h" -le 16384 ]
}
screen_w=0; screen_h=0; display_w=0; display_h=0
if size_ok "${BB_SCREEN_W:-}x${BB_SCREEN_H:-}"; then screen_w=$size_w; screen_h=$size_h; fi
if size_ok "$display_setting"; then display_w=$size_w; display_h=$size_h; fi
case $aspect_setting in
    4:3) an=4; ad=3 ;; 16:10) an=16; ad=10 ;; 21:9) an=21; ad=9 ;; 32:9) an=32; ad=9 ;;
    auto)
        if [ "$screen_w" != 0 ]; then an=$screen_w; ad=$screen_h
        elif [ "$display_w" != 0 ]; then an=$display_w; ad=$display_h
        else an=16; ad=9; fi ;;
    *) aspect_setting=16:9; an=16; ad=9 ;;
esac
output_w=0
case $output_setting in
    native)
        if [ "$screen_w" != 0 ]; then output_w=$screen_w; output_h=$screen_h
        elif [ "$display_w" != 0 ]; then
            # The display fitted to the aspect ratio (the largest size of that ratio inside it).
            if [ $((display_w * ad)) -ge $((display_h * an)) ]; then
                output_h=$display_h; output_w=$((display_h * an / ad / 2 * 2))
            else
                output_w=$display_w; output_h=$((display_w * ad / an / 2 * 2))
            fi
        fi ;;
    *) if size_ok "$output_setting"; then output_w=$size_w; output_h=$size_h; fi ;;
esac
if [ "$output_w" = 0 ] || [ "$output_h" = 0 ]; then output_w=1280; output_h=720; fi
# Not the aspect ratio's ratio (more than 1% off): the height is kept. (Not for the native output's own shape.)
shaped=0
if [ "$output_setting" = native ] && [ "${BB_SCREEN_SHAPE:-1}" != 0 ] && [ "$screen_w" != 0 ]; then shaped=1; fi
if [ "$shaped" = 0 ] && { [ $(( (output_w * ad - output_h * an) * 100 )) -gt $((output_h * an)) ] ||
   [ $(( (output_h * an - output_w * ad) * 100 )) -gt $((output_h * an)) ]; }; then
    output_w=$(( (output_h * an + ad) / (2 * ad) * 2 ))
fi
output=${output_w}x${output_h}
echo "Display: aspect ratio $aspect_setting ($an:$ad), output $output (surface ${BB_SCREEN_W:-?}x${BB_SCREEN_H:-?}, display $display_setting)"
# off (the default until measured), taau, fsr3, gsr2 or sgsr1; the upscaler takes the scene at 1/1, 1/1.5, 1/1.7, 1/2 or 1/3 (preset 0..4,
# docs/mt/upscale.md). The game itself keeps its own render size.
[ "$upscaler" = taa ] && upscaler=taau   # the runtime's own name for it
case $upscaler in off|taau|gsr2|fsr3|sgsr1) ;; # PORT-PAD3 sgsr1
    *) upscaler=off ;; esac
case $preset in 0|1|2|3|4) ;; *) preset=3 ;; esac
echo "Upscaler setting: $upscaler, preset $preset"
# Direct memory: the runtime's usual size (a guess for this game, BB_DMEM_MB overrides).
dmem_mb=${BB_DMEM_MB:-5056}
export BB_FULLSCREEN=1 BB_UPSCALER=$upscaler BB_UPSCALE_PRESET=$preset
# FSR 3.1 frame generation (frame_generation=1): a frame between each two, with FSR 3.1 only.
[ "$(setting frame_generation)" = 1 ] && [ "$upscaler" = fsr3 ] && export BB_FRAME_GEN=1
# The game's button pictures as an Xbox or Nintendo pad names them (docs/mt/legend.md); unset: the game's own.
# It is LIVE: the app's side menu rewrites metaphor/legend.state while the game runs and libbbgpu follows it
# (BB_BUTTON_LEGEND_LIVE=0: not live, the setting of the start stays).
legend=$(setting button_legend); case $legend in xbox|nintendo) ;; *) legend=playstation ;; esac
export BB_BUTTON_LEGEND=$legend
if [ "${BB_BUTTON_LEGEND_LIVE:-1}" != 0 ]; then
    echo "$legend" > "$base/legend.state" && export BB_BUTTON_LEGEND_STATE_FILE="$base/legend.state"
fi
echo "Button legend: $legend"
# Cheats (src/runtime_cheats.c, docs/mt/cheats.md). LIVE: the app's side menu rewrites metaphor/game-cheats.state.
cheat_times() { v=$(setting "$1"); case $v in 2|5|10|20) echo "$v" ;; *) echo 1 ;; esac; }
cheat_held() { [ "$(setting "$1")" = 1 ] && echo 1 || echo 0; }
printf 'exp=%s\narchetype_exp=%s\nmoney=%s\nmag=%s\nend=1\n' "$(cheat_times cheat_exp)" "$(cheat_times cheat_archetype_exp)" "$(cheat_held cheat_money)" "$(cheat_held cheat_mag)" \
    > "$base/game-cheats.state" && export BB_GAME_CHEATS_FILE="$base/game-cheats.state"
# Lossless Scaling frame generation (lsfg_multiplier 2-4): libbbgpu loads libbloodframe.so (tools/android/lsfg:
# Bloodframe, the framegen of GameNative's lsfg-vk fork, on the game's own Vulkan driver) which reads its shaders from
# the player's own Lossless.dll: metaphor/Lossless.dll (the app's file picker), else the
# Metaphor folder of shared storage. It replaces FSR 3.1 frame generation. Generated frames only look
# right when each is shown for one refresh: while it runs libbbgpu asks the app for its FIFO (VSync), and
# the app sets the display to FPS limit x multiplier (MainActivity.pickRefreshRate).
# It is LIVE: the app's Frame generation menu rewrites metaphor/lsfg.state (BB_LSFG_STATE_FILE) while the
# game runs and libbbgpu follows it (turns it on, off, or to another multiplier / flow scale / model with
# no restart). That file is the one source of truth for the five settings; here is only its start,
# written from metaphor.ini (like cheats.state), so no BB_LSFG_MULTIPLIER/FLOW_SCALE/PERFORMANCE/FP16/MODEL are exported.
# BB_LSFG_DLL is exported when a Lossless.dll is found; libbbgpu looks again when frame generation is
# turned on .
# What cannot follow it live is decided here, from the multiplier at start: that FSR 3.1 frame
# generation is off (it is a setting of the upscaler: exclusive with this) and the 30 FPS limit's
# frame rate patches (below: patches load when the game starts).
lsfg_requested=$(setting lsfg_multiplier)
case $lsfg_requested in 2|3|4) ;; *) lsfg_requested=0 ;; esac
# PORT-PAD3 lsfg_model=native: Native FG (libbbgpu's own, upscale/vk_native_fg.h) instead, always x2. Bloodframe is off then.
native_fg=0
if [ "$(setting lsfg_model)" = native ]; then
    [ "$lsfg_requested" = 0 ] || native_fg=1
    lsfg_requested=0
fi
lsfg=$lsfg_requested
[ "$lsfg" = 0 ] && lsfg=
lsfg_dll=${BB_LSFG_DLL:-}
if [ ! -f "$lsfg_dll" ]; then
    lsfg_dll=
    for dll in "$base/Lossless.dll" /storage/emulated/0/Metaphor/Lossless.dll; do
        [ -f "$dll" ] && { lsfg_dll=$dll; break; }
    done
fi
unset BB_LSFG_DLL BB_LSFG_MULTIPLIER BB_LSFG_FLOW_SCALE BB_LSFG_PERFORMANCE BB_LSFG_FP16
[ -n "$lsfg_dll" ] && export BB_LSFG_DLL=$lsfg_dll
flow=$(setting lsfg_flow_scale)
case $flow in 0.25|0.[3-9]|0.[3-9]0|0.[3-9]5|1.00|1.0|1) ;; *) flow=0.75 ;; esac
performance=1; [ "$(setting lsfg_performance)" = 0 ] && performance=0
fp16=1; [ "$(setting lsfg_fp16)" = 0 ] && fp16=0
# lsfg_model: lsfg (Lossless Scaling's LSFG 3.1, the default), lsfg4 (its experimental LSFG 4.0: the Lossless.dll
# of Lossless Scaling 3.3 or newer, else libbbgpu runs 3.1; performance mode does not apply) or mako (Bloodframe
# 2.0's experimental MAKO-FG backend, no Lossless.dll: the model files the app downloads into metaphor/mako-fg,
# MakoModel.java).
case $(setting lsfg_model) in mako) lsfg_model=mako ;; lsfg4) lsfg_model=lsfg4 ;; *) lsfg_model=lsfg ;; esac
unset BB_LSFG_MODEL
export BB_LSFG_STATE_FILE="$base/lsfg.state"
printf 'multiplier=%s\nflow=%s\nperformance=%s\nfp16=%s\nmodel=%s\nscreen_hz=%s\n' "$lsfg_requested" "$flow" "$performance" "$fp16" \
    "$lsfg_model" "${BB_SCREEN_HZ:-60}" > "$BB_LSFG_STATE_FILE.tmp" && mv "$BB_LSFG_STATE_FILE.tmp" "$BB_LSFG_STATE_FILE"
if [ -n "$lsfg" ] && [ "$lsfg_model" = mako ]; then
    if [ ! -f "$base/mako-fg/model/weights.bin" ] && [ ! -f "${BB_MAKO_MODEL:-/nonexistent}/weights.bin" ]; then
        echo "MAKO-FG frame generation: no model ($base/mako-fg/model; the app's Bloodframe menu downloads it): off"
        lsfg=
    elif [ ! -f "$bionic/lib/libbloodframe.so" ]; then
        echo "MAKO-FG frame generation: $bionic/lib/libbloodframe.so is missing: off"
        lsfg=
    else
        unset BB_FRAME_GEN
        echo "MAKO-FG frame generation (Bloodframe 2.0, experimental): x$lsfg, flow scale $flow, performance mode $performance, half precision $fp16 (live: $BB_LSFG_STATE_FILE)"
    fi
elif [ -n "$lsfg" ]; then
    if [ -z "$lsfg_dll" ]; then
        echo "Lossless Scaling frame generation: no Lossless.dll ($base/Lossless.dll or /storage/emulated/0/Metaphor/Lossless.dll): off"
        lsfg=
    elif [ ! -f "$bionic/lib/libbloodframe.so" ]; then
        echo "Lossless Scaling frame generation: $bionic/lib/libbloodframe.so is missing: off"
        lsfg=
    else
        unset BB_FRAME_GEN
        if [ "$lsfg_model" = lsfg4 ]; then
            lsfg_name="LSFG 4.0, experimental"; lsfg_mode=
        else
            lsfg_name="LSFG 3.1"; lsfg_mode=", performance mode $performance"
        fi
        echo "Lossless Scaling frame generation (Bloodframe, $lsfg_name): x$lsfg, flow scale $flow$lsfg_mode, half precision $fp16, $lsfg_dll (live: $BB_LSFG_STATE_FILE)"
    fi
elif [ "$native_fg" = 1 ]; then
    unset BB_FRAME_GEN
    echo "Native FG: on at start (x2, no Lossless.dll)"
else
    echo "Lossless Scaling frame generation: off at start (the app's Frame generation menu turns it on while you play)"
fi
# Speed switches of the Graphics page (docs/mt/perf.md); a variable set already wins. Smoke and haze at half size and
# submissions within the frame are on in libbbgpu for this title, simpler distant models are off.
# Anti-aliasing with the upscaler off: aa=off|smaa|taa; a file without it has smaa=0/1 (aa wins).
case $(setting aa) in
    off|smaa|taa) export BB_AA=${BB_AA:-$(setting aa)} ;;
    *) if [ "$(setting smaa)" = 0 ]; then export BB_AA=${BB_AA:-0}; fi ;;
esac
case $(setting effects) in reduced|low) export BB_EFFECTS=${BB_EFFECTS:-$(setting effects)} ;; esac
# The figures' own motion for the upscaler (docs/mt/upscale.md): off unless metaphor.ini says object_motion=1.
if [ "$(setting object_motion)" = 1 ]; then export BB_SCENE_OBJECT_MOTION=${BB_SCENE_OBJECT_MOTION:-1}; fi
if [ "$(setting soft_half)" = 0 ]; then export BB_SOFT_HALF=${BB_SOFT_HALF:-0}; fi
if [ "$(setting submit_within_frame)" = 0 ]; then export BB_SUBMIT_EVERY=${BB_SUBMIT_EVERY:-0}; fi
if [ "$(setting distant_models)" = simpler ]; then export BB_MESH_LOD=${BB_MESH_LOD:-all} BB_MESH_LOD_NOMINAL=${BB_MESH_LOD_NOMINAL:-1}; fi
# The GPU's check of indirect dispatch counts (vk_indirect_guard.h) is off; BB_INDIRECT_GUARD=1 in
# bionic-local.sh turns it on.
export BB_INDIRECT_GUARD=${BB_INDIRECT_GUARD:-0}
# The two-stage draw pipeline (bb:DrawRec) frees the GPU command thread: 31 -> 34 FPS on the Thor
# with all cores. BB_DRAW_PIPE=0 in bionic-local.sh turns it off.
export BB_DRAW_PIPE=${BB_DRAW_PIPE:-1}
export BB_WINDOW_SIZE=$output
export BB_OUTPUT_RES=$output BB_LIVE_RES=0
# Unified memory v2 (on by default since the Thor long-route tests of 2026-10-19; Debug options -> Unified memory,
# metaphor.ini unified_memory=0 or BB_UMA=0 turns it off): the game's buffers (index and vertex buffers;
# BB_UMA_CLASSES) live in dma-buf granules (BB_UMA_GRANULE_KB, 8192 here) the GPU binds through their own buffers,
# instead of the game's copy plus a GPU copy; textures and every other copy stay CPU snapshots
# (docs/ANDROID_UNIFIED_MEMORY_PLAN.md).
# libbbgpu probes the driver (coherence, sparse binding of shared memory...) and falls back to copies by itself,
# with one logged reason (Mali/PanVK always, a failed probe...). Writes by the game are caught by page protection
# (BB_WRITE_TRACKING); BB_UMA_VERIFY=N reports data that changed while the GPU used it. BB_UNIFIED=1 (v1: whole
# allocations through the layer memory module) stays for reference, only from the environment.
# BB_UMA_DMA_GPU=1: DMA fills and copies into shared granules go to the GPU again (default: the CPU, as copy mode).
if [ -z "${BB_UMA:-}" ] && [ "${BB_UNIFIED:-0}" != 1 ] && [ "$(setting unified_memory)" = 1 ]; then BB_UMA=1; fi   # Metaphor: only when asked for, its tests all ran in copy mode
if [ "${BB_UMA:-0}" = 1 ]; then
    export BB_UMA=1 BB_GUEST_IN_PLACE=1 BB_LAYER_MEMORY=0 BB_WRITE_TRACKING=1 BB_CHUNK_UPLOADS=0
    # The granule size the Thor tests ran with (the library's own default is 2048 KiB).
    export BB_UMA_GRANULE_KB=${BB_UMA_GRANULE_KB:-8192}
    unset BB_UNIFIED
    for uma_var in BB_UMA_CLASSES BB_UMA_VERIFY BB_UMA_GRANULE_KB BB_UMA_DMA_GPU; do
        eval "uma_val=\${$uma_var:-}"
        [ -z "$uma_val" ] || export "$uma_var"
    done
    echo "Unified memory v2: requested (classes ${BB_UMA_CLASSES:-index,vertex}, granule ${BB_UMA_GRANULE_KB:-2048} KiB, verify ${BB_UMA_VERIFY:-0}; the driver is probed at start, falls back to copies with a logged reason)"
elif [ "${BB_UNIFIED:-0}" = 1 ]; then
    unset BB_UMA
    export BB_UNIFIED=1 BB_GUEST_IN_PLACE=1 BB_LAYER_MEMORY=1 BB_WRITE_TRACKING=1
    echo "Unified memory v1 (BB_UNIFIED=1): requested (the driver is probed at start; falls back to copies with a logged reason)"
else
    unset BB_UMA BB_UNIFIED BB_LAYER_MEMORY BB_WRITE_TRACKING
    export BB_GUEST_IN_PLACE=0
fi
export BB_DMEM_MB=$dmem_mb BB_PREUPLOAD=0 BB_UFFD=0
# BB_GPU_WRITE_TWINS=1 (Bloodborne's) breaks the game's heap: docs/mt/heap.md. 0: a write into a page the GPU has still to
# write waits for it ("guest writes that waited" in the log's Growth GPU line).
export BB_COPY_GPU_BUFFERS=1 BB_GPU_WRITE_TWINS=${BB_GPU_WRITE_TWINS:-0} BB_GPU_WRITE_TWINS_MAX=65536
# GPU memory is the phone's system RAM, shared with the game's direct memory ($dmem_mb, taken right
# after launch) and Android: the texture collector works to a budget instead of the driver's heap
# (the app was killed for memory once the world loaded). Its start value is what is free now less
# the direct memory and a 1536 MB reserve for Android and the app, 3584..4096 MB (4096 when
# /proc/meminfo cannot be read; the game needs a 12 GB phone, where the formula fell to the old
# 1024 MB floor while the cache holds ~2.6 GB, so it evicted and reloaded all session, issue #52);
# BB_GC_BUDGET_MB in the environment or bionic-local.sh overrides it.
# libbbgpu then follows the free memory and swap while the game runs: it lowers the budget when the
# system runs short, and raises it back (never above this start) when it recovers (BB_GC_ADAPT=0:
# keep it fixed). Idle copies of game memory go after 20 s instead of 60 s.
# A refused GPU allocation does not stop the game at once: what was evicted is freed and it is tried
# again, then in other memory types (BB_VRAM_FALLBACK=0: stops as before; BB_VRAM_ALLOC_LIMIT_MB=N,
# tests: pretend the device memory is full past N MiB).
meminfo_mb() {
    kb=$(sed -n "s/^$1: *\([0-9][0-9]*\) kB.*/\1/p" /proc/meminfo 2>/dev/null | tail -n 1)
    case $kb in ''|*[!0-9]*) echo 0 ;; *) echo $((kb / 1024)) ;; esac
}
if [ -z "${BB_GC_BUDGET_MB:-}" ]; then
    mem_total_mb=$(meminfo_mb MemTotal); mem_avail_mb=$(meminfo_mb MemAvailable)
    if [ "$mem_avail_mb" -gt 0 ]; then
        # Not all of the direct memory is ever touched: the whole game held 3130 MB at most in 14 minutes of play. The
        # GPU's copies of the game's memory (BB_NONSPARSE_ARENAS) count against this budget too, about 3 GB.
        gc_budget_mb=$((mem_avail_mb - 3200 - 1536))
        [ "$gc_budget_mb" -ge 3584 ] || gc_budget_mb=3584
        [ "$gc_budget_mb" -le 6144 ] || gc_budget_mb=6144
    else
        gc_budget_mb=4096
    fi
    export BB_GC_BUDGET_MB=$gc_budget_mb
    echo "Texture budget: $gc_budget_mb MB (MemAvailable $mem_avail_mb MB of $mem_total_mb MB, direct memory $dmem_mb MB, reserve 1536 MB; live, BB_GC_ADAPT=0 keeps it)"
else
    export BB_GC_BUDGET_MB
    echo "Texture budget: $BB_GC_BUDGET_MB MB (set by the environment)"
fi
export BB_VRAM_IDLE_SECONDS=${BB_VRAM_IDLE_SECONDS:-20}
# 0: a picture the GPU made is never copied into the game's memory to make room (docs/mt/heap.md, the crash of 2026-12-30).
export BB_GC_WRITE_BACK=${BB_GC_WRITE_BACK:-0}
# GPU clock floor (gpu/shim/bbport_gpu_floor.h): on Qualcomm's driver libbbgpu sets it itself, follows
# the temperature, and BB_GPU_FLOOR=0 turns it off. Turnip has no such extension: BB_GPU_FLOOR set here
# (100: max, 1-99: percent) becomes TU_KGSL_PWR_CONSTRAINT, which only a Turnip built with
# mesa-patches/0006 reads (not the bundled V41), and which stays for the session (no thermal gate).
case "${BB_GPU_FLOOR:-}" in
    ''|0) ;;
    100) export TU_KGSL_PWR_CONSTRAINT=${TU_KGSL_PWR_CONSTRAINT:-max} ;;
    *) export TU_KGSL_PWR_CONSTRAINT=${TU_KGSL_PWR_CONSTRAINT:-$BB_GPU_FLOOR} ;;
esac
# VSync (vsync=1): the app shows every frame for at least one display refresh, in order (a FIFO in
# the app: libbbgpu says so in HELLO, bb_present_proto.h), which also holds the game to the refresh
# rate when there is no FPS limit; 0: the newest frame is shown, frames that finish within one
# refresh are skipped. Lossless Scaling needs the FIFO whatever this says: libbbgpu asks the app for it
# (BB_PRESENT_MODE) while frame generation runs, so BB_VSYNC is the setting alone. BB_VSYNC=0/1 in
# bionic-local.sh overrides.
if [ "$(setting vsync)" = 1 ]; then export BB_VSYNC=1; else export BB_VSYNC=0; fi
# Texture quality (texture_quality: full, half, quarter, auto; auto when missing): big mipmapped textures leave out
# their top levels (half: one, quarter: two), which saves memory and bandwidth. Auto is half on a phone with 12 GB of
# RAM or less, else full (libbbgpu resolves auto the same way when BB_TEXTURE_QUALITY is not set). BB_TEXTURE_QUALITY
# in bionic-local.sh overrides.
if [ -z "${BB_TEXTURE_QUALITY:-}" ]; then
    case $(setting texture_quality) in
        full|half|quarter) BB_TEXTURE_QUALITY=$(setting texture_quality) ;;
        *)
            mem_kb=$(sed -n 's/^MemTotal:[^0-9]*\([0-9]*\).*/\1/p' /proc/meminfo 2>/dev/null | head -n 1)
            # 12 GB phones report ~11.2 GiB, 16 GB ones ~15 GiB.
            if [ -n "$mem_kb" ] && [ "$mem_kb" -le $((12 * 1024 * 1024)) ]; then BB_TEXTURE_QUALITY=half; else BB_TEXTURE_QUALITY=full; fi ;;
    esac
fi
export BB_TEXTURE_QUALITY
# The game's language (language: a PS4 system language id, 1 English US when missing or unknown; the game reads
# it at start). BB_LANGUAGE in bionic-local.sh overrides.
if [ -z "${BB_LANGUAGE:-}" ]; then
    case $(setting language) in
        0|1|2|3|4|5|6|7|8|9|10|11|12|13|14|15|16|17|18|19|20) BB_LANGUAGE=$(setting language) ;;
        *) BB_LANGUAGE=1 ;;
    esac
fi
export BB_LANGUAGE
# CPU cores (thor_cpus, a taskset list such as 3-7): empty for all of them.
[ -z "${BB_THOR_CPUS:-}" ] && BB_THOR_CPUS=$(setting thor_cpus)
export BB_THOR_CPUS
# Which of them each thread gets (docs/mt/cpu-power.md): on without a value, off for all cores as before.
[ -z "${BB_CPU_PLACE:-}" ] && BB_CPU_PLACE=$(setting cpu_place)
export BB_CPU_PLACE

# ---- The GPU driver (metaphor.ini gpu_driver) ----
# "system" is the phone's stock driver through its Vulkan loader (BB_VULKAN_DRIVER unset); an id is
# files/drivers/<name>/ made by DriverManager.java, whose driver.lib names the library (an
# adrenotools-style Turnip / PanVK for Android), loaded directly. Empty, "auto", or an id whose folder is
# gone: the automatic choice, the driver the app resolved for this GPU and named in BB_GPU_DRIVER (it installs
# the one bundled in the APK; AutoDriver.java; BB_GPU_DRIVER_WHY is its log line), else the stock driver.
gpu_driver=$(setting gpu_driver)
gpu_auto=0
case $gpu_driver in
    ''|auto) gpu_auto=1; gpu_driver= ;;
    .*|*/*|system) gpu_driver= ;;
    *) if [ ! -f "$files/drivers/$gpu_driver/driver.lib" ]; then
           echo "GPU driver $gpu_driver is gone: automatic choice"; gpu_auto=1; gpu_driver=
       fi ;;
esac
if [ "$gpu_auto" = 1 ]; then
    gpu_pick=${BB_GPU_DRIVER:-}
    case $gpu_pick in ''|.*|*/*|system) gpu_pick= ;; esac
    if [ -n "$gpu_pick" ] && [ -f "$files/drivers/$gpu_pick/driver.lib" ]; then
        gpu_driver=$gpu_pick
        echo "GPU driver: automatic -> $gpu_pick (${BB_GPU_DRIVER_WHY:-no reason given})"
    elif [ -n "${BB_GPU_DRIVER:-}" ] && [ "$BB_GPU_DRIVER" != system ]; then
        echo "GPU driver: automatic -> system (stock): the app's choice $BB_GPU_DRIVER is not installed"
    else
        echo "GPU driver: automatic -> system (stock): ${BB_GPU_DRIVER_WHY:-the app did not name a driver}"
    fi
fi
unset BB_GPU_DRIVER BB_GPU_DRIVER_WHY
unset BB_VULKAN_DRIVER
if [ -n "$gpu_driver" ]; then
    driver_lib=$(cat "$files/drivers/$gpu_driver/driver.lib" 2>/dev/null || true)
    case $driver_lib in
        ''|*/*|.*) echo "GPU driver $gpu_driver is not installed: system driver" ;;
        *)
            if [ -f "$files/drivers/$gpu_driver/$driver_lib" ]; then
                export BB_VULKAN_DRIVER="$files/drivers/$gpu_driver/$driver_lib"
                echo "GPU driver: $gpu_driver (installed from a zip)"
            else
                echo "GPU driver $gpu_driver has no library: system driver"
            fi ;;
    esac
fi
[ -n "${BB_VULKAN_DRIVER:-}" ] || echo 'GPU driver: system (stock)'

# ---- Sound and picture ----
# The mixer writes s16 stereo 48 kHz into the FIFO the app plays (AudioBridge.java), only when the app
# made it: a FIFO nobody reads would fill. libbbgpu connects to the app's socket to present.
[ -p "$base/audio.fifo" ] && export BB_AUDIO_FIFO="$base/audio.fifo"
export BB_PRESENT_SOCKET="$files/bbpresent.sock"
export BB_SCREEN_W="${BB_SCREEN_W:-1280}" BB_SCREEN_H="${BB_SCREEN_H:-720}"
# libbbgpu: SPIR-V of pipelines the driver rejects is written here (vk_shader_util.cpp).
export BB_FAILED_SHADER_DIR="$base/logs/failed-shaders"
# ---- Debug options (Debug options in the app menu; metaphor.ini debug_* keys, a missing key is its default) ----
# Write-fault tracking: how the game's writes to GPU memory are tracked. Only the non-default values are
# exported; bionic-local.sh (below) and the environment can still override them.
dbg_prepare=on; dbg_drain=on; dbg_lock=on; dbg_stats=off; dbg_profile=off; dbg_v2=off
if [ "$(setting debug_fault_prepare)" = 0 ]; then export BB_FAULT_PREPARE=0; dbg_prepare=off; fi
if [ "$(setting debug_fault_smart_drain)" = 0 ]; then export BB_FAULT_DRAIN=always; dbg_drain=off; fi
if [ "$(setting debug_fault_sleep_lock)" = 0 ]; then export BB_FAULT_SPINLOCK=1; dbg_lock=off; fi
# Free old GPU memory (FIFO; on by default, debug_vram_copy_queue=0 turns it off; copy mode, and the copies that
# unified memory v2 still makes: its shared blocks are never queued): BB_VRAM_COPY_QUEUE=1, with the cap (MB) of debug_vram_copy_cap_mb when it is a positive
# integer, else 512 (tested on the AYN Thor: copies held ~480 MiB, 33-39 FPS in Central Yharnam).
dbg_fifo=off
if [ "$(setting debug_vram_copy_queue)" != 0 ]; then
    fifo_cap="$(setting debug_vram_copy_cap_mb)"
    case "$fifo_cap" in
        ''|*[!0-9]*|0*) fifo_cap=512 ;;
    esac
    export BB_VRAM_COPY_QUEUE=1 BB_VRAM_COPY_CAP_MB="$fifo_cap"; dbg_fifo="on (cap $fifo_cap MB)"
else
    unset BB_VRAM_COPY_QUEUE BB_VRAM_COPY_CAP_MB
fi
# Shader translator v2, compute shaders only (on by default since 2.5.2; a GPU without 64-lane compute keeps the old one).
if [ "$(setting debug_shader_v2)" != 0 ]; then export BB_SHADER_V2=on; dbg_v2=on; fi
# Diagnostics (off by default).
if [ "$(setting debug_frame_stats)" = 1 ]; then export BB_FRAME_STATS=1; dbg_stats=on; fi
if [ "$(setting debug_gpu_profile)" = 1 ]; then export BB_GPU_PROFILE=1; dbg_profile=on; fi
echo "Debug: fault prepare $dbg_prepare, smart drain $dbg_drain, sleeping lock $dbg_lock, FIFO VRAM copies $dbg_fifo, shader v2 $dbg_v2, frame stats $dbg_stats, GPU profile $dbg_profile"
# Turnip (the bundled driver): render without tiles. This game's time goes into geometry, which tiled rendering runs twice (binning, then
# drawing): the field scene measured 29 ms so against 33 ms on the Thor. TU_DEBUG set by anyone (even empty) wins; other drivers ignore it.
# The rare hang of the chip after loading (docs/mt/perf.md, 2026-12-29): 2 of 40 loads as it was, 0 of 80 with these five together. Which
# one matters is not known yet, so all are set: no early depth and no concurrent binning in the driver, no memory bound while the chip
# works, no empty render passes. hang_guard=0 in metaphor.ini, or a variable set already, turns them back.
if [ "$(setting hang_guard)" != 0 ]; then
    export TU_DEBUG="${TU_DEBUG-sysmem,nolrz,nocb}"
    export BB_SPARSE_BDA_TABLE=${BB_SPARSE_BDA_TABLE:-0} BB_NONSPARSE_ARENAS=${BB_NONSPARSE_ARENAS:-1} BB_SKIP_EMPTY_PASS=${BB_SKIP_EMPTY_PASS:-1}
    echo "Hang guard: on"
fi
export TU_DEBUG="${TU_DEBUG-sysmem}"
# PORT-PAD3 What Native FG needs at the start (docs/mt/framegen.md). For tests each value can be another one: a line NAME=number in
# Metaphor/native-fg.txt of shared storage (only the names below, only numbers: every app can write there), or an export in
# bionic-local.sh, which is read after this and wins. Low latency (BB_INPUT_TIMING) is there without Native FG too.
native_file=${BB_NATIVE_FG_FILE:-/storage/emulated/0/Metaphor/native-fg.txt}
native_text=
[ -r "$native_file" ] && native_text=$(tr -d '\r' < "$native_file" 2>/dev/null || true)
# name:value; without a value the library's own default stays. (One more switch: one more NAME:value.)
native_list=BB_INPUT_TIMING:
if [ "$native_fg" = 1 ]; then
    native_list="$native_list BB_NATIVE_FG:1 BB_NATIVE_FG_LAYER:1 BB_NATIVE_FG_WORLD:2 BB_NATIVE_FG_WORDS:1 BB_NATIVE_FG_FIGURE:1
        BB_SCENE_OBJECT_MOTION:1 BB_OBJECT_MOTION_MATCH:3 BB_NATIVE_FG_LOG:1
        BB_NATIVE_FG_RULES: BB_NATIVE_FG_UI: BB_NATIVE_FG_FRAMES: BB_ARENA_READ: BB_NATIVE_FG_WORLD_MOVE: BB_NATIVE_FG_DRAIN:"
fi
for native_pair in $native_list; do
    native_name=${native_pair%%:*}
    eval "native_value=\${$native_name:-}"
    [ -n "$native_value" ] || native_value=$(printf '%s\n' "$native_text" | sed -n "s/^ *$native_name *= *\([0-9][0-9]*\) *$/\1/p" | tail -n 1)
    [ -n "$native_value" ] || native_value=${native_pair#*:}
    [ -z "$native_value" ] || { export "$native_name=$native_value"; echo "Native FG: $native_name=$native_value"; }
done
if [ "$native_fg" = 1 ]; then
    # Its pipelines are not for the cache used without it. Raise the number when their kinds or keys change.
    export BB_CACHE_TAG=${BB_CACHE_TAG:--nfg2}
fi
[ -f "$base/bionic-local.sh" ] && . "$base/bionic-local.sh"
echo "TU_DEBUG=${TU_DEBUG-}"
# The frame limit, 30 unless chosen: the present thread and the app's pacing keep it (docs/mt/perf.md). The game has no
# timing hooks here.
fps_limit=$(setting fps_limit)
case $fps_limit in 30|40|45|60|90|120|0) ;; *) fps_limit=30 ;; esac
export BB_FPS_LIMIT=${BB_FPS_LIMIT:-$fps_limit}
echo "Frame limit: $BB_FPS_LIMIT"
# Graphics settings that change while the game runs (gpu/shim/bbport_live.h): the app rewrites metaphor/graphics.state.
# This is what the game starts with; only what the player changes from it is applied to the running game.
value() { v=$(setting "$1"); echo "${v:-$2}"; }
[ "$(setting show_fps)" = 1 ] && show_fps=1 || show_fps=0
BB_GRAPHICS_STATE_START="show_fps=$show_fps
upscaler=$upscaler
preset=$preset
sharpen=$(value sharpen 0)
sharpness=$(value sharpness 0.50)
effects=$(value effects full)
smaa=$(value smaa 1)
aa=$(setting aa)
soft_half=$(value soft_half 1)
submit_within_frame=$(value submit_within_frame 1)
fps_limit=$fps_limit
vsync=$(value vsync 0)
thor_cpus=$(setting thor_cpus)
screen=${BB_SCREEN_W:-1280}x${BB_SCREEN_H:-720}
screen_shape=$(value screen_shape 1)
texture_quality=$(value texture_quality auto)
distant_models=$(value distant_models exact)
native_fg=$native_fg
end=1"
export BB_GRAPHICS_STATE_START
echo "$BB_GRAPHICS_STATE_START" > "$base/graphics.state.part" && mv "$base/graphics.state.part" "$base/graphics.state" &&
    export BB_GRAPHICS_STATE_FILE="$base/graphics.state"
# A wrong picture while playing: a file with one of the words compare, buffers, textures, lists (docs/mt/stretched.md).
export BB_PICTURE_CHECK=${BB_PICTURE_CHECK:-$base/picture.check}
cd "$base"
[ -x "$bionic/bin/metaphor-game" ] || { echo "The runtime is missing: $bionic" >&2; exit 2; }
if [ "${1:-game}" = game ]; then
    game_dir=${BB_GAME_DIR:-}
    [ -f "${BB_UPDATE_DIR:-$game_dir}/eboot.bin" ] || { echo "Game missing: $game_dir"; exit 2; }
    # The update's eboot.bin and param.sfo win over the game's: the same overlay the runtime makes of BB_UPDATE_DIR.
    if [ -n "${BB_UPDATE_DIR:-}" ]; then "$bionic/bin/bb-prepare" "$game_dir" "$base/data" "$BB_UPDATE_DIR"
    else "$bionic/bin/bb-prepare" "$game_dir" "$base/data"; fi
    app0_dir=$game_dir
    # The game's own Xbox set of button pictures, from the player's files into the app's private folder, for the button
    # legend (docs/mt/legend.md); without it, or if it cannot be read, the drawings of libbbgpu.
    unset BB_BUTTON_SHEET
    if [ -x "$bionic/bin/bb-guide" ]; then
        "$bionic/bin/bb-guide" "$base/data/buttons.bin" --buttons --game "$game_dir" ${BB_UPDATE_DIR:+--update "$BB_UPDATE_DIR"} 2>&1 &&
            export BB_BUTTON_SHEET="$base/data/buttons.bin"
    fi
    # The second screen's guide (docs/mt/guide-live.md): the enemies from the player's own files, made once for each version of
    # them, and the file the runtime keeps up to date while the game runs. guide=0 in metaphor.ini: neither.
    unset BB_GUIDE_STATE_FILE
    if [ "$(setting guide)" != 0 ]; then
        rm -f "$base/guide.state"
        export BB_GUIDE_STATE_FILE="$base/guide.state"
        case $BB_LANGUAGE in
            0) guide_lang=jp ;; 2|22) guide_lang=fr ;; 3|20) guide_lang=es ;; 4) guide_lang=de ;; 5) guide_lang=it ;; 7|17) guide_lang=pt-br ;;
            8) guide_lang=ru ;; 9) guide_lang=ko ;; 10) guide_lang=zh-tw ;; 11) guide_lang=zh-cn ;; *) guide_lang=en ;;
        esac
        mkdir -p "$base/guide"
        if [ -x "$bionic/bin/bb-guide" ]; then
            "$bionic/bin/bb-guide" "$base/guide/enemies.json" --game "$game_dir" ${BB_UPDATE_DIR:+--update "$BB_UPDATE_DIR"} \
                --lang "$guide_lang" 2>&1 || echo "Guide: no enemies this time, the game starts without them"
        fi
    fi
fi
if [ "${BB_AOT:-0}" = 0 ]; then
    unset BB_AOT
    [ -f "$base/aot/libmtaot.so" ] && export BB_AOT="$base/aot/libmtaot.so"
fi
if [ -z "${BB_AOT:-}" ]; then
    echo "STOP: AOT: libmtaot.so is missing: build the CPU instructions in the app first"
    exit 3
fi
export BB_AOT; echo "AOT: $BB_AOT"
LD_LIBRARY_PATH="$bionic/lib"; export LD_LIBRARY_PATH
unset LD_PRELOAD
case ${1:-game} in
    vulkan) exec "$bionic/bin/metaphor-game" --vulkan-only ;;
    game)
        set -- "$bionic/bin/metaphor-game"
        [ -n "${BB_THOR_CPUS:-}" ] && set -- /system/bin/taskset -c "$BB_THOR_CPUS" "$@"
        exec "$@" "$base/data/boot-linked.bin" \
            --content-profile "$base/data/content.bin" \
            --app0 "$app0_dir" --user "$base/user" --timeout "${BB_TIMEOUT:-0}"
        ;;
    *) echo 'usage: run-bionic.sh game|vulkan' >&2; exit 2 ;;
esac
