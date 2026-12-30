/* SPDX-License-Identifier: GPL-3.0-or-later
 * runtime_growth_maps.h: the lines of a maps file by kind. */
#include <assert.h>
#include "runtime_growth_maps.h"
int main(void) {
    static const char text[]=
        "1000000000-1000004000 rw-s 00000000 00:01 7  /memfd:bb-guest-memory (deleted)\n"
        "1000004000-1000005000 r--s 00004000 00:01 7  /memfd:bb-guest-memory (deleted)\n"
        "1000005000-1000006000 ---s 00005000 00:01 7  /memfd:bb-guest-memory (deleted)\n"
        "7000000000-7000002000 rw-s 00000000 00:05 9  /dev/kgsl-3d0\n"
        "7000002000-7000003000 rw-s 00000000 00:05 9  /dmabuf:\n"
        "7100000000-7100001000 rw-p 00000000 00:00 0  [anon:scudo:primary]\n"
        "7200000000-7200001000 ---p 00000000 00:00 0 \n"
        "7200001000-7200002000 rw-p 00000000 00:00 0\n"
        "7300000000-7300001000 r-xp 00000000 fd:00 5  /system/lib64/libc.so\n";
    FILE *f=tmpfile();
    assert(f && fputs(text,f)>=0);
    rewind(f);
    MapKinds k={0};
    count_maps(f,&k);
    fclose(f);
    assert(k.all==9 && k.game_rw==1 && k.game_ro==1 && k.game_none==1 && k.chip==2 && k.chip_kib==12);
    assert(k.heap==1 && k.guard==1 && k.nameless==1 && k.rest==1);
    puts("mappings by kind: ok");
    return 0;
}
