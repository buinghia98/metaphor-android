/* libSceAudioOut on SDL3 audio streams. sceAudioOutOutput returns once per
 * buffer period on a steady clock, like PS4 hardware: FMOD's output thread
 * reads 256-frame slots out of its mixer's 512-frame ring, and returning in
 * bursts (whenever the device pulls a quantum) lets it overtake the mixer and
 * play stale halves - a click every 10.7 ms. The lowest SDL queue level of
 * each window is steered to two buffers (silence prefill on underrun, ±3%
 * cadence corrections), which also absorbs device clock drift. Without an audio device (headless runs, BB_AUDIO=none)
 * ports only follow the clock.
 * Android (BB_NO_SDL, runtime.h): no SDL. Each port queues its samples in a ring; a mixer thread
 * mixes the rings into s16 stereo 48 kHz in 512-frame periods and writes them to the FIFO the app
 * plays (BB_AUDIO_FIFO, AudioBridge.java), exactly what SDL's disk driver produced there. The
 * blocking write into the small pipe is the device clock, as the disk driver's was.
 * Android without BB_AUDIO_FIFO (or with BB_AUDIO=aaudio): the mixer writes to an AAudio stream
 * itself, its blocking write being the clock.
 * BB_AUDIO_DUMP=<file.wav> (BB_NO_SDL builds): nobody can listen in a test, so what the mixer sends out
 * is written to that file, each port's own buffers to <file>.port<id>-<n>.wav (SDL channel order, after
 * the port's volume), and the faults and timestamps to <file>.csv; tools/mt/audio_report.py reads them.
 * The files hold the game's sound: never in a repository. Any other value of BB_AUDIO_DUMP: raw PCM
 * per port, as before. */
#define _GNU_SOURCE
#include "runtime.h"
#include "runtime_pause.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#ifndef BB_NO_SDL
#include <SDL3/SDL.h>
#endif

#define PORTS 25
#define ERR_NOT_OPENED ((int32_t)0x80260001)
#define ERR_INVALID_PORT ((int32_t)0x80260003)
#define ERR_INVALID_POINTER ((int32_t)0x80260004)
#define ERR_PORT_FULL ((int32_t)0x80260005)
#define ERR_INVALID_SIZE ((int32_t)0x80260006)
#define ERR_INVALID_FORMAT ((int32_t)0x80260007)
#define ERR_INVALID_FREQ ((int32_t)0x80260008)
#define ERR_INVALID_VOLUME ((int32_t)0x80260009)
#define ERR_INVALID_TYPE ((int32_t)0x8026000A)
#define ERR_ALREADY_INIT ((int32_t)0x8026000E)
#define ERR_NOT_INIT ((int32_t)0x8026000F)
#define VOLUME_0DB 32768

typedef struct {
    int used, type, channels, is_float, frames, sample_bytes, std_layout;
    int32_t volume[8];
#ifndef BB_NO_SDL
    SDL_AudioStream *stream;
#else
    unsigned char *ring; size_t ring_cap, ring_head, ring_len; pthread_mutex_t ring_lock;
#endif
    int sink;                       /* the port feeds the audio backend */
    uint64_t next_deadline_ns; /* next return of sceAudioOutOutput */
    int64_t adjust_ns; int window_min, window_count; /* queue level control */
    uint64_t last_output_us;
    pthread_mutex_t lock;
    FILE *dump;                     /* BB_AUDIO_DUMP: converted PCM per port, raw or WAV */
    uint64_t dump_bytes, dump_marked; int fed, short_frames; /* WAV dump: size for the header; has had a buffer;
                                       what the mixer missed since its last one */
    int stats;
    uint64_t stat_start_ns, stat_last_ns, stat_max_gap_ns; /* BB_AUDIO_STATS */
    unsigned stat_starved, stat_buffers; int stat_min_queued;
} Port;
typedef struct { uint16_t output; uint8_t channel, reserved; int16_t volume; uint16_t reroute; uint64_t flag, reserved64[2]; } PortState;
_Static_assert(sizeof(PortState)==32,"AudioOut port state layout");

static pthread_mutex_t table_lock=PTHREAD_MUTEX_INITIALIZER;
static Port ports[PORTS];
static int initialized, sdl_ready=-1;
static size_t buffers_out, ports_opened;

