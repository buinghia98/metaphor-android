/* libScePosix sockets as a console without a network answers them: sockets can be made, bound and
 * listened on; nothing ever arrives and nothing can be reached. Errors are FreeBSD's numbers.
 * Not done: connections over the loopback address between the game's own sockets (refused, logged).
 * Descriptors are 960..1023, above the files' and within select's 1024 bits (runtime_file.c's
 * close comes here first). */
#include "runtime.h"
#include "runtime_pause.h"
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#ifndef _WIN32
#define FIRST 960
#define COUNT 64
enum { G_EBADF=9, G_EINVAL=22, G_EMFILE=24, G_EAGAIN=35, G_ENOTSOCK=38, G_EDESTADDRREQ=39, G_EOPNOTSUPP=45,
       G_EAFNOSUPPORT=47, G_ENETUNREACH=51, G_ECONNABORTED=53, G_ENOTCONN=57, G_ECONNREFUSED=61, G_EFAULT=14 };
typedef struct { int used, type, bound, listening, down, nonblocking; uint32_t serial; } Socket;
typedef struct { int64_t sec, usec; } GuestTimeval;
typedef struct { uint64_t bits[16]; } GuestFdSet;
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static Socket sockets[COUNT];
static uint32_t serial;

void runtime_thread_testcancel(void); /* runtime_thread.c (the Mac test has its own) */

static int32_t fail(int e) { *runtime_errno()=e; return -1; }
/* The socket behind fd with the lock held, or NULL with the lock released and errno set. */
static Socket *take(int fd) {
    pthread_mutex_lock(&lock);
    if (fd>=FIRST && fd<FIRST+COUNT && sockets[fd-FIRST].used) return &sockets[fd-FIRST];
    pthread_mutex_unlock(&lock);
    *runtime_errno()=fd>=0 && fd<FIRST ? G_ENOTSOCK : G_EBADF;
    return NULL;
}
static int32_t done(int e) { pthread_mutex_unlock(&lock); return e ? fail(e) : 0; }
static void nap(uint64_t ns) {
    struct timespec t={0,(long)(ns<10000000 ? ns : 10000000)};
    nanosleep(&t,NULL);
    runtime_thread_testcancel();
}
static ABI int32_t guest_socket(int domain,int type,int protocol) {
    (void)protocol;
    if (domain!=2) return fail(G_EAFNOSUPPORT);       /* AF_INET only */
    if (type!=1 && type!=2) return fail(G_EINVAL);    /* stream, datagram */
    pthread_mutex_lock(&lock);
    for (int i=0;i<COUNT;++i) if (!sockets[i].used) {
        sockets[i]=(Socket){.used=1,.type=type,.serial=++serial};
        pthread_mutex_unlock(&lock);
        return FIRST+i;
    }
    pthread_mutex_unlock(&lock);
    return fail(G_EMFILE);
}
/* 0: fd was a socket and is closed; -1: not a socket. */
int runtime_socket_close(int fd) {
    if (fd<FIRST || fd>=FIRST+COUNT) return -1;
    pthread_mutex_lock(&lock);
    const int was=sockets[fd-FIRST].used;
    sockets[fd-FIRST].used=0;
    pthread_mutex_unlock(&lock);
    return was ? 0 : -1;
}
static ABI int32_t guest_bind(int fd,const void *address,uint32_t length) {
    Socket *s=take(fd);
    if (!s) return -1;
    if (!address) return done(G_EFAULT);
    if (length<8 || s->bound) return done(G_EINVAL);
    s->bound=1; return done(0);
}
static ABI int32_t guest_listen(int fd,int backlog) {
    (void)backlog;
    Socket *s=take(fd);
    if (!s) return -1;
    if (s->type!=1) return done(G_EOPNOTSUPP);
    s->listening=1; return done(0);
}
static ABI int32_t guest_connect(int fd,const unsigned char *address,uint32_t length) {
    Socket *s=take(fd);
    if (!s) return -1;
    if (!address) return done(G_EFAULT);
    if (length<8) return done(G_EINVAL);
    /* sockaddr_in: length, family, port, four address bytes */
    if (address[4]!=127) return done(G_ENETUNREACH);
    static int told;
    if (!told) { told=1; fputs("Runtime: connect to the loopback address is not done: refused\n",stderr); }
    return done(G_ECONNREFUSED);
}
/* Waits until the socket goes away or is shut down; returns the error that ends the call. */
static int32_t block_until_closed(int fd,uint32_t which) {
    for (;;) {
        nap(10000000);
        pthread_mutex_lock(&lock);
        const Socket *s=&sockets[fd-FIRST];
        const int gone=!s->used || s->serial!=which, down=!gone && s->down;
        pthread_mutex_unlock(&lock);
        if (gone) return fail(G_EBADF);
        if (down) return fail(G_ECONNABORTED);
    }
}
static ABI int32_t guest_accept(int fd,void *address,uint32_t *length) {
    (void)address; (void)length;
    Socket *s=take(fd);
    if (!s) return -1;
    if (!s->listening) return done(G_EINVAL);
    if (s->down) return done(G_ECONNABORTED);
    if (s->nonblocking) return done(G_EAGAIN);
    const uint32_t which=s->serial;
    pthread_mutex_unlock(&lock);
    return block_until_closed(fd,which);
}
static ABI int64_t guest_send(int fd,const void *data,uint64_t size,int flags) {
    (void)data; (void)size; (void)flags;
    Socket *s=take(fd);
    if (!s) return -1;
    return done(s->type==2 ? G_EDESTADDRREQ : G_ENOTCONN);
}
static ABI int64_t guest_recv(int fd,void *data,uint64_t size,int flags) {
    (void)data; (void)size;
    Socket *s=take(fd);
    if (!s) return -1;
    if (s->type==1) return done(G_ENOTCONN);
    if (s->nonblocking || (flags&0x80)) return done(G_EAGAIN); /* MSG_DONTWAIT */
    const uint32_t which=s->serial;
    pthread_mutex_unlock(&lock);
    return block_until_closed(fd,which);
}
static ABI int32_t guest_shutdown(int fd,int how) {
    Socket *s=take(fd);
    if (!s) return -1;
    if (how<0 || how>2) return done(G_EINVAL);
    if (!s->listening) return done(G_ENOTCONN);
    s->down=1; return done(0);
}
static ABI int32_t guest_setsockopt(int fd,int level,int name,const void *value,uint32_t length) {
    Socket *s=take(fd);
    if (!s) return -1;
    if (!value && length) return done(G_EFAULT);
    if (level==0xffff && name==0x1200) { /* SO_NBIO */
        if (length<4) return done(G_EINVAL);
        int32_t on; memcpy(&on,value,4);
        s->nonblocking=on!=0;
    }
    return done(0); /* the other options change nothing without a network */
}
static int has(const GuestFdSet *set,int fd) { return set && (set->bits[fd/64]>>(fd%64))&1; }
static void put(GuestFdSet *set,int fd) { set->bits[fd/64]|=UINT64_C(1)<<(fd%64); }
/* One look: the number of ready descriptors, or -(guest errno). Only datagram sockets (writable) and
 * files (always ready) ever are. */
