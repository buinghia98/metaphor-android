#!/system/bin/sh
# The start of a title that is not Bloodborne (sourced by run-bionic.sh, which set files, base, bionic and,
# from `bb-probe --title`, BB_TITLE*; src/runtime_title.h). No patches, frame rate hooks, upscaler, cheats or
# online play, and no preparation on the phone: the boot image (boot-linked.bin) and the translated program
# are built on a PC and copied to data-<title>/ and aot/ of the runtime's directory.
data="$base/data-$BB_TITLE"
export BB_CONFIG="$base/$BB_TITLE_SETTINGS" BB_SHARED_DIR="$BB_TITLE_SHARED"
export BB_ANDROID_INPUT=1 BB_PAD_FILE="$base/android-pad.state" BB_PAD_QUIET=1
export BB_RUMBLE_FILE="$base/android-rumble.state" BB_IME_FILE="$base/ime.request"
export BB_PRESENT_SOCKET="$files/bbpresent.sock"
export BB_SCREEN_W="${BB_SCREEN_W:-1920}" BB_SCREEN_H="${BB_SCREEN_H:-1080}"
[ -p "$base/audio.fifo" ] && export BB_AUDIO_FIFO="$base/audio.fifo"
export BB_FAILED_SHADER_DIR="$base/logs/failed-shaders"
# Experiments on this device (driver: BB_VULKAN_DRIVER, traces), as for Bloodborne.
[ -f "$base/bionic-local-$BB_TITLE.sh" ] && . "$base/bionic-local-$BB_TITLE.sh"
[ -n "${BB_AOT:-}" ] || export BB_AOT="$base/aot/$BB_TITLE_AOT"
[ -f "$BB_AOT" ] || { echo "STOP: AOT: $BB_AOT is missing"; exit 3; }
[ -f "$data/boot-linked.bin" ] || { echo "STOP: $data/boot-linked.bin is missing"; exit 2; }
content=
[ -f "$data/content.bin" ] && content="--content-profile $data/content.bin"
export LD_LIBRARY_PATH="$bionic/lib"
unset LD_PRELOAD
cd "$base"
mkdir -p "$base/$BB_TITLE_USER"
echo "Start: $BB_TITLE, $data/boot-linked.bin, $BB_AOT"
# shellcheck disable=SC2086
exec "$bionic/bin/bb-probe" "$data/boot-linked.bin" $content \
    --app0 "${BB_APP0_DIR:-${BB_GAME_DIR:-$base/game}}" --user "$base/$BB_TITLE_USER" --timeout "${BB_TIMEOUT:-0}"
