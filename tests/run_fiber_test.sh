#!/usr/bin/env bash
# The fiber library with a stand-in guest CPU, on an AArch64 host (Linux or macOS). OUT: where the binary goes (default out).
set -euo pipefail
cd "$(dirname "$0")/.."
out=${OUT:-out}
mkdir -p "$out"
${CC:-cc} -std=c11 -O2 -g -Wall -Wextra -Werror -pthread -Isrc tests/test_fiber.c src/runtime_fiber.c src/runtime_fiber_switch.S -o "$out/fiber-test"
"$out/fiber-test"

# The same library on the real engine (cpu/guest_cpu_aot.cpp) with hand-written units. host_call_arm64.S is written for ELF: its
# directives are dropped and its symbol renamed for Mach-O.
call=cpu/host_call_arm64.S
shim=()
if [[ $(uname -s) == Darwin ]]; then
    sed -e '/^ *\.type/d' -e '/^ *\.size/d' -e '/^ *\.section/d' -e 's/bbcpu_host_call/_bbcpu_host_call/g' "$call" > "$out/host_call_darwin.S"
    call=$out/host_call_darwin.S
    shim=(-include tests/fiber_darwin_shim.h)
fi
${CC:-cc} -std=c11 -O2 -g -Wall -Wextra -Werror -pthread -Isrc -c src/runtime_fiber.c -o "$out/fiber.o"
${CC:-cc} -c src/runtime_fiber_switch.S -o "$out/fiber_switch.o"
${CC:-cc} -c "$call" -o "$out/host_call.o"
${CXX:-c++} -std=c++20 -O2 -g -fno-strict-aliasing -w -pthread -Icpu -Isrc ${shim[@]+"${shim[@]}"} tests/test_fiber_aot.cpp "$out/host_call.o" \
    "$out/fiber.o" "$out/fiber_switch.o" -o "$out/fiber-aot-test"
"$out/fiber-aot-test"
