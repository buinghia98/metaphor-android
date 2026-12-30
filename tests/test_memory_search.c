/* SPDX-License-Identifier: GPL-3.0-or-later
 * runtime_memory_search_file.h: numbers found in a file with holes, at piece borders too; exact places, no false ones. */
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include "runtime_memory_search_file.h"

static void put(int fd, uint64_t at, uint32_t v) { assert(pwrite(fd,&v,4,(off_t)at)==4); }
int main(void) {
    const uint64_t total=UINT64_C(64)<<20;
    const int fd=open("pool",O_RDWR|O_CREAT|O_TRUNC,0600);
    assert(fd>=0 && !ftruncate(fd,(off_t)total));
    const uint32_t a=0x43481234, b=0x40490fdb;
    const uint64_t places[]={0,4092,(1<<20)-4,1<<20,(5<<20)+12,(40<<20)+8000,total-4};
    enum { N=sizeof(places)/sizeof(*places) };
    for (int i=0;i<N;++i) put(fd,places[i],i&1 ? b+2 : a-1);
    put(fd,(7<<20),a+3); put(fd,(7<<20)+4,b-3); /* just too far */
    put(fd,(5<<20)+8,77); put(fd,(5<<20)+40,88);
    const uint32_t want[2]={a,b};
    RuntimeMemoryHit hits[N];
    memset(hits,0,sizeof(hits));
    assert(search_file(fd,total,want,2,2,hits,N)==N);
    for (int i=0;i<N;++i) assert(hits[i].address==places[i] && hits[i].which==(uint32_t)(i&1) && hits[i].around[4]==(i&1 ? b+2 : a-1));
    assert(hits[4].around[3]==77 && hits[4].around[11]==88);
    assert(search_file(fd,total,want,2,2,hits,2)==N); /* counted beyond what fits */
    assert(search_file(fd,total,want,1,0,hits,N)==0);
    close(fd); unlink("pool");
    puts("memory search: ok");
    return 0;
}
