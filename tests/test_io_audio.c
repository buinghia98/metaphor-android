/* src/runtime_audio.c's Android path (BB_NO_SDL) on the host: what reaches the output FIFO for each
 * sample format and channel count. No sound is played. */
#define _GNU_SOURCE
#define BB_NO_SDL 1
#include <time.h>
#include <unistd.h>
#ifdef __APPLE__
#define TIMER_ABSTIME 1
static int clock_nanosleep(clockid_t clock,int flags,const struct timespec *until,struct timespec *left) {
    (void)flags; (void)left;
    struct timespec now; clock_gettime(clock,&now);
    long long ns=(until->tv_sec-now.tv_sec)*1000000000ll+until->tv_nsec-now.tv_nsec;
    if (ns>0) { struct timespec d={(time_t)(ns/1000000000),(long)(ns%1000000000)}; nanosleep(&d,NULL); }
    return 0;
}
#endif
#include "../src/runtime_audio.c"
#include <assert.h>
#include <sys/stat.h>

uintptr_t runtime_lookup(const RuntimeExport *t,size_t n,const char *s) { (void)t; (void)n; (void)s; return 0; }

static int armed;
static int16_t first_heard[2];
static int fifo;
/* Takes the mixer's 512-frame periods at about real time (the FIFO is its clock) and keeps the
 * first non-silent stereo frame after `armed`. */
static void *reader(void *unused) {
    (void)unused;
    static int16_t period[512*2];
    for (;;) {
        size_t n=0;
        while (n<sizeof(period)) {
            ssize_t got=read(fifo,(char *)period+n,sizeof(period)-n);
            if (got<=0) return NULL;
            n+=(size_t)got;
        }
        for (int i=0;i<512 && __atomic_load_n(&armed,__ATOMIC_ACQUIRE);++i) if (period[2*i] || period[2*i+1]) {
            first_heard[0]=period[2*i]; first_heard[1]=period[2*i+1];
            __atomic_store_n(&armed,0,__ATOMIC_RELEASE);
        }
        usleep(9000);
    }
}
/* Plays three buffers of one constant frame; returns the first non-silent stereo frame heard. */
static void play(int type,uint32_t format,int channels,const void *frame,size_t frame_bytes,int16_t out[2]) {
    static unsigned char buffer[256*8*4];
    for (int f=0;f<256;++f) memcpy(buffer+(size_t)f*frame_bytes,frame,frame_bytes);
    usleep(200000); /* what an earlier port left in the pipe */
    first_heard[0]=first_heard[1]=0;
    __atomic_store_n(&armed,1,__ATOMIC_RELEASE);
    int32_t h=audio_open(255,type,0,256,48000,format);
    assert(h>0);
    PortState state;
    assert(audio_state(h,&state)==0 && (type!=0 || state.channel==(channels>2 ? 2 : channels)));
    for (int i=0;i<6;++i) assert(audio_output(h,buffer)==256*channels);
    assert(audio_output(h,NULL)==0);
    usleep(300000);
    assert(audio_close(h)==0);
    __atomic_store_n(&armed,0,__ATOMIC_RELEASE);
    out[0]=first_heard[0]; out[1]=first_heard[1];
}
static int near(int a,int b) { return a>=b-2 && a<=b+2; }

