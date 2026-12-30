/* SPDX-License-Identifier: GPL-3.0-or-later
 * The search of runtime_memory_search.h over an open file with holes; `address` is the place in the file. */
#pragma once
#include <errno.h>
#include <stdlib.h>
#include <unistd.h>
#include "runtime_memory_search.h"
static size_t search_file(int fd, uint64_t total, const uint32_t *values, unsigned count, uint32_t near, RuntimeMemoryHit *hits, size_t max) {
    enum { WORDS=1<<18 };
    uint32_t want[4]={0};
    if (!count) return 0;
    for (unsigned i=0;i<4;++i) want[i]=values[i<count ? i : 0]-near;
    uint32_t *piece=malloc(WORDS*4);
    if (!piece) return 0;
    size_t found=0;
    for (uint64_t at=0;at<total;) {
        const off_t data=lseek(fd,(off_t)at,SEEK_DATA);
        if (data<0 && errno==ENXIO) break; /* holes to the end */
        if (data>0 && (uint64_t)data>at) at=(uint64_t)data&~UINT64_C(4095);
        const ssize_t got=pread(fd,piece,WORDS*4,(off_t)at);
        if (got<=0) break;
        const size_t words=(size_t)got/4;
        for (size_t block=0;block<words;block+=64) { /* 64 words at once: the compiler's vectors */
            const size_t end=block+64<words ? block+64 : words;
            uint32_t any=0;
            for (size_t i=block;i<end;++i)
                any|=(uint32_t)((piece[i]-want[0]<=2*near)|(piece[i]-want[1]<=2*near)|(piece[i]-want[2]<=2*near)|(piece[i]-want[3]<=2*near));
            if (!any) continue;
            for (size_t i=block;i<end;++i) {
                unsigned which=0;
                while (which<count && piece[i]-want[which]>2*near) ++which;
                if (which==count) continue;
                if (found<max) {
                    RuntimeMemoryHit *h=&hits[found];
                    h->address=at+i*4;
                    h->which=which;
                    for (int k=0;k<12;++k) h->around[k]=i+k>=4 && i+k-4<words ? piece[i+k-4] : 0;
                }
                ++found;
            }
        }
        at+=(uint64_t)words*4;
        if (words<WORDS) break;
    }
    free(piece);
    return found;
}