/* The game's clock: a pause leaves neither a gap nor a burst behind. */
static uint64_t now_ns(void) { return runtime_guest_clock(); }
static void sleep_until(uint64_t deadline) {
    do {
        const uint64_t host=runtime_host_time(deadline);
        struct timespec t={(time_t)(host/1000000000u),(long)(host%1000000000u)};
        while (clock_nanosleep(CLOCK_MONOTONIC,TIMER_ABSTIME,&t,NULL)) {}
    } while (now_ns()<deadline); /* a pause fell into the sleep */
}
/* ---- BB_AUDIO_DUMP=<file.wav> ---- */
static struct {
    FILE *csv, *mix; uint64_t mix_bytes, mix_marked; char base[3000]; unsigned opened;
    uint64_t periods, silent, underruns, clipped, late, prefill, dropped;
} rec;
static int dump_is_wav(const char *path) { size_t n=strlen(path); return n>4 && !strcmp(path+n-4,".wav"); }
/* The header is written again about once a second: the app is killed, not closed. */
static void wav_header(FILE *f, int channels, int is_float, uint64_t bytes) {
    unsigned char h[44]; const uint32_t data=bytes>0xffffff00u ? 0xffffff00u : (uint32_t)bytes;
    const uint32_t riff=data+36, rate=48000, block=(uint32_t)channels*(is_float ? 4u : 2u), per_s=rate*block, fmt=16;
    const uint16_t tag=is_float ? 3 : 1, ch=(uint16_t)channels, align=(uint16_t)block, bits=is_float ? 32 : 16;
    memcpy(h,"RIFF",4); memcpy(h+4,&riff,4); memcpy(h+8,"WAVEfmt ",8); memcpy(h+16,&fmt,4);
    memcpy(h+20,&tag,2); memcpy(h+22,&ch,2); memcpy(h+24,&rate,4); memcpy(h+28,&per_s,4);
    memcpy(h+32,&align,2); memcpy(h+34,&bits,2); memcpy(h+36,"data",4); memcpy(h+40,&data,4);
    long at=ftell(f);
    fseek(f,0,SEEK_SET); fwrite(h,1,sizeof h,f);
    if (at>(long)sizeof h) fseek(f,at,SEEK_SET);
    fflush(f);
}
static FILE *wav_open(const char *path, int channels, int is_float) {
    FILE *f=fopen(path,"wb");
    if (f) wav_header(f,channels,is_float,0);
    else fprintf(stderr,"Runtime: audio dump %s failed (%s)\n",path,strerror(errno));
    return f;
}
/* One line: time, what (O open, C close, G buffer from the game, L late buffer, P silence put before a
 * buffer, D buffer dropped, M mixed period, U port short in a period), port, two numbers. */
static void event(char what, int port, long a, long b) {
    if (rec.csv) fprintf(rec.csv,"%llu,%c,%d,%ld,%ld\n",(unsigned long long)now_ns(),what,port,a,b);
}
/* Under table_lock. */
static void dump_start(const char *path) {
    if (rec.csv || strlen(path)>=sizeof rec.base) return;
    strcpy(rec.base,path);
    rec.base[strlen(path)-4]=0;
    char name[3100];
    snprintf(name,sizeof name,"%s.csv",rec.base);
    if (!(rec.csv=fopen(name,"w"))) { fprintf(stderr,"Runtime: audio dump %s failed (%s)\n",name,strerror(errno)); return; }
    fputs("t_ns,what,port,a,b\n",rec.csv);
#ifdef BB_NO_SDL
    rec.mix=wav_open(path,2,0);
    printf("Runtime: audio dump to %s (with .csv and one .wav per port)\n",path);
#else
    printf("Runtime: audio dump: SDL mixes here, so only the ports' own .wav files and the .csv\n");
#endif
}
static void dump_counts(void) {
    if (!rec.csv) return;
    printf("Audio dump: %llu periods, %llu silent, underruns %llu, silence put in %llu, late buffers %llu, "
           "dropped %llu, clipped samples %llu\n",(unsigned long long)rec.periods,(unsigned long long)rec.silent,
           (unsigned long long)rec.underruns,(unsigned long long)rec.prefill,(unsigned long long)rec.late,
           (unsigned long long)rec.dropped,(unsigned long long)rec.clipped);
}
static void dump_port_buffer(Port *p, int id, const unsigned char *data, size_t bytes) {
    fwrite(data,1,bytes,p->dump);
    if (!rec.csv) return;
    long over=0;
    if (p->is_float) for (size_t i=0;i<bytes/4;++i) { float v; memcpy(&v,data+i*4,4); over+=v>1.0f || v<-1.0f; }
    event('G',id,p->frames,over);
    p->dump_bytes+=bytes;
    if (p->dump_bytes-p->dump_marked>=48000u*(unsigned)(p->channels*p->sample_bytes)) {
        wav_header(p->dump,p->channels,p->is_float,p->dump_bytes); p->dump_marked=p->dump_bytes;
    }
}