int main(int argc,char **argv) {
    assert(argc==2);
    char path[1024]; snprintf(path,sizeof(path),"%s/audio.fifo",argv[1]);
    unlink(path);
    assert(!mkfifo(path,0600));
    setenv("BB_AUDIO_FIFO",path,1); unsetenv("BB_AUDIO");
    char dump[1024]; snprintf(dump,sizeof(dump),"%s/dump.wav",argv[1]);
    setenv("BB_AUDIO_DUMP",dump,1);
    fifo=open(path,O_RDWR);
    assert(fifo>=0);
    pthread_t t; pthread_create(&t,NULL,reader,NULL);
    assert(audio_init()==0);
    int16_t o[2];
    { const float v[1]={0.5f}; play(0,3,1,v,4,o); assert(near(o[0],16384) && near(o[1],16384)); }
    { const float v[2]={0.25f,-0.5f}; play(1,4,2,v,8,o); assert(near(o[0],8192) && near(o[1],-16384)); }
    { const int16_t v[2]={1000,-2000}; play(0,1,2,v,4,o); assert(near(o[0],1000) && near(o[1],-2000)); }
    { const int16_t v[1]={3000}; play(4,0,1,v,2,o); assert(near(o[0],3000) && near(o[1],3000)); }
    setenv("BB_PAD_SPEAKER","0",1); /* the pad speaker is not heard, other ports are */
    { const int16_t v[1]={3000}; play(4,0,1,v,2,o); assert(!o[0] && !o[1]); }
    { const int16_t v[2]={1000,-2000}; play(0,1,2,v,4,o); assert(near(o[0],1000) && near(o[1],-2000)); }
    unsetenv("BB_PAD_SPEAKER");
    /* 8 channels, PS4 order L R C LFE SL SR BL BR: only the left surround sounds, at -6 dB. */
    { const float v[8]={0,0,0,0,0.8f,0,0,0}; play(0,5,8,v,32,o); assert(near(o[0],(int)(0.8*32768*0.5/2.7071)) && o[1]==0); }
    { const float v[8]={0,0,0.5f,0,0,0,0,0}; play(3,5,8,v,32,o); assert(near(o[0],(int)(0.5*32768*0.7071/2.7071)) && o[0]==o[1]); }

    /* Outputs with a port that has nothing ready still keeps time on the other one. */
    static float buffer[256*2];
    int32_t a=audio_open(255,0,0,256,48000,4), b=audio_open(255,1,0,256,48000,4);
    OutputParam both[2]={{a,NULL},{b,buffer}};
    uint64_t start=now_ns();
    for (int i=0;i<40;++i) assert(audio_outputs(both,2)>=0);
    double ms=(double)(now_ns()-start)/1e6;
    assert(ms>190 && ms<330); /* 39 periods of 5.33 ms */

    /* Two loud ports together clip the sum; the dump counts it. */
    {
        static int16_t loud[256*2];
        for (int i=0;i<512;++i) loud[i]=30000;
        assert(audio_close(a)==0 && audio_close(b)==0);
        const uint64_t before=rec.clipped;
        int32_t x=audio_open(255,0,0,256,48000,1), y=audio_open(255,0,0,256,48000,1);
        OutputParam two[2]={{x,loud},{y,loud}};
        for (int i=0;i<20;++i) assert(audio_outputs(two,2)>=0);
        usleep(100000);
        assert(audio_close(x)==0 && audio_close(y)==0);
        assert(rec.clipped>before);
    }
    /* A port the game starves for longer than its queue is counted. */
    {
        static int16_t tone[256*2];
        for (int i=0;i<512;++i) tone[i]=100;
        const uint64_t late=rec.late, under=rec.underruns;
        int32_t x=audio_open(255,0,0,256,48000,1);
        for (int i=0;i<8;++i) assert(audio_output(x,tone)==512);
        usleep(60000);
        for (int i=0;i<8;++i) assert(audio_output(x,tone)==512);
        assert(audio_close(x)==0);
        assert(rec.late>late && rec.underruns>under && rec.prefill>0);
    }
    usleep(1300000); /* the mixed file's header is brought up to date each second */
    runtime_audio_report();
    {
        FILE *f=fopen(dump,"rb"); assert(f);
        unsigned char h[44]; assert(fread(h,1,44,f)==44 && !memcmp(h,"RIFF",4) && h[22]==2);
        uint32_t bytes; memcpy(&bytes,h+40,4); assert(bytes>=48000*4);
        int16_t v[2]; int seen=0;
        while (fread(v,2,2,f)==2) seen+=v[0]==1000 && v[1]==-2000;
        fclose(f);
        assert(seen>=256);
        char csv[1024]; snprintf(csv,sizeof(csv),"%s/dump.csv",argv[1]);
        char line[128]; int m=0, g=0;
        f=fopen(csv,"r"); assert(f);
        while (fgets(line,sizeof(line),f)) { m+=strstr(line,",M,")!=NULL; g+=strstr(line,",G,")!=NULL; }
        fclose(f);
        assert(m>100 && g>50);
    }

    puts("PASS: audio formats, pacing, dump");
    return 0;
}
