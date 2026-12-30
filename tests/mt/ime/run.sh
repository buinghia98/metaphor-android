#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The game's text entry against the app's answer: the runtime's own request and poll functions (cut out of
# src/runtime_services.c as they are) on one side, MtIme.java on the other.
set -euo pipefail
cd -- "$(dirname -- "$0")/../../.."
[[ -z ${JAVA_HOME:-} && -d /opt/homebrew/opt/openjdk@17 ]] && JAVA_HOME=/opt/homebrew/opt/openjdk@17/libexec/openjdk.jdk/Contents/Home
export PATH="${JAVA_HOME:+$JAVA_HOME/bin:}$PATH"
work=$(mktemp -d)
trap 'rm -rf "${work:?}"' EXIT
{
    printf '#include <stdint.h>\n#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n#include <unistd.h>\n'
    sed -n '/^static const char \*ime_bridge(void) {/,/^int runtime_text_begin(/p' src/runtime_services.c | sed '$d'
    cat <<'C'
int main(int argc, char **argv) {
    if (!strcmp(argv[1], "ask")) return !ime_bridge_request(argv[2], argv[3], argv[4], (uint32_t)atoi(argv[5]));
    char text[512] = "";
    const int state = ime_bridge_poll(argv[2], text, sizeof(text));
    printf("%d %s\n", state, text);
    return 0;
}
C
} > "$work/bridge.c"
cc -Wall -Werror -Wno-unused-function -o "$work/bridge" "$work/bridge.c"
cat > "$work/ImeTest.java" <<'J'
package com.ducvd89.metaphor;
import java.io.File;
public final class ImeTest {
    public static void main(String[] a) throws Exception {
        File request=new File(a[0]);
        MtIme.Request r=MtIme.read(request);
        if (r==null) { System.out.println("none"); return; }
        System.out.println(r.max+"|"+r.title+"|"+r.initial);
        if (!a[1].equals("leave") && !MtIme.answer(request,a[1].equals("ok"),a.length>2 ? a[2] : "")) System.exit(1);
    }
}
J
javac -encoding utf-8 -d "$work/classes" tools/mt/app/src/com/ducvd89/metaphor/MtIme.java "$work/ImeTest.java"
j() { java -Dfile.encoding=UTF-8 -Dstdout.encoding=UTF-8 -cp "$work/classes" com.ducvd89.metaphor.ImeTest "$@"; }
export LC_ALL=en_US.UTF-8
f=$work/ime.request
eq() { [[ $1 == "$2" ]] || { echo "FAIL $3: '$1' is not '$2'"; exit 1; }; echo "PASS: $3"; }
"$work/bridge" ask "$f" "Old name" "Name?" 12
eq "$("$work/bridge" poll "$f")" "0 " "no answer yet"
eq "$(j "$f" ok 'Néw náme')" "12|Name?|Old name" "the request as the runtime writes it"
[[ ! -e $f ]] || { echo "FAIL: the request is still there"; exit 1; }
eq "$("$work/bridge" poll "$f")" "1 Néw náme" "confirmed text, UTF-8"
eq "$("$work/bridge" poll "$f")" "0 " "an answer is read once"
"$work/bridge" ask "$f" "" "" 3
eq "$(j "$f" cancel)" "3||" "empty title and text"
eq "$("$work/bridge" poll "$f")" "2 " "cancelled"
"$work/bridge" ask "$f" "abcdefgh" "t" 4
eq "$(j "$f" leave)" "4|t|abcd" "the text is cut to the longest length"
printf 'nonsense\n' > "$f"
eq "$(j "$f" ok x)" "none" "an unreadable request"
eq "$("$work/bridge" poll "$f")" "2 " "is answered with cancel"