#ifndef BB_NO_SDL
static int audio_backend(void) {
    if (sdl_ready<0) {
        const char *mode=getenv("BB_AUDIO");
        sdl_ready = (!mode || strcmp(mode,"none")) && SDL_InitSubSystem(SDL_INIT_AUDIO);
        printf("Runtime: audio backend %s\n", sdl_ready ? SDL_GetCurrentAudioDriver() : "timer (silent)");
        /* SDL's disk driver (the Android app plays its file, a FIFO): the first device opened sets
         * the output format, so a fixed s16 stereo 48 kHz device is opened first and kept; the
         * game's ports join it and SDL converts and mixes them into it. */
        const char *driver=sdl_ready ? SDL_GetCurrentAudioDriver() : NULL;
        if (driver && !strcmp(driver,"disk")) {
            const SDL_AudioSpec spec={SDL_AUDIO_S16,2,48000};
            if (!SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,&spec))
                fprintf(stderr,"Runtime: disk audio device failed (%s)\n",SDL_GetError());
            else printf("Runtime: audio output s16 stereo 48 kHz to %s\n",getenv("SDL_AUDIO_DISK_OUTPUT_FILE") ? getenv("SDL_AUDIO_DISK_OUTPUT_FILE") : "sdlaudio.raw");
        }
    }
    return sdl_ready;
}
static int sink_open(Port *p) {
    SDL_AudioSpec spec={p->is_float ? SDL_AUDIO_F32 : SDL_AUDIO_S16, p->channels, 48000};
    p->stream=SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,&spec,NULL,NULL);
    if (p->stream) SDL_ResumeAudioStreamDevice(p->stream);
    else fprintf(stderr,"Runtime: SDL audio stream failed (%s); the port uses the timer sink\n",SDL_GetError());
    return p->stream!=NULL;
}
static void sink_close(Port *p) { if (p->stream) SDL_DestroyAudioStream(p->stream); p->stream=NULL; }
static int sink_queued(Port *p) { return SDL_GetAudioStreamQueued(p->stream); }
static void sink_put(Port *p, const void *data, int bytes) { SDL_PutAudioStreamData(p->stream,data,bytes); }
#else
#define MIX_FRAMES 512
static int fifo_fd=-1;
#ifdef __ANDROID__
/* libaaudio is loaded at run time: no library to add to the build. */
#include <dlfcn.h>
#include <aaudio/AAudio.h>
static struct {
    aaudio_result_t (*new_builder)(AAudioStreamBuilder **);
    void (*set_format)(AAudioStreamBuilder *,aaudio_format_t);
    void (*set_channels)(AAudioStreamBuilder *,int32_t);
    void (*set_rate)(AAudioStreamBuilder *,int32_t);
    void (*set_mode)(AAudioStreamBuilder *,aaudio_performance_mode_t);
    aaudio_result_t (*open)(AAudioStreamBuilder *,AAudioStream **);
    aaudio_result_t (*delete_builder)(AAudioStreamBuilder *);
    aaudio_result_t (*start)(AAudioStream *);
    aaudio_result_t (*write)(AAudioStream *,const void *,int32_t,int64_t);
    aaudio_result_t (*close)(AAudioStream *);
} aa;
static AAudioStream *aa_stream;
static int aa_load(void) {
    void *so=dlopen("libaaudio.so",RTLD_NOW);
    if (!so) return 0;
#define AA(field,symbol) if (!(*(void **)&aa.field=dlsym(so,symbol))) return 0;
    AA(new_builder,"AAudio_createStreamBuilder") AA(set_format,"AAudioStreamBuilder_setFormat")
    AA(set_channels,"AAudioStreamBuilder_setChannelCount") AA(set_rate,"AAudioStreamBuilder_setSampleRate")
    AA(set_mode,"AAudioStreamBuilder_setPerformanceMode") AA(open,"AAudioStreamBuilder_openStream")
    AA(delete_builder,"AAudioStreamBuilder_delete") AA(start,"AAudioStream_requestStart")
    AA(write,"AAudioStream_write") AA(close,"AAudioStream_close")
#undef AA
    return 1;
}
static int aa_open(void) {
    AAudioStreamBuilder *b;
    if (aa.new_builder(&b)!=AAUDIO_OK) return 0;
    aa.set_format(b,AAUDIO_FORMAT_PCM_I16); aa.set_channels(b,2); aa.set_rate(b,48000);
    aa.set_mode(b,AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    aaudio_result_t r=aa.open(b,&aa_stream);
    aa.delete_builder(b);
    if (r==AAUDIO_OK && aa.start(aa_stream)==AAUDIO_OK) return 1;
    if (r==AAUDIO_OK) aa.close(aa_stream);
    aa_stream=NULL;
    return 0;
}
/* A stream lost (headphones plugged, say) is opened again; meanwhile the period passes silent. */
static void aa_put(const int16_t *out) {
    int done=0;
    while (aa_stream && done<MIX_FRAMES) {
        aaudio_result_t n=aa.write(aa_stream,out+2*done,MIX_FRAMES-done,INT64_C(200000000));
        if (n<=0) break;
        done+=n;
    }
    if (done<MIX_FRAMES) {
        if (aa_stream) aa.close(aa_stream);
        aa_stream=NULL;
        usleep((MIX_FRAMES-done)*1000000/48000);
        aa_open();
    }
}
#endif
static int audio_backend(void) {
    if (sdl_ready<0) {
        const char *mode=getenv("BB_AUDIO"), *path=getenv("BB_AUDIO_FIFO");
        sdl_ready=0;
#ifdef __ANDROID__
        if ((!mode || strcmp(mode,"none")) && (!path || !*path || (mode && !strcmp(mode,"aaudio")))) {
            sdl_ready=aa_load() && aa_open();
            if (!sdl_ready) fputs("Runtime: AAudio stream failed\n",stderr);
        } else
#endif
        if ((!mode || strcmp(mode,"none")) && path && *path) {
            /* Read-write like the app's own open: never blocks, whoever came first. */
            fifo_fd=open(path,O_RDWR|O_CLOEXEC);
            if (fifo_fd<0) fprintf(stderr,"Runtime: audio FIFO %s failed (%s)\n",path,strerror(errno));
            else sdl_ready=1;
        }
        printf("Runtime: audio backend %s\n",!sdl_ready ? "timer (silent)" : fifo_fd>=0 ? "fifo (s16 stereo 48 kHz)" : "AAudio (s16 stereo 48 kHz)");
    }
    return sdl_ready;
}
/* Source samples (SDL channel order: FL FR FC LFE BL BR SL SR) of one frame to stereo. */
static void frame_to_stereo(const Port *p, const unsigned char *in, int *l, int *r) {
    float v[8];
    for (int c=0;c<p->channels;++c) {
        if (p->is_float) { float x; memcpy(&x,in+c*4,4); v[c]=x*32768.0f; }
        else { int16_t x; memcpy(&x,in+c*2,2); v[c]=x; }
    }
    float fl, fr;
    if (p->channels==1) fl=fr=v[0];
    else if (p->channels==2) { fl=v[0]; fr=v[1]; }
    else {
        /* 7.1 down to stereo: centre and surrounds at -3 / -6 dB, normalised so the sum cannot clip. */
        const float n=1.0f/2.7071f;
        fl=(v[0]+0.7071f*v[2]+0.5f*v[4]+0.5f*v[6])*n; fr=(v[1]+0.7071f*v[2]+0.5f*v[5]+0.5f*v[7])*n;
    }
    *l=(int)fl; *r=(int)fr;
}
static void *mixer_thread(void *arg) {
    (void)arg;
    int16_t out[MIX_FRAMES*2];
    static int32_t acc[MIX_FRAMES*2];
    unsigned char frame[8*4];
    for (;;) {
        memset(acc,0,sizeof acc);
        pthread_mutex_lock(&table_lock);
        for (int id=0;id<PORTS;++id) {
            Port *p=&ports[id];
            if (!p->used || !p->sink) continue;
            const size_t fb=(size_t)p->channels*(size_t)p->sample_bytes;
            pthread_mutex_lock(&p->ring_lock);
            int f=0;
            for (;f<MIX_FRAMES && p->ring_len>=fb;++f) {
                for (size_t i=0;i<fb;++i) frame[i]=p->ring[(p->ring_head+i)%p->ring_cap];
                p->ring_head=(p->ring_head+fb)%p->ring_cap; p->ring_len-=fb;
                int l, r; frame_to_stereo(p,frame,&l,&r);
                acc[2*f]+=l; acc[2*f+1]+=r;
            }
            if (p->fed) p->short_frames+=MIX_FRAMES-f;
            pthread_mutex_unlock(&p->ring_lock);
        }
        pthread_mutex_unlock(&table_lock);
        if (rec.mix) {
            long clipped=0, loud=0;
            for (int i=0;i<MIX_FRAMES*2;++i) { clipped+=acc[i]>32767 || acc[i]<-32768; loud+=acc[i]!=0; }
            rec.clipped+=(uint64_t)clipped; rec.silent+=!loud; ++rec.periods;
            event('M',-1,clipped,!loud);
        }
        for (int i=0;i<MIX_FRAMES*2;++i) out[i]=(int16_t)(acc[i]>32767 ? 32767 : acc[i]<-32768 ? -32768 : acc[i]);
        if (rec.mix) {
            fwrite(out,1,sizeof out,rec.mix); rec.mix_bytes+=sizeof out;
            if (rec.mix_bytes-rec.mix_marked>=48000u*4) { wav_header(rec.mix,2,0,rec.mix_bytes); fflush(rec.csv); rec.mix_marked=rec.mix_bytes; }
            if (rec.periods%(5*48000/MIX_FRAMES)==0) dump_counts();
        }
#ifdef __ANDROID__
        if (fifo_fd<0) { aa_put(out); continue; }
#endif
        const unsigned char *at=(const unsigned char *)out; size_t left=sizeof out;
        while (left) {
            ssize_t n=write(fifo_fd,at,left);
            if (n<0 && errno==EINTR) continue;
            if (n<0) { usleep(5000); continue; }
            at+=n; left-=(size_t)n;
        }
    }
    return NULL;
}
static int sink_open(Port *p) {
    p->ring_cap=(size_t)p->frames*(size_t)p->channels*(size_t)p->sample_bytes*16;
    p->ring=malloc(p->ring_cap); p->ring_head=p->ring_len=0;
    if (!p->ring) return 0;
    pthread_mutex_init(&p->ring_lock,NULL);
    static int started;
    if (!started) {
        pthread_t t; pthread_attr_t a; pthread_attr_init(&a); pthread_attr_setdetachstate(&a,PTHREAD_CREATE_DETACHED);
        started=pthread_create(&t,&a,mixer_thread,NULL)==0;
        pthread_attr_destroy(&a);
        if (!started) { free(p->ring); p->ring=NULL; return 0; }
    }
    return 1;
}
static void sink_close(Port *p) {
    /* Under table_lock (audio_close), like the mixer's walk: it never touches the ring after this. */
    p->sink=0; free(p->ring); p->ring=NULL;
}
static int sink_queued(Port *p) { pthread_mutex_lock(&p->ring_lock); int n=(int)p->ring_len; pthread_mutex_unlock(&p->ring_lock); return n; }
static void sink_put(Port *p, const void *data, int bytes) {
    pthread_mutex_lock(&p->ring_lock);
    if (p->ring_len+(size_t)bytes<=p->ring_cap) { /* overflow (the app is not reading): drop */
        size_t tail=(p->ring_head+p->ring_len)%p->ring_cap;
        for (int i=0;i<bytes;++i) p->ring[(tail+(size_t)i)%p->ring_cap]=((const unsigned char *)data)[i];
        p->ring_len+=(size_t)bytes;
    } else if (rec.csv) { ++rec.dropped; event('D',(int)(p-ports),bytes,0); }
    pthread_mutex_unlock(&p->ring_lock);
}
#endif
static int port_range(int type, int *first, int *last) {
    switch (type) {
    case 0: *first=0; *last=7; return 1;      /* main */
    case 1: *first=8; *last=8; return 1;      /* bgm */
    case 2: *first=9; *last=12; return 1;     /* voice */
    case 3: *first=13; *last=16; return 1;    /* personal */
    case 4: *first=17; *last=20; return 1;    /* pad speaker */
    case 126: *first=21; *last=22; return 1;  /* audio3d */
    case 127: *first=23; *last=24; return 1;  /* aux */
    default: return 0;
    }
}
static Port *port_of(int32_t handle, int32_t *error) {
    int id=handle & 0xff;
    if ((handle & 0x3f000000)!=0x20000000 || id>=PORTS) { *error=ERR_INVALID_PORT; return NULL; }
    if (!ports[id].used) { *error=ERR_NOT_OPENED; return NULL; }
    return &ports[id];
}

static ABI int32_t audio_init(void) {
    pthread_mutex_lock(&table_lock);
    int32_t r=initialized ? ERR_ALREADY_INIT : 0;
    initialized=1;
    pthread_mutex_unlock(&table_lock);
    return r;
}
static ABI int32_t audio_open(int32_t user, int32_t type, int32_t index, uint32_t length, uint32_t freq, uint32_t param) {
    (void)user; (void)index;
    if (!initialized) return ERR_NOT_INIT;
    if (!length || length>2048 || (length & 0xff)) return ERR_INVALID_SIZE;
    if (freq!=48000) return ERR_INVALID_FREQ;
    uint32_t format=param & 0xff;
    if (format>7) return ERR_INVALID_FORMAT;
    int first, last;
    if (!port_range(type,&first,&last)) return ERR_INVALID_TYPE;
    static const int channels[8]={1,2,8,1,2,8,8,8};
    pthread_mutex_lock(&table_lock);
    int id=-1;
    for (int i=first;i<=last;++i) if (!ports[i].used) { id=i; break; }
    if (id<0) { pthread_mutex_unlock(&table_lock); return ERR_PORT_FULL; }
    Port *p=&ports[id];
    memset(p,0,sizeof(*p));
    pthread_mutex_init(&p->lock,NULL);
    p->used=1; p->type=type; p->channels=channels[format]; p->is_float=format>=3 && format!=6;
    p->sample_bytes=p->is_float ? 4 : 2; p->frames=(int)length; p->std_layout=format>=6;
    for (int c=0;c<8;++c) p->volume[c]=VOLUME_0DB;
    /* The console plays the pad speaker on the controller; there is none here, so it is mixed into the output.
     * BB_PAD_SPEAKER=0: not heard (the port keeps its pace). */
    const char *pad_speaker=getenv("BB_PAD_SPEAKER");
    if (audio_backend() && !(type==4 && pad_speaker && !strcmp(pad_speaker,"0"))) p->sink=sink_open(p);
    p->stats=getenv("BB_AUDIO_STATS")!=NULL;
    const char *dump=getenv("BB_AUDIO_DUMP");
    if (dump && dump_is_wav(dump)) {
        dump_start(dump);
        if (rec.csv) {
            char path[3100];
            snprintf(path,sizeof(path),"%s.port%d-%u.wav",rec.base,id,rec.opened++);
            p->dump=wav_open(path,p->channels,p->is_float);
            event('O',id,p->channels,p->frames);
        }
    } else if (dump) {
        char path[4096];
        snprintf(path,sizeof(path),"%s.port%d.%dch.%s",dump,id,p->channels,p->is_float ? "f32" : "s16");
        p->dump=fopen(path,"wb");
    }
    ++ports_opened;
    pthread_mutex_unlock(&table_lock);
    printf("Runtime: audio port %d opened (type %d, %d ch, %s, %u frames)\n",id,type,p->channels,p->is_float ? "float" : "s16",length);
    return (type<<16) | id | 0x20000000;
}
static ABI int32_t audio_close(int32_t handle) {
    pthread_mutex_lock(&table_lock);
    int32_t error=0;
    Port *p=port_of(handle,&error);
    if (p) {
        pthread_mutex_lock(&p->lock);
        if (p->sink) sink_close(p);
        if (p->dump && rec.csv) { wav_header(p->dump,p->channels,p->is_float,p->dump_bytes); event('C',handle&0xff,0,0); fflush(rec.csv); }
        if (p->dump) fclose(p->dump);
        p->dump=NULL;
        p->sink=0; p->used=0;
        pthread_mutex_unlock(&p->lock);
    }
    pthread_mutex_unlock(&table_lock);
    return p ? 0 : error;
}
/* `pace`: wait for this port's next period. sceAudioOutOutputs waits once for all its ports. */
static int32_t output_port(int32_t handle, const void *data, int pace) {
    int32_t error=0;
    pthread_mutex_lock(&table_lock);
    Port *p=port_of(handle,&error);
    pthread_mutex_unlock(&table_lock);
    if (!p) return error;
    pthread_mutex_lock(&p->lock);
    size_t samples=(size_t)p->frames*(size_t)p->channels, bytes=samples*(size_t)p->sample_bytes;
    uint64_t period=(uint64_t)p->frames*1000000000u/48000u;
    if (!data && pace && p->next_deadline_ns && now_ns()<p->next_deadline_ns)
        sleep_until(p->next_deadline_ns); /* no data: return once the queued buffer has played */
    if (data) {
        /* Apply per-channel volume and map PS4 8ch (L R C LFE SL SR BL BR) to SDL 7.1 order. */
        unsigned char converted[2048*8*4];
        static const int remap[8]={0,1,2,3,6,7,4,5};
        for (size_t f=0;f<(size_t)p->frames;++f) for (int c=0;c<p->channels;++c) {
            int target=p->channels==8 && !p->std_layout ? remap[c] : c;
            size_t from=f*(size_t)p->channels+(size_t)c, to=f*(size_t)p->channels+(size_t)target;
            float gain=(float)p->volume[c]/VOLUME_0DB;
            if (p->is_float) { float v; memcpy(&v,(const char *)data+from*4,4); v*=gain; memcpy(converted+to*4,&v,4); }
            else { int16_t v; memcpy(&v,(const char *)data+from*2,2); v=(int16_t)((float)v*gain); memcpy(converted+to*2,&v,2); }
        }
        if (p->dump) dump_port_buffer(p,handle&0xff,converted,bytes);
        if (p->stats) {
            uint64_t now=now_ns();
            if (!p->stat_start_ns) { p->stat_start_ns=now; p->stat_min_queued=1<<30; }
            else if (now-p->stat_last_ns>p->stat_max_gap_ns) p->stat_max_gap_ns=now-p->stat_last_ns;
            p->stat_last_ns=now; ++p->stat_buffers;
            if (p->sink) {
                int queued=sink_queued(p);
                if (queued<p->stat_min_queued) p->stat_min_queued=queued;
                if (queued==0) ++p->stat_starved;
            }
            if (now-p->stat_start_ns>=5000000000u) {
                printf("Audio stats port %d: %u buffers/5s (expected %u), max gap %.2f ms, min queued %d bytes, starved %u\n",
                       (int)(p-ports),p->stat_buffers,(unsigned)(5u*48000u/(unsigned)p->frames),p->stat_max_gap_ns/1e6,
                       p->stat_min_queued,p->stat_starved);
                p->stat_start_ns=now; p->stat_max_gap_ns=0; p->stat_starved=0; p->stat_buffers=0; p->stat_min_queued=1<<30;
            }
        }
        if (pace) {
            uint64_t now=now_ns();
            if (rec.csv && p->next_deadline_ns && now>p->next_deadline_ns+period) {
                ++rec.late; event('L',handle&0xff,(long)((now-p->next_deadline_ns)/1000),0);
            }
            if (!p->next_deadline_ns || now>p->next_deadline_ns+8*period) p->next_deadline_ns=now; /* start or stall: restart cadence */
            else sleep_until(p->next_deadline_ns);
            p->next_deadline_ns+=period;
        }
        if (p->sink) {
            /* The device drains the queue in quanta (21 ms on PipeWire), so the level
               is a sawtooth: its minimum over ~32 buffers is what gets controlled. */
            int low=2*(int)bytes, queued=sink_queued(p);
            if (queued<(int)bytes) {
                static const unsigned char silence[2048*8*4];
                const int add=low-queued<(int)bytes ? low-queued : (int)bytes;
                if (rec.csv && p->fed) { ++rec.prefill; event('P',handle&0xff,add/(p->channels*p->sample_bytes),0); }
                sink_put(p,silence,add);
                queued=low;
            }
            if (!p->window_count || queued<p->window_min) p->window_min=queued;
            if (++p->window_count==32) {
                p->adjust_ns=p->window_min>low+2*(int)bytes ? (int64_t)(period/32) : p->window_min<low ? -(int64_t)(period/32) : 0;
                p->window_count=0;
            }
            p->next_deadline_ns+=(uint64_t)p->adjust_ns;
            sink_put(p,converted,(int)bytes);
            /* Frames the mixer missed count only when the port goes on: a hole inside the sound, not
               its end (a port that stops for a second or more has ended too). */
#ifdef BB_NO_SDL
            pthread_mutex_lock(&p->ring_lock);
            if (p->short_frames && rec.csv && now_ns()/1000-p->last_output_us<1000000) { ++rec.underruns; event('U',handle&0xff,p->short_frames,0); }
            p->short_frames=0;
            pthread_mutex_unlock(&p->ring_lock);
#endif
            p->fed=1;
        }
        ++buffers_out;
    }
    p->last_output_us=now_ns()/1000;
    pthread_mutex_unlock(&p->lock);
    return data ? (int32_t)samples : 0;
}
static ABI int32_t audio_output(int32_t handle, const void *data) { return output_port(handle,data,1); }
typedef struct { int32_t handle; const void *data; } OutputParam;
static ABI int32_t audio_outputs(const OutputParam *params, uint32_t count) {
    if (!params) return ERR_INVALID_POINTER;
    if (!count || count>PORTS) return ERR_PORT_FULL;
    int32_t result=0;
    /* One period per call for all ports (FMOD feeds main and BGM together): pacing every
       port would halve the rate and starve both. The first port with data keeps the time (a port
       with nothing ready passes NULL); with none, the first port's queued buffer is waited for. */
    uint32_t clock=0;
    for (uint32_t i=0;i<count;++i) if (params[i].data) { clock=i; break; }
    for (uint32_t i=0;i<count;++i) { int32_t r=output_port(params[i].handle,params[i].data,i==clock); if (r<0) return r; result=r; }
    return result;
}
static ABI int32_t audio_volume(int32_t handle, int32_t flags, const int32_t *volume) {
    int32_t error=0;
    pthread_mutex_lock(&table_lock);
    Port *p=port_of(handle,&error);
    pthread_mutex_unlock(&table_lock);
    if (!p) return error;
    if (!volume) return ERR_INVALID_POINTER;
    pthread_mutex_lock(&p->lock);
    for (int c=0;c<8;++c) if (flags & (1<<c)) {
        if (volume[c]<0 || volume[c]>VOLUME_0DB) { pthread_mutex_unlock(&p->lock); return ERR_INVALID_VOLUME; }
        p->volume[c]=volume[c];
    }
    pthread_mutex_unlock(&p->lock);
    return 0;
}
static ABI int32_t audio_state(int32_t handle, PortState *state) {
    int32_t error=0;
    pthread_mutex_lock(&table_lock);
    Port *p=port_of(handle,&error);
    pthread_mutex_unlock(&table_lock);
    if (!p) return error;
    if (!state) return ERR_INVALID_POINTER;
    memset(state,0,sizeof(*state));
    switch (p->type) {
    case 2: case 3: state->output=0x40; state->channel=1; break;          /* headphone */
    case 4: state->output=0x04; state->channel=1; state->volume=127; break; /* pad speaker */
    default: state->output=0x01; state->channel=(uint8_t)(p->channels>2 ? 2 : p->channels); break;
    }
    return 0;
}
static ABI int32_t audio_last_time(int32_t handle, uint64_t *time) {
    int32_t error=0;
    pthread_mutex_lock(&table_lock);
    Port *p=port_of(handle,&error);
    pthread_mutex_unlock(&table_lock);
    if (!p) return error;
    if (!time) return ERR_INVALID_POINTER;
    *time=p->last_output_us; return 0;
}

static const RuntimeExport exports[]={
    {"sceAudioOutInit",audio_init}, {"sceAudioOutOpen",audio_open}, {"sceAudioOutClose",audio_close},
    {"sceAudioOutOutput",audio_output}, {"sceAudioOutOutputs",audio_outputs},
    {"sceAudioOutSetVolume",audio_volume}, {"sceAudioOutGetPortState",audio_state},
    {"sceAudioOutGetLastOutputTime",audio_last_time},
};
uintptr_t runtime_audio_resolve(const char *name) { return RUNTIME_LOOKUP(exports,name); }
void runtime_audio_report(void) {
    printf("Runtime: audio ports opened=%zu, buffers output=%zu\n",ports_opened,buffers_out);
    dump_counts();
    if (rec.csv) fflush(rec.csv);
}
