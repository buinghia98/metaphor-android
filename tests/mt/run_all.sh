#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Every test, on an Apple Silicon Mac: one line for each (PASS, FAIL, or SKIP with why it cannot run here), at most
# four at once, exit status 1 if one fails. Nothing is shown and no device is touched. Logs: out/tests/<name>.log.
#   tests/mt/run_all.sh [name ...]      (only those)
# Optional: MT_APK=<apk to check>  MT_DUMP=<the owner's dump, read only>  MT_REF=<reference boot-linked.bin>
#           BB_TEST_GAME=<Bloodborne 1.09 folder>  BB_PKG_TOOL_SRC=<ps4-pkg-tools>  BB_TEST_MOD_PKG  BB_FEX_DIR
#           BB_RECOMP_BUILD=<bb-recomp build dir>  BB_RECOMP=<bb-recomp>  BB_NAV_ARGS="<pack dir> <area> <ref.json>"
# New test: add a t_<name> function and its name to TESTS. A function ends with skip "why" when it cannot run here.
set -uo pipefail
self=$(cd -- "$(dirname -- "$0")" && pwd)/$(basename -- "$0")
root=$(cd -- "$(dirname -- "$self")/../.." && pwd)
cd "$root" || exit 1
export PATH=/opt/homebrew/bin:$PATH
for j in /opt/homebrew/opt/openjdk@17; do [[ -d $j ]] && export JAVA_HOME=$j/libexec/openjdk.jdk/Contents/Home PATH=$j/bin:$PATH; done
main=$(cd -- "$(git rev-parse --git-common-dir)/.." && pwd)
logs=$root/out/tests
mkdir -p "$logs/bin" "$logs/tmp" "$logs/res"
logs=$(cd "$logs" && pwd -P)
bin=$logs/bin
# Real paths: /var is a link on macOS and the tests compare resolved paths.
# Not below $logs: out/ may be a link to an ExFAT drive with a space in its name (no fifos there, and Java splits its options at spaces).
TMPDIR=$(mktemp -d /private/tmp/mt-tests.XXXXXX) || exit 1
export TMPDIR
trap 'rm -rf "$TMPDIR"' EXIT
export JAVA_TOOL_OPTIONS=-Djava.io.tmpdir=$TMPDIR

deps=$(cd "$root/.local-deps/bb-android" 2>/dev/null || cd "$main/.local-deps/bb-android" 2>/dev/null; pwd -P)
if [[ -z ${BB_PKG_TOOL_SRC:-} ]]; then
    for d in "$main/.local-deps/src/ps4-pkg-tools" "$deps/../src/ps4-pkg-tools"; do
        [[ -f $d/CMakeLists.txt ]] && { BB_PKG_TOOL_SRC=$d; break; }
    done
fi
export BB_PKG_TOOL_SRC=${BB_PKG_TOOL_SRC:-}
BB_TEST_GAME=${BB_TEST_GAME:-$deps/../../game/CUSA03173}
[[ -d $BB_TEST_GAME ]] || BB_TEST_GAME=
export BB_TEST_GAME
MT_DUMP=${MT_DUMP:-$PWD/data/dump}
MT_REF=${MT_REF:-$main/data/out/boot-linked.bin}
ndkcc=$main/.local-deps/ndk29/toolchains/llvm/prebuilt/darwin-x86_64/bin/aarch64-linux-android30-clang

skip() { echo "$*" > "$logs/res/$NAME.skip"; exit 0; }
C() { cc -std=c11 -O1 -g -Wall -Wextra -Werror -pthread -I. -Isrc "$@"; }
CXX20() { c++ -std=c++20 -O1 -g -UNDEBUG -Wall -Wextra -Werror "$@"; }
# build <compiler...> then run the program in an empty folder of its own, with the arguments in ARGS.
ARGS=()
build() { "$@" -o "$bin/$NAME"; }
RUNDIR= # a test that needs more than ExFAT can do (fifos) sets this to a folder below $TMPDIR
run() { local d=${RUNDIR:-$logs/tmp/$NAME}; rm -rf "$d"; mkdir -p "$d"; (cd "$d" && perl -e 'alarm 300; exec {$ARGV[0]} @ARGV; die "cannot run it: $!\n"' "$bin/$NAME" ${ARGS[@]+"${ARGS[@]}"}); }
# Linux only: check that it still compiles (Android NDK), then say why it does not run.
linux_only() { # <why> <sources and flags...>
    local why=$1; shift
    [[ -x $ndkcc ]] || skip "$why (no NDK to compile it with either)"
    "$ndkcc" -fsyntax-only -D_GNU_SOURCE -Wall -Wextra -I. -Isrc "$@" || exit 1
    skip "$why; compiles with the Android NDK"
}