static int look(int nfds,const GuestFdSet *in_r,const GuestFdSet *in_w,const GuestFdSet *in_e,GuestFdSet *r,GuestFdSet *w) {
    int ready=0;
    memset(r,0,sizeof(*r)); memset(w,0,sizeof(*w));
    pthread_mutex_lock(&lock);
    for (int fd=0;fd<nfds;++fd) {
        const int rd=has(in_r,fd), wr=has(in_w,fd);
        if (!rd && !wr && !has(in_e,fd)) continue;
        if (fd>=FIRST && fd<FIRST+COUNT) {
            const Socket *s=&sockets[fd-FIRST];
            if (!s->used) { ready=-G_EBADF; break; }
            if (wr && s->type==2) { put(w,fd); ++ready; }
            if (rd && s->down) { put(r,fd); ++ready; }
        } else {
            unsigned char stat[256];
            if (fd>2 && runtime_file_fstat(fd,stat)<0) { ready=-G_EBADF; break; }
            if (rd) { put(r,fd); ++ready; }
            if (wr) { put(w,fd); ++ready; }
        }
    }
    pthread_mutex_unlock(&lock);
    return ready;
}
static ABI int32_t guest_select(int nfds,GuestFdSet *readfds,GuestFdSet *writefds,GuestFdSet *errorfds,GuestTimeval *timeout) {
    if (nfds<0 || nfds>1024) return fail(G_EINVAL);
    if (timeout && (timeout->sec<0 || timeout->usec<0 || timeout->usec>=1000000)) return fail(G_EINVAL);
    const uint64_t start=runtime_guest_clock();
    const uint64_t wait=timeout ? (uint64_t)timeout->sec*1000000000+(uint64_t)timeout->usec*1000 : 0;
    for (;;) {
        GuestFdSet r,w;
        const int ready=look(nfds,readfds,writefds,errorfds,&r,&w);
        if (ready<0) return fail(-ready);
        const uint64_t passed=runtime_guest_clock()-start;
        if (ready || (timeout && passed>=wait)) {
            /* only the words that hold the first nfds bits are written */
            const size_t bytes=(size_t)(nfds+63)/64*8;
            if (readfds) memcpy(readfds,&r,bytes);
            if (writefds) memcpy(writefds,&w,bytes);
            if (errorfds) memset(errorfds,0,bytes);
            return ready;
        }
        nap(timeout ? wait-passed : 10000000);
    }
}

static const RuntimeExport exports[]={
    {"socket",guest_socket}, {"bind",guest_bind}, {"listen",guest_listen}, {"connect",guest_connect},
    {"accept",guest_accept}, {"send",guest_send}, {"recv",guest_recv}, {"shutdown",guest_shutdown},
    {"setsockopt",guest_setsockopt}, {"select",guest_select},
};
uintptr_t runtime_socket_resolve(const char *nid) { return RUNTIME_LOOKUP(exports,nid); }
#else
uintptr_t runtime_socket_resolve(const char *nid) { (void)nid; return 0; }
int runtime_socket_close(int fd) { (void)fd; return -1; }
#endif
