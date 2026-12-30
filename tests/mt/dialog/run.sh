#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The system's messages against the app's answer: src/runtime_dialogs.c on one side, MtAsk.java on the other.
set -euo pipefail
cd -- "$(dirname -- "$0")/../../.."
[[ -z ${JAVA_HOME:-} && -d /opt/homebrew/opt/openjdk@17 ]] && JAVA_HOME=/opt/homebrew/opt/openjdk@17/libexec/openjdk.jdk/Contents/Home
export PATH="${JAVA_HOME:+$JAVA_HOME/bin:}$PATH"
work=$(mktemp -d)
trap 'rm -rf "${work:?}"' EXIT
cat > "$work/game.c" <<'C'
#include "runtime.h"
#include "runtime_mt.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>
uintptr_t runtime_lookup(const RuntimeExport *table,size_t count,const char *name) {
    for (size_t k=0;k<count;++k) if (!strcmp(name,table[k].name)) return (uintptr_t)table[k].function;
    return 0;
}
/* game <error code>: opens the error dialog, says when it asks, and when it is finished. */
int main(int argc,char **argv) {
    if (argc<2) return 2;
    typedef int32_t (ABI *F0)(void); typedef int32_t (ABI *F1)(const uint32_t *);
    uint32_t param[4]={16,0,1,0};
    param[1]=(uint32_t)strtoul(argv[1],NULL,0);
    setvbuf(stdout,NULL,_IONBF,0);
    if (((F0)runtime_dialogs_resolve("sceErrorDialogInitialize"))() || ((F1)runtime_dialogs_resolve("sceErrorDialogOpen"))(param)) return 1;
    F0 update=(F0)runtime_dialogs_resolve("sceErrorDialogUpdateStatus");
    for (int i=0;i<4000 && update()==2;++i) usleep(5000);
    return update()!=3;
}
C
cc -std=c11 -Wall -Wextra -Werror -Isrc -include stdlib.h -o "$work/game" "$work/game.c" src/runtime_dialogs.c
cat > "$work/AskTest.java" <<'J'
package com.ducvd89.metaphor;
import java.io.File;
public final class AskTest {
    public static void main(String[] a) throws Exception {
        File request=new File(a[0]);
        MtAsk.Request r=null;
        for (int i=0;i<400 && r==null;++i) { r=MtAsk.read(request); if (r==null) Thread.sleep(25); }
        if (r==null) { System.out.println("none"); return; }
        for (int i=0;i<4;++i) { MtAsk.shown(request); Thread.sleep(100); }
        System.out.println(r.title+"|"+r.message.replace('\n',' '));
        MtAsk.answer(request,r);
        if (MtAsk.megabytes(70)!=3 || MtAsk.megabytes(0)!=1 || MtAsk.megabytes(32)!=1) System.exit(1);
        for (String k:new String[]{"save-space","save-space-continue","save-damaged","store","sign-in","other"})
            if (MtAsk.of("1",k,64).message.isEmpty()) System.exit(1);
    }
}
J
javac -encoding utf-8 -d "$work/classes" tools/mt/app/src/com/ducvd89/metaphor/MtAsk.java "$work/AskTest.java"
f=$work/dialog.request
eq() { [[ $1 == "$2" ]] || { echo "FAIL $3: '$1' is not '$2'"; exit 1; }; echo "PASS: $3"; }
BB_DIALOG_FILE=$f "$work/game" 0x80551234 > "$work/game.log" &
game=$!
eq "$(java -cp "$work/classes" com.ducvd89.metaphor.AskTest "$f")" \
    "The game reported an error|Error code 0x80551234. This one is about PlayStation Network, which this app does not have." "the request as the runtime writes it"
wait "$game" || { echo "FAIL: the game's dialog did not finish"; exit 1; }
grep -q "closed by the player" "$work/game.log" || { echo "FAIL: not taken as answered"; cat "$work/game.log"; exit 1; }
[[ ! -e $f && ! -e $f.result && ! -e $f.shown ]] || { echo "FAIL: files left"; exit 1; }
echo "PASS: answered, and nothing left behind"