# ---- built first, the tests below use them
t_build_pkg_tool() { [[ -n $BB_PKG_TOOL_SRC ]] || skip "no ps4-pkg-tools source (BB_PKG_TOOL_SRC)"; BB_JOBS=2 bash tools/android/build_pkg_tool.sh host; }
t_build_prepare() { BB_JOBS=1 bash tools/android/build_prepare.sh host; }
t_build_shader_host() { BB_HOST_JOBS=2 bash tools/shader_host/build.sh; }
BUILDS="build_shader_host build_pkg_tool build_prepare"

# ---- C and C++
t_atlas() { linux_only "sys/prctl.h" tests/test_atlas.c; }
t_content() { build C -D_GNU_SOURCE tests/test_content.c src/runtime_content.c && run; }
t_fiber() { OUT=$logs/tmp/fiber bash tests/run_fiber_test.sh; }
mac_stat=(-Dst_atim=st_atimespec -Dst_mtim=st_mtimespec -Dst_ctim=st_ctimespec)
t_file_mods() { build C "${mac_stat[@]}" tests/test_file_mods.c src/runtime_title.c && run; }
t_font() {
    local f=$logs/tmp/fonts cjk
    cjk=$(ls /System/Library/Fonts/*W3.ttc | head -1)
    mkdir -p "$f"; ln -sfn /System/Library/Fonts/Supplemental/Arial.ttf "$f/Roboto-Regular.ttf"; ln -sfn "$cjk" "$f/NotoSansCJK-Regular.ttc"
    pkg-config --exists freetype2 || skip "no FreeType"
    ARGS=(/System/Library/Fonts/Supplemental/Arial.ttf "$cjk")
    build C $(pkg-config --cflags freetype2) tests/test_font.c $(pkg-config --libs freetype2) -lm && BB_FONT_DIR=$f run
}
t_guest_cpu() { linux_only "x86-64 Linux runs the guest code" tests/test_guest_cpu.c; }
t_idle_textures() { CXX20 -Igpu/shadps4 tests/test_idle_textures.cpp -o "$bin/$NAME" && run; }
t_ime() { # native; x86-64 (Rosetta), where the high range for the events' text is free; and with BB_IME_LOW
    build C tests/test_ime.c src/runtime_ime.c && run || return 1
    build C -arch x86_64 tests/test_ime.c src/runtime_ime.c && run && BB_IME_LOW=1 run
}
t_io_audio() { RUNDIR=$TMPDIR/run; ARGS=(.); build C tests/test_io_audio.c -lm && run; }
t_io_files() { # needs a case-sensitive volume: a sparse image, mounted out of sight
    local image=$logs/tmp/case.sparseimage at=$logs/tmp/case rc
    build C "${mac_stat[@]}" tests/test_io_files.c src/runtime_title.c || return 1
    hdiutil detach "$at" >/dev/null 2>&1 || true; rm -f "$image"; mkdir -p "$at"
    hdiutil create -quiet -size 8g -type SPARSE -fs "Case-sensitive APFS" -volname bbtest "$image" &&
        hdiutil attach -quiet -nobrowse -mountpoint "$at" "$image" || skip "no case-sensitive volume (hdiutil failed)"
    rc=0; ARGS=("$at"); run || rc=$?
    hdiutil detach "$at" >/dev/null 2>&1 || true; rm -f "$image"
    return $rc
}
t_io_rtc() { build C tests/test_io_rtc.c && run; }
t_json() { build C -fsanitize=address,undefined tests/test_json.c -lm && run; }
t_zlib() { build C tests/test_zlib.c -lz && run; }
t_kernel_more() { build C tests/test_kernel_more.c src/runtime_event_flag.c src/runtime_socket.c src/runtime_localtime.c src/runtime_module_info.c && run; }
t_mt_services() { build C tests/test_mt_services.c src/runtime_ime.c src/runtime_dialogs.c src/runtime_offline.c src/runtime_content.c src/runtime_savedata.c src/runtime_title.c && run; }
t_guide_state() { build C -fsanitize=address,undefined tests/test_guide_state.c src/runtime_title.c && run; }
t_title() { build C -Itools/android/present tests/test_title.c src/runtime_title.c && run; }
mac_thread=(-Wl,-U,_runtime_content_thread_end -include tests/mt/darwin_shim.h src/runtime_thread.c src/runtime_title.c tests/mt/darwin_guest_stubs.c)
t_net_threads() { build C tests/test_net_threads.c "${mac_thread[@]}" && run; }
t_thread_start() { build C tests/test_thread_start.c "${mac_thread[@]}" && run; }
t_addon_turns() { build C "${mac_stat[@]}" -include tests/mt/darwin_shim.h tests/test_addon_turns.c && run; }
t_online() { linux_only "needs the Linux GPU library and x86-64 runtime" $(pkg-config --cflags vulkan sdl3) tests/test_online.c; }
t_runtime() { linux_only "needs the Linux GPU library and x86-64 runtime" $(pkg-config --cflags vulkan sdl3) tests/test_runtime.c; }
t_sema() { linux_only "needs the Linux GPU library and x86-64 runtime" $(pkg-config --cflags vulkan sdl3) tests/test_sema.c; }
t_tex_home() { linux_only "memfd and Linux memory calls" tests/test_tex_home.c; }
t_uma_granules() { linux_only "memfd and Linux memory calls" tests/test_uma_granules.c; }
t_pace() { build C -Itools/android/present tests/test_pace.c && run; }
t_pad() { build C "${mac_stat[@]}" $(pkg-config --cflags vulkan sdl3) tests/test_pad.c $(pkg-config --libs sdl3) && run; }
t_pad_latch() { build C "${mac_stat[@]}" $(pkg-config --cflags vulkan sdl3) tests/test_pad_latch.c $(pkg-config --libs sdl3) && run; }
t_pause_clock() { # the app's stop and go (bbpause.c) on a real process, the runtime's clocks and waits
    local o=$logs/tmp/pause_clock.o f
    mkdir -p "$o"
    for f in kernel mutex; do cc -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-macro-redefined -pthread -Isrc -include tests/pause_mac.h -c "src/runtime_$f.c" -o "$o/$f.o" || return 1; done
    for f in sema sema_fast; do cc -std=gnu11 -O2 -Wall -Wextra -Werror -pthread -Isrc -include tests/sema_mac.h -c "src/runtime_$f.c" -o "$o/$f.o" || return 1; done
    build cc -std=gnu11 -O2 -Wall -Wextra -Werror -pthread -I. -Isrc tests/test_pause_clock.c src/runtime_event_flag.c src/runtime_pause.c \
        tools/android/frontend/jni/bbpresent/bbpause.c "$o"/{kernel,mutex,sema,sema_fast}.o -Wl,-undefined,dynamic_lookup && run
}
t_mt_pad_bridge() { bash tests/mt/pad/run.sh; } # PadBridge.java writes, the runtime reads
t_mouse_input() { build CXX20 tests/test_mouse_input.cpp && run; }
t_bbperf() { ARGS=(.); build CXX20 -Wno-missing-field-initializers -Igpu/shim tests/test_bbperf.cpp gpu/shim/bbport_perf.cpp && run && python3 "$root/tools/perf_report.py" "$logs/tmp/$NAME/perf.log"; }
t_cheats() { # with the game's own translated functions, when the library and the program are here (MT_AOT_SO, MT_EBOOT)
    local so=${MT_AOT_SO:-$(ls -t "$root"/data/out/libmtaot.so "$main"/data/out/libmtaot.so 2>/dev/null | head -1)}
    local elf=${MT_EBOOT:-$(ls "$root"/data/eboot-1.09.elf "$main"/data/eboot-1.09.elf 2>/dev/null | head -1)}
    cc -std=gnu11 -O2 -g -Wall -Wextra -Werror -Isrc -c src/runtime_cheats.c -o "$bin/cheats.o" || exit 1
    ARGS=(${so:+"$so"} ${elf:+"$elf"}); build CXX20 -I. -Icpu -Isrc tests/test_cheats.cpp "$bin/cheats.o" && run
}
t_physx_lists() { # the same: the physics' job lists on several threads
    local so=${MT_AOT_SO:-$(ls -t "$root"/data/out/libmtaot.so "$main"/data/out/libmtaot.so 2>/dev/null | head -1)}
    local elf=${MT_EBOOT:-$(ls "$root"/data/eboot-1.09.elf "$main"/data/eboot-1.09.elf 2>/dev/null | head -1)}
    cc -std=gnu11 -O2 -g -Wall -Wextra -Werror -Isrc -c src/runtime_physx_lists.c -o "$bin/physx_lists.o" || exit 1
    ARGS=(${so:+"$so"} ${elf:+"$elf"}); build CXX20 -I. -Icpu -Isrc tests/test_physx_lists.cpp "$bin/physx_lists.o" && run
}
t_heap_check() { # the game's own translated allocator, when a library is here (MT_AOT_SO)
    local so=${MT_AOT_SO:-$(ls -t "$root"/data/out/libmtaot.so "$main"/data/out/libmtaot.so 2>/dev/null | head -1)}
    cc -std=c11 -O2 -g -Wall -Wextra -Werror -Isrc -c src/runtime_heap_check.c -o "$bin/heap_check.o" || exit 1
    cc -std=c11 -O2 -Isrc -c src/runtime_title.c -o "$bin/heap_title.o" || exit 1
    ARGS=(${so:+"$so"}); build CXX20 -I. -Icpu -Isrc tests/test_heap_check.cpp "$bin/heap_check.o" "$bin/heap_title.o" || exit 1
    run > "$TMPDIR/heap.txt" 2>&1; local r=$?; cat "$TMPDIR/heap.txt"; ((r == 0)) || exit $r
    # The first report itself must name the write that broke the block.
    [[ -z $so ]] || sed -n '/HEAP CHECK 1/,/at the fault/p' "$TMPDIR/heap.txt" | grep -q "OWN WRITE OVER IT: test download"
}
t_memory_tables() { build CXX20 -Igpu/shim tests/test_memory_tables.cpp && run; }
t_hot_gpu_write() { build CXX20 -Itests/gpu_host -isystem gpu/shim -isystem gpu/shadps4 tests/test_hot_gpu_write.cpp && run; }
t_texture_reuse() { # the real texture cache over a model of memory, pages and chip
    local deps=$root/.local-deps/bb-root/usr/include prefix=$root/.local-deps/bb-android/bionic-prefix/include inc=$TMPDIR/texture_reuse f
    local cache=gpu/shadps4/video_core/texture_cache
    [[ -d $deps/boost && -d $prefix/vulkan ]] || skip "no headers in .local-deps"
    mkdir -p "$inc"
    for f in boost tsl magic_enum vk_mem_alloc.h; do ln -sfn "$deps/$f" "$inc/$f"; done
    for f in vulkan vk_video fmt xxhash.h xxh3.h; do ln -sfn "$prefix/$f" "$inc/$f"; done
    build c++ -std=gnu++23 -O1 -g -w -DXXH_INLINE_ALL -Itests/gpu_cache_host -Igpu/shim -Igpu/layer -Igpu/games -Igpu/cp -Igpu/shadps4 \
        -Igpu/third_party/half/include -isystem "$inc" tests/test_texture_reuse.cpp $cache/texture_cache.cpp $cache/image_info.cpp \
        $cache/host_compatibility.cpp -Wl,-undefined,dynamic_lookup && run
}
legend=gpu/shadps4/video_core/texture_cache
t_button_legend() { build CXX20 -Igpu/shadps4 tests/test_button_legend.cpp $legend/bb_button_legend.cpp $legend/bb_legend_prompt.cpp && run; }
t_legend_prompt() { build CXX20 -fsanitize=address,undefined -Igpu/shadps4 tests/test_legend_prompt.cpp $legend/bb_button_legend.cpp $legend/bb_legend_prompt.cpp && run; }
t_draw_prep() { # the real draw preparation, switched on and off while submissions run
    local deps=$root/.local-deps/bb-root/usr/include prefix=$root/.local-deps/bb-android/bionic-prefix/include inc=$TMPDIR/draw_prep f
    [[ -d $deps/boost && -d $prefix/vulkan ]] || skip "no headers in .local-deps"
    mkdir -p "$inc"
    for f in boost tsl magic_enum vk_mem_alloc.h; do ln -sfn "$deps/$f" "$inc/$f"; done
    for f in vulkan vk_video fmt xxhash.h xxh3.h; do ln -sfn "$prefix/$f" "$inc/$f"; done
    build c++ -std=gnu++23 -O1 -g -w -fsanitize=${MT_SANITIZE:-address} -DXXH_INLINE_ALL -Itests/draw_prep_host -Itests/gpu_cache_host -Igpu/shim \
        -Igpu/layer -Igpu/games -Igpu/cp -Igpu/shadps4 -Igpu/third_party/half/include -isystem "$inc" tests/test_draw_prep.cpp \
        gpu/shadps4/video_core/renderer_vulkan/vk_draw_prep.cpp -Wl,-undefined,dynamic_lookup && run
}
t_arena_read() { build CXX20 -fsanitize=address,undefined -Igpu/shim tests/test_arena_read.cpp && run; }
t_power() { build CXX20 -fsanitize=thread -Igpu/shim -Igpu/shadps4 tests/test_power.cpp && run; }
t_memory_search() { build C -Isrc tests/test_memory_search.c && run; }
t_growth_maps() { build C -Isrc tests/test_growth_maps.c && run; }
t_axis_watch() { build CXX20 -Igpu/shadps4 tests/test_axis_watch.cpp && run; }
t_label_guard() { build CXX20 -Igpu/shim tests/test_label_guard.cpp && run; }
t_cloth_time() { build CXX20 -Igpu/shim tests/test_cloth_time.cpp && run; }
t_vram_retry() { build CXX20 -Igpu/shadps4 tests/test_vram_retry.cpp && run; }
t_motion_history() { build CXX20 -I. tests/test_motion_history.cpp && run; }
t_motion_places() { build CXX20 -I. -Igpu/shadps4 tests/test_motion_places.cpp && run; }
t_world_between() { build CXX20 -Igpu/shadps4 tests/test_world_between.cpp && run; }
t_ui_composition() { build CXX20 -I. tests/test_ui_composition.cpp && run; }
t_cp_decoder() { build CXX20 -Igpu/cp tests/test_cp_decoder.cpp gpu/cp/cp_decoder.cpp && run; }
t_gpl_precompile() { build CXX20 -Igpu/shadps4 tests/test_gpl_precompile.cpp gpu/shadps4/video_core/renderer_vulkan/vk_gpl_precompile.cpp && run; }
t_screen_shape() { build CXX20 -Igpu/shim -Igpu/shadps4 -Isrc -isystem /opt/homebrew/include tests/test_screen_shape.cpp && run; }
t_pass_load() { build CXX20 -Igpu/shim -Igpu/shadps4 -isystem /opt/homebrew/include tests/test_pass_load.cpp && run; }
t_pipeline_ahead() { build CXX20 -Igpu/shadps4 tests/test_pipeline_ahead.cpp && run; }
t_fill_shader() { build CXX20 -Igpu/shadps4 -isystem /opt/homebrew/include tests/test_fill_shader.cpp && run; }
t_cp_fastpath() { build c++ -std=c++20 -O1 -g -UNDEBUG -Igpu/shim -Igpu/shadps4 -Igpu/third_party/gcn/include -I/opt/homebrew/include tests/test_cp_fastpath.cpp gpu/shadps4/video_core/amdgpu/cp_fastpath.cpp gpu/shadps4/video_core/amdgpu/regs.cpp -L/opt/homebrew/lib -lfmt && run; }
t_settings() { build c++ -std=c++20 -O1 -UNDEBUG -I. -Igpu/shim tests/test_settings.cpp gpu/shim/bbport_settings.cpp && run; }
t_place() { build CXX20 -fsanitize=address,undefined -Igpu/shim tests/test_place.cpp && run; }
t_scene_prepass() { CXX20 -Igpu/shadps4 tests/test_scene_prepass.cpp -o "$bin/$NAME" && run; }
t_gpu_bytes() { CXX20 -Igpu/shadps4 -Igpu/shim -isystem /opt/homebrew/include tests/test_gpu_bytes.cpp -o "$bin/$NAME" && run; }
t_real_output() { CXX20 -Igpu/shim -Igpu/shadps4 tests/test_real_output.cpp -o "$bin/$NAME" && run; }
t_upscale_record() { CXX20 -Igpu/shadps4 tests/test_upscale_record.cpp -o "$bin/$NAME" && run; }
t_live() { CXX20 -Igpu/shim -Igpu/shadps4 tests/test_live.cpp -o "$bin/$NAME" && run; }
t_upscaler_support() { build c++ -std=c++20 -O1 -UNDEBUG -Igpu/shim tests/test_upscaler_support.cpp gpu/shim/bbport_settings.cpp && run; }
t_scene_math_taau() { bash tests/run_taau_mac.sh; } # test_scene_math.cpp and test_taau_mac.cpp (MoltenVK, offscreen)
t_gcn_spirv() { BB_HOST_OUT=$logs/tmp/gcn bash tools/shader_scan/run_v2_host.sh test; }
t_aot_native() { build CXX20 -arch x86_64 -Icpu tests/test_aot_native.cpp && run; }
t_aot_patchers() { build c++ -arch x86_64 -std=c++20 -O1 -w -DMAP_FIXED_NOREPLACE=0 -Wl,-U,_runtime_code_patch_note -Igpu/shim -Igpu/shadps4 -Isrc tests/test_aot_patchers.cpp && run; }
t_aot_strict() { skip "Linux only (process_vm_readv, ucontext): tests/run_aot_native_test.sh on an x86-64 PC"; }
t_aot_variants() { skip "Linux only: tests/run_aot_variants_test.sh on an x86-64 PC"; }
t_guest_code_hooks() { skip "x86-64 Linux with Zydis: tests/run_guest_code_hooks_test.sh"; }
t_gpu_vulkan() { skip "motion_shaders, scene_resolution, taa_shader, camera_motion, translation_memory need the Linux GPU library (cmake targets in gpu/)"; }
t_aot_so_check() { skip "needs an x86-64 bb-recomp library and a flat game image (head of tests/aot_so_check.cpp)"; }
t_mt_abi() { # agreeing numbers pass, a tool with another one or without one is refused
    local v=$logs/tmp/abi n; mkdir -p "$v"; n=$(sed -n 's/.*kBbrAbiVersion = \([0-9]*\);.*/\1/p' tools/recomp/src/version.h)
    printf 'bb-recomp x\nabi_version %s\n' "$n" > "$v/same"; printf 'bb-recomp x\nabi_version %s\n' $((n+1)) > "$v/other"; echo 'bb-recomp x' > "$v/none"
    bash tools/mt/check_abi.sh "$v/same" && ! bash tools/mt/check_abi.sh "$v/other" && ! bash tools/mt/check_abi.sh "$v/none"; }
t_recomp_abi() { bash tools/check_recomp_abi.sh; } # with BB_FEX_DIR also tests/guest_state_check.cpp
t_recomp_x86_ops() { [[ -n ${BB_RECOMP_BUILD:-} ]] || skip "needs a bb-recomp build (BB_RECOMP_BUILD)"; bash tests/run_recomp_x86_ops.sh "$BB_RECOMP_BUILD"; }
t_recomp_pkgs() { [[ -x ${BB_RECOMP:-} ]] || skip "needs a host bb-recomp (BB_RECOMP)"; bash tools/recomp/tests/recomp-pkgs/run.sh "$BB_RECOMP"; }
t_recomp_game_checks() { skip "tools/recomp/tests/run_aot_entries_check.sh and run_recomp_device_regressions.sh: a host bb-recomp and the Bloodborne image"; }
t_mt_framegen() { bash tests/mt_framegen/run.sh; }

# ---- Java, packaging, scripts
t_android_mods() { BB_TEST_OUT=$logs/tmp/mods bash tests/android-mods/run.sh; }
t_android_native_cpu() { BB_TEST_OUT=$logs/tmp/ncpu bash tests/android-native-cpu/run.sh; }
t_android_nav() { [[ -n ${BB_NAV_ARGS:-} ]] || skip "needs an unpacked Bloodborne map pack and reference routes (BB_NAV_ARGS)"; BB_TEST_OUT=$logs/tmp/nav bash tests/android-nav/run.sh $BB_NAV_ARGS; }
t_mt_app() {
    [[ -x out/host/pkg-tool/ps4-pkg-tool && -n $BB_PKG_TOOL_SRC ]] || skip "no host ps4-pkg-tool"
    if [[ -d $MT_DUMP && -f $MT_REF && -x out/host/bb-prepare ]]; then bash tests/mt/app/run.sh "$MT_DUMP" "$root/out/host/bb-prepare" "$MT_REF"
    else bash tests/mt/app/run.sh; echo "(without the real dump)"; fi
}
t_mt_ime_bridge() { bash tests/mt/ime/run.sh; }
t_mt_dialog_bridge() { bash tests/mt/dialog/run.sh; } # runtime_dialogs.c asks, MtAsk.java answers
t_mt_saves() { bash tests/mt/saves/run.sh; } # backups, and the player's own save folder
t_mt_update() { bash tests/mt/update/run.sh; } # the app's update, no network
t_mt_pkg() { [[ -x out/host/pkg-tool/ps4-pkg-tool && -n $BB_PKG_TOOL_SRC ]] || skip "no host ps4-pkg-tool"; bash tests/mt/pkg/run.sh; }
t_mt_run_script() { bash tests/mt/test_run_script.sh; }
t_mt_guide() { bash tests/mt/guide/run.sh; }
t_mt_graphics() { local d=$logs/tmp/graphics; rm -rf "$d"; javac -encoding utf-8 -d "$d" tools/android/frontend/src/com/ducvd89/metaphor/GraphicsRule.java tests/mt/GraphicsRuleTest.java && java -cp "$d" com.ducvd89.metaphor.GraphicsRuleTest; }
t_mt_fonts() { bash tests/mt/fonts/run.sh; } # GameFonts.java on made-up archives
t_mt_menu() { bash tests/mt/menu/run.sh; }
t_mt_pause() { bash tests/mt/pause/run.sh; }
t_mt_guide_live() { bash tests/mt/guide-live/run.sh "$MT_DUMP"; } # bb-guide: made-up archives, and the real tables when the dump is there
t_mt_controls() { python3 -I tests/mt/check_controls.py; }
t_mt_apk() { # the newest APK made by tools/mt/build-apk.sh, unless the app's sources are newer
    local apk=${MT_APK:-$(ls -t out/mt-app/*.apk "$main"/out/mt-app/*.apk "$main"/.wt/app/out/mt-app/*.apk 2>/dev/null | head -1)}
    [[ -f $apk ]] || skip "no APK here (tools/mt/build-apk.sh, or MT_APK)"
    [[ $(stat -f %m "$apk") -ge $(git log -1 --format=%ct -- tools/mt/app tools/mt/build-apk.sh tests/mt/check_apk.py) ]] ||
        skip "$apk is older than the app's sources: tools/mt/build-apk.sh"
    echo "checking $apk"; python3 -I tests/mt/check_apk.py "$apk" present
}
t_mt_prepare() {
    local game update
    game=$(ls "$MT_DUMP"/game/*/eboot.bin 2>/dev/null | head -1) update=$(ls "$MT_DUMP"/update/*/eboot.bin 2>/dev/null | head -1)
    [[ -n $game && -n $update && -f $MT_REF ]] || skip "needs the dump (MT_DUMP) and a reference image (MT_REF)"
    bash tools/mt/test-prepare.sh "${game%/eboot.bin}" "${update%/eboot.bin}" "$MT_REF"
}

# ---- Python: one line for each file
py() {
    local out rc ran skipped
    # A test without unittest is a plain script: its asserts are the test.
    grep -q unittest "tests/$1.py" || { python3 "tests/$1.py"; return; }
    out=$(cd tests && python3 -m unittest -v "$1" 2>&1) && rc=0 || rc=$?
    echo "$out"
    ran=$(sed -n 's/^Ran \([0-9]*\) test.*/\1/p' <<<"$out") skipped=$(sed -n 's/.*skipped=\([0-9]*\).*/\1/p' <<<"$out" | tail -1)
    [[ $rc != 0 || $ran != "${skipped:-x}" ]] || skip "$(grep -o "skipped '.*'" <<<"$out" | head -1 | sed "s/^skipped //"), a Linux build"
    return $rc
}
t_py_shader_host() { python3 tests/test_shader_host.py; }
PYTESTS=
for f in tests/test_*.py; do
    n=$(basename "$f" .py); [[ $n == test_shader_host ]] && continue
    eval "t_py_${n#test_}() { py $n; }"
    PYTESTS+=" py_${n#test_}"
done

# The long ones (over about 5 s), started first.
LONG="py_prepare_native pad_latch gcn_spirv android_mods py_mods_android"
TESTS="$LONG atlas content fiber file_mods font guest_cpu idle_textures ime io_audio io_files io_rtc json zlib kernel_more mt_services title guide_state net_threads
thread_start addon_turns online runtime sema tex_home uma_granules pace pad pause_clock mt_pad_bridge mouse_input bbperf memory_tables hot_gpu_write texture_reuse button_legend legend_prompt memory_search growth_maps axis_watch label_guard heap_check cheats physx_lists cloth_time vram_retry motion_history motion_places world_between ui_composition cp_decoder gpl_precompile pipeline_ahead pass_load screen_shape fill_shader cp_fastpath settings live real_output gpu_bytes upscale_record scene_prepass upscaler_support scene_math_taau aot_native
aot_patchers aot_strict aot_variants guest_code_hooks gpu_vulkan aot_so_check recomp_abi recomp_x86_ops recomp_pkgs recomp_game_checks
mt_framegen place arena_read power draw_prep android_native_cpu android_nav mt_app mt_saves mt_update mt_ime_bridge mt_dialog_bridge mt_pkg mt_run_script mt_guide mt_graphics mt_fonts mt_guide_live mt_menu mt_pause mt_controls mt_apk mt_abi mt_prepare py_shader_host
$(for p in $PYTESTS; do [[ " $LONG " == *" $p "* ]] || printf '%s ' "$p"; done)"

if [[ ${1:-} == --one ]]; then
    NAME=$2
    rm -f "$logs/res/$NAME.skip"
    start=$SECONDS
    ( set -e -o pipefail; "t_$NAME" ) > "$logs/$NAME.log" 2>&1; rc=$?
    time="$((SECONDS - start)) s"
    if [[ -f $logs/res/$NAME.skip ]]; then echo "SKIP $NAME: cannot run here: $(cat "$logs/res/$NAME.skip")"
    elif [[ $rc == 0 ]]; then echo "PASS $NAME ($time)"
    else echo "FAIL $NAME ($time, status $rc): $logs/$NAME.log"; touch "$logs/res/$NAME.fail"; fi
    exit 0
fi

start=$SECONDS
rm -f "$logs"/res/*
made_game=
if [[ -n $BB_TEST_GAME && ! -e game ]]; then mkdir game && ln -s "$BB_TEST_GAME" game/CUSA03173 && made_game=1; fi
trap 'rm -rf "$TMPDIR"; [[ -z $made_game ]] || { rm -f game/CUSA03173; rmdir game; }' EXIT
if (($#)); then TESTS="$*"; fi
# shellcheck disable=SC2086
printf '%s\n' $BUILDS | xargs -P 2 -n 1 "$self" --one
# shellcheck disable=SC2086
printf '%s\n' $TESTS | xargs -P 4 -n 1 "$self" --one
failed=$(ls "$logs"/res/*.fail 2>/dev/null | wc -l | tr -d ' ')
echo "== $failed failed, $((SECONDS - start)) s"
[[ $failed == 0 ]]
