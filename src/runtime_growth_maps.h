/* SPDX-License-Identifier: GPL-3.0-or-later
 * /proc/self/maps by kind, for the once-a-minute "Growth mappings:" line (runtime_growth.c). */
#pragma once
#include <stdio.h>
#include <string.h>
typedef struct { long all, game_rw, game_ro, game_none, chip, chip_kib, heap, nameless, guard, rest; } MapKinds;
static void count_maps(FILE *f, MapKinds *k) {
    char line[1024];
    while (fgets(line,sizeof(line),f)) {
        unsigned long long from=0, to=0;
        char prot[8]={0};
        int name=0;
        if (sscanf(line,"%llx-%llx %7s %*s %*s %*s %n",&from,&to,prot,&name)<3) continue;
        const char *n=name ? line+name : "";
        ++k->all;
        if (strstr(n,"bb-guest-memory")) ++*(prot[1]=='w' ? &k->game_rw : prot[0]=='r' ? &k->game_ro : &k->game_none);
        else if (strstr(n,"kgsl") || strstr(n,"dmabuf") || strstr(n,"dma_heap")) { ++k->chip; k->chip_kib+=(long)((to-from)>>10); }
        else if (strstr(n,"scudo") || strstr(n,"bionic_alloc") || !strncmp(n,"[heap]",6)) ++k->heap;
        else if (!*n || *n=='\n') ++*(prot[0]=='-' ? &k->guard : &k->nameless);
        else ++k->rest;
    }
}
