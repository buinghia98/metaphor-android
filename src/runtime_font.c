/* libSceFont and libSceFontFt, as far as Metaphor imports them (26 functions).
 * Structures, error codes and behaviour follow shadPS4's src/core/libraries/font (Copyright 2024-2026
 * shadPS4 Emulator Project, GPL-2.0-or-later), written anew and much smaller. Glyphs are read and drawn by
 * stb_truetype (third_party/stb, public domain / MIT) instead of FreeType: metrics are computed from font
 * units with FreeType's unhinted 26.6 rounding (tests/test_font.c compares), coverage differs slightly.
 * The PS4's system fonts are not ours: a system font set is made of Android's free fonts (Roboto, Noto Sans
 * CJK, Noto Symbols; OFL / Apache-2.0) from /system/fonts, or from BB_FONT_DIR.
 * The library, renderer, font handles are allocated through the game's own memory callbacks. */
#define _GNU_SOURCE
#include "runtime.h"
#include "guest_cpu.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "../third_party/stb/stb_truetype.h"
#pragma GCC diagnostic pop

#define E_PARAMETER ((int32_t)0x80460002)
#define E_MEMORY ((int32_t)0x80460003)
#define E_LIBRARY ((int32_t)0x80460004)
#define E_HANDLE ((int32_t)0x80460005)
#define E_RENDERER ((int32_t)0x80460007)
#define E_ALLOCATION ((int32_t)0x80460010)
#define E_FS_OPEN ((int32_t)0x80460011)
#define E_FORMAT ((int32_t)0x80460019)
#define E_FUNCTION ((int32_t)0x80460020)
#define E_SPECIFIED ((int32_t)0x80460021)
#define E_ATTACHED ((int32_t)0x80460022)
#define E_FONTSET ((int32_t)0x80460031)
#define E_OPEN_MAX ((int32_t)0x80460033)
#define E_CODE ((int32_t)0x80460041)
#define E_GLYPH ((int32_t)0x80460042)
#define E_SURFACE ((int32_t)0x80460050)
#define E_BOUND ((int32_t)0x80460060)
#define E_NOT_BOUND ((int32_t)0x80460061)

enum { MAGIC_MEM=0x0F00, MAGIC_LIBRARY=0x0F01, MAGIC_FONT=0x0F02, MAGIC_RENDERER=0x0F07 };

typedef struct { uint64_t alloc, dealloc, realloc_fn, calloc_fn, mspace_create, mspace_destroy; } MemInterface;
typedef struct {
    uint16_t kind, attributes; uint32_t region_size; void *region; void *mspace;
    const MemInterface *iface; uint64_t on_destroy; void *destroy_arg; void *context[2];
} FontMem;
typedef struct {
    float width, height;
    struct { float bearing_x, bearing_y, advance; } horizontal, vertical;
} GlyphMetrics;
typedef struct {
    uint8_t *buffer; int32_t width_byte; int8_t pixel_size; uint8_t pad0, style_flag, pad1;
    int32_t width, height; uint32_t x0, y0, x1, y1; uint64_t reserved[11];
} Surface;
typedef struct {
    const void *stage;
    struct { uint8_t *address; uint32_t width_byte; uint8_t pixel_size, format; uint16_t pad; } image;
    struct { uint32_t x, y, w, h; } update;
    struct { float bearing_x, bearing_y, advance, stride; uint32_t width, height; } metrics;
} RenderOutput;
typedef struct { float baseline, line_advance, effect_height; } HorizontalLayout;
_Static_assert(sizeof(FontMem)==64 && sizeof(GlyphMetrics)==32 && sizeof(Surface)==128 && sizeof(RenderOutput)==64,"libSceFont layouts");

/* A font file in memory; shared by a handle and its instances. */
typedef struct {
    stbtt_fontinfo info; const uint8_t *data; uint8_t *owned; int units, refs;
} Face;
/* The free fonts that stand in for a system font set: tried in order for each character. */
#define SYSTEM_FACES 6
typedef struct {
    uint16_t magic, pad;
    FontMem memory; /* the caller's descriptor, copied: the callbacks and their mspace */
    int system_fonts, external_fonts, cache_attached;
    uint32_t external_max, open_count;
} Library;
typedef struct { uint16_t magic, pad; FontMem memory; } Renderer;
typedef struct {
    uint16_t magic, pad;
    float scale_w, scale_h; /* pixels per em */
    float weight_x, weight_y, slant; /* weight: scale - 1 */
    int system, bold;
    Library *library; Renderer *renderer;
    Face *faces[SYSTEM_FACES]; int count;
} Font;
_Static_assert(sizeof(Font)<=0x100,"the handle is 0x100 bytes on the PS4");

static void say_once(const char *what) {
    static const char *said[16]; static unsigned count;
    for (unsigned i=0;i<count;++i) if (said[i]==what) return;
    if (count<16) said[count++]=what;
    fprintf(stderr,"Runtime: font: %s\n",what);
}

/* ---- the game's memory callbacks ---- */
static int memory_usable(const FontMem *m) { return m && m->kind==MAGIC_MEM && m->iface && m->iface->alloc && m->iface->dealloc; }
static void *guest_alloc(const FontMem *m, uint32_t size) {
    const uint64_t args[2]={(uint64_t)(uintptr_t)m->mspace,size};
    void *p=(void *)(uintptr_t)guest_cpu_call((uintptr_t)m->iface->alloc,2,args);
    if (p) memset(p,0,size);
    return p;
}
static void guest_free(const FontMem *m, void *p) {
    const uint64_t args[2]={(uint64_t)(uintptr_t)m->mspace,(uint64_t)(uintptr_t)p};
    guest_cpu_call((uintptr_t)m->iface->dealloc,2,args);
}

static int32_t ABI memory_init(FontMem *m, void *region, uint32_t size, const MemInterface *iface, void *mspace,
                               uint64_t destroy, void *destroy_arg) {
    if (!m) return E_PARAMETER;
    if (!iface) {
        m->kind=0;
        if (!region || !size) return E_PARAMETER;
        say_once("memory without callbacks (the library's own heap) is not done");
    }
    *m=(FontMem){.kind=MAGIC_MEM,.region_size=size,.region=region,.mspace=mspace,.iface=iface,
                 .on_destroy=destroy,.destroy_arg=destroy_arg,.context={NULL,mspace}};
    return 0;
}
static int32_t ABI memory_term(FontMem *m) {
    if (!m) return E_PARAMETER;
    if (m->kind!=MAGIC_MEM) return E_MEMORY;
    if (m->on_destroy) {
        m->kind=0;
        const uint64_t args[3]={(uint64_t)(uintptr_t)m,(uint64_t)(uintptr_t)m->mspace,(uint64_t)(uintptr_t)m->destroy_arg};
        guest_cpu_call((uintptr_t)m->on_destroy,3,args);
    } else memset(m,0,sizeof(*m));
    return 0;
}

/* ---- library and renderer ---- */
/* sceFontSelect*Ft return tables the game only hands back to the creation calls. */
static const uint64_t library_selection[8]={1}, renderer_selection[8]={2};
static const void *ABI select_library_ft(int value) { return value ? NULL : library_selection; }
static const void *ABI select_renderer_ft(int value) { return value ? NULL : renderer_selection; }

static int32_t ABI create_library(const FontMem *m, const void *selection, uint64_t edition, Library **out) {
    (void)edition;
    if (out) *out=NULL;
    if (!m) return E_PARAMETER;
    if (!memory_usable(m)) return E_MEMORY;
    if (selection!=library_selection || !out) return E_PARAMETER;
    Library *l=guest_alloc(m,0x100);
    if (!l) return E_ALLOCATION;
    l->magic=MAGIC_LIBRARY; l->memory=*m;
    *out=l;
    return 0;
}
static int library_ok(const Library *l) { return l && l->magic==MAGIC_LIBRARY; }
static int32_t ABI destroy_library(Library **p) {
    if (!p) return E_PARAMETER;
    Library *l=*p;
    if (!library_ok(l)) return E_LIBRARY;
    const FontMem m=l->memory;
    l->magic=0;
    guest_free(&m,l);
    *p=NULL;
    return 0;
}
static int32_t ABI create_renderer(const FontMem *m, const void *selection, uint64_t edition, Renderer **out) {
    (void)edition;
    if (out) *out=NULL;
    if (!m) return E_PARAMETER;
    if (!memory_usable(m)) return E_MEMORY;
    if (selection!=renderer_selection || !out) return E_PARAMETER;
    Renderer *r=guest_alloc(m,sizeof(Renderer));
    if (!r) return E_ALLOCATION;
    r->magic=MAGIC_RENDERER; r->memory=*m;
    *out=r;
    return 0;
}
static int32_t ABI destroy_renderer(Renderer **p) {
    if (!p) return E_PARAMETER;
    Renderer *r=*p;
    if (!r || r->magic!=MAGIC_RENDERER) return E_RENDERER;
    const FontMem m=r->memory;
    r->magic=0;
    guest_free(&m,r);
    *p=NULL;
    return 0;
}
static int32_t ABI support_system_fonts(Library *l) {
    if (!library_ok(l)) return E_LIBRARY;
    if (l->system_fonts) return E_SPECIFIED;
    l->system_fonts=1;
    return 0;
}
static int32_t ABI support_external_fonts(Library *l, uint32_t max, uint32_t formats) {
    (void)formats; /* TrueType and OpenType (TrueType or CFF outlines) are what stb_truetype reads */
    if (!library_ok(l)) return E_LIBRARY;
    if (l->external_fonts) return E_SPECIFIED;
    l->external_fonts=1; l->external_max=max;
    return 0;
}
static int32_t ABI attach_device_cache(Library *l, void *buffer, uint32_t size) {
    (void)buffer; /* nothing is cached: every glyph is drawn when asked for */
    if (!library_ok(l)) return E_LIBRARY;
    if (l->cache_attached) return E_ATTACHED;
    if (size<0x1020) return E_PARAMETER;
    l->cache_attached=1;
    return 0;
}

/* ---- faces ---- */
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3]; }
static Face *face_new(const uint8_t *data, int index) {
    const int offset=stbtt_GetFontOffsetForIndex(data,index);
    if (offset<0) return NULL;
    Face *f=calloc(1,sizeof(*f));
    if (!f) return NULL;
    f->data=data; f->refs=1;
    if (!stbtt_InitFont(&f->info,data,offset)) { free(f); return NULL; }
    f->units=ttUSHORT((uint8_t *)data+f->info.head+18);
    if (!f->units) { free(f); return NULL; }
    return f;
}
static void face_drop(Face *f) {
    if (f && !__atomic_sub_fetch(&f->refs,1,__ATOMIC_ACQ_REL)) { free(f->owned); free(f); }
}
static uint8_t *read_file(const char *path, size_t *size) {
    FILE *file=fopen(path,"rb");
    if (!file) return NULL;
    uint8_t *data=NULL;
    if (!fseek(file,0,SEEK_END)) {
        const long length=ftell(file);
        if (length>12 && !fseek(file,0,SEEK_SET) && (data=malloc((size_t)length))) {
            if (fread(data,1,(size_t)length,file)==(size_t)length) *size=(size_t)length;
            else { free(data); data=NULL; }
        }
    }
    fclose(file);
    return data;
}

/* The stand-ins, each read once and kept. The Noto Sans CJK collection's faces are JP, KR, SC, TC (the order
 * Android's fonts.xml uses). */
enum { F_LATIN, F_JAPANESE, F_KOREAN, F_CHINESE, F_SYMBOLS, F_SYMBOLS2, F_COUNT };
static const struct { const char *file; int index; } system_files[F_COUNT]={
    {"Roboto-Regular.ttf",0}, {"NotoSansCJK-Regular.ttc",0}, {"NotoSansCJK-Regular.ttc",1}, {"NotoSansCJK-Regular.ttc",2},
    {"NotoSansSymbols-Regular-Subsetted.ttf",0}, {"NotoSansSymbols-Regular-Subsetted2.ttf",0},
};
static Face *system_face(int which) {
    static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
    static Face *faces[F_COUNT]; static int tried[F_COUNT];
    pthread_mutex_lock(&lock);
    if (!tried[which]) {
        tried[which]=1;
        const char *dir=getenv("BB_FONT_DIR");
        char path[1024]; size_t size; uint8_t *data=NULL;
        if (dir) { snprintf(path,sizeof(path),"%s/%s",dir,system_files[which].file); data=read_file(path,&size); }
        if (!data) { snprintf(path,sizeof(path),"/system/fonts/%s",system_files[which].file); data=read_file(path,&size); }
        if (data && (faces[which]=face_new(data,system_files[which].index))) faces[which]->owned=data;
        else {
            free(data);
            fprintf(stderr,"Runtime: font: stand-in %s (face %d) not readable\n",system_files[which].file,system_files[which].index);
        }
    }
    Face *f=faces[which];
    if (f) __atomic_add_fetch(&f->refs,1,__ATOMIC_ACQ_REL);
    pthread_mutex_unlock(&lock);
    return f;
}

/* ---- opening and closing ---- */
static int font_ok(const Font *f) { return f && f->magic==MAGIC_FONT; }
static Font *font_new(Library *l) {
    Font *f=guest_alloc(&l->memory,0x100);
    if (!f) return NULL;
    f->magic=MAGIC_FONT; f->library=l;
    return f;
}
static void font_default_scale(Font *f) { f->scale_w=f->scale_h=(float)f->faces[0]->units/64.0f; /* as shadPS4 */ }
static int32_t open_face(Library *l, const uint8_t *data, uint8_t *owned, uint32_t index, Font **out) {
    Face *face=face_new(data,(int)index);
    if (!face) { free(owned); return E_FORMAT; }
    face->owned=owned;
    Font *f=font_new(l);
    if (!f) { face_drop(face); return E_ALLOCATION; }
    f->faces[0]=face; f->count=1;
    font_default_scale(f);
    ++l->open_count;
    *out=f;
    return 0;
}
/* The first four bytes of a file stb_truetype can read. */
static int font_signature(const uint8_t *d) {
    const uint32_t tag=be32(d);
    return tag==0x00010000 || tag==0x4F54544F /* OTTO */ || tag==0x74746366 /* ttcf */ || tag==0x74727565 /* true */;
}
typedef struct { uint16_t tag, pad; uint32_t flags, sub_font; int32_t unique_id; const void *reserved[2]; } OpenParams;

static int32_t ABI open_font_memory(Library *l, const uint8_t *data, uint32_t size, const OpenParams *params, Font **out) {
    if (out) *out=NULL;
    if (!library_ok(l)) return E_LIBRARY;
    if (!data || !size || !out) return E_PARAMETER;
    if (!l->external_fonts) return E_FUNCTION;
    if (l->external_max && l->open_count>=l->external_max) return E_OPEN_MAX;
    if (size<12 || !font_signature(data)) return E_FORMAT;
    return open_face(l,data,NULL,params ? params->sub_font : 0,out);
}
static int32_t ABI open_font_file(Library *l, const char *path, uint32_t mode, const OpenParams *params, Font **out) {
    if (out) *out=NULL;
    if (!library_ok(l)) return E_LIBRARY;
    if (!path || !out || mode<1 || mode>3) return E_PARAMETER;
    if (!l->external_fonts) return E_FUNCTION;
    if (l->external_max && l->open_count>=l->external_max) return E_OPEN_MAX;
    char host[1024]; size_t size=0;
    if (!runtime_file_translate(path,host,sizeof(host))) return E_FS_OPEN;
    uint8_t *data=read_file(host,&size);
    if (!data) return E_FS_OPEN;
    if (!font_signature(data)) { free(data); return E_FORMAT; }
    return open_face(l,data,data,params ? params->sub_font : 0,out);
}
/* Font set types are 0x18ttssss / 0x19ttssss. Which scripts a set holds is shadPS4's reading of byte 1
 * (tt: 0x04, 0x24, ... Japanese; 0x24, 0xA0, ... Korean; 0x80, 0x90, ... simplified Chinese), and here only
 * chooses whose ideographs come first: every stand-in is a fallback in every set. A guess: a low nibble 7 is
 * a bold set; Android has no bold Noto Sans CJK, so bold is the regular face thickened. */
static int32_t ABI open_font_set(Library *l, uint32_t type, uint32_t mode, const OpenParams *params, Font **out) {
    (void)params;
    if (out) *out=NULL;
    if (!library_ok(l)) return E_LIBRARY;
    if (!out || mode<1 || mode>3) return E_PARAMETER;
    if (!l->system_fonts) return E_FUNCTION;
    if (type>>24!=0x18 && type>>24!=0x19) return E_FONTSET;
    const uint32_t tag=(type>>8)&0xFF;
    int order[SYSTEM_FACES]={F_LATIN,F_JAPANESE,F_CHINESE,F_KOREAN,F_SYMBOLS,F_SYMBOLS2};
    if (tag==0x80 || tag==0x90) { order[1]=F_CHINESE; order[2]=F_JAPANESE; }
    else if (tag==0xA0 || tag==0xB0) { order[1]=F_KOREAN; order[3]=F_JAPANESE; }
    Font *f=font_new(l);
    if (!f) return E_ALLOCATION;
    for (int i=0;i<SYSTEM_FACES;++i) if ((f->faces[f->count]=system_face(order[i]))) ++f->count;
    if (!f->count) { f->magic=0; guest_free(&l->memory,f); return E_FONTSET; }
    f->system=1; f->bold=(type&0x0F)==7;
    font_default_scale(f);
    *out=f;
    return 0;
}
static int32_t ABI open_font_instance(Font *source, Font *setup, Font **out) {
    if (out) *out=NULL;
    if (!font_ok(source)) return E_HANDLE;
    if (setup) say_once("a setup font for a new instance is not done");
    if (!out) return E_PARAMETER;
    Font *f=font_new(source->library);
    if (!f) return E_ALLOCATION;
    *f=*source;
    f->renderer=NULL;
    for (int i=0;i<f->count;++i) __atomic_add_fetch(&f->faces[i]->refs,1,__ATOMIC_ACQ_REL);
    if (!f->system) ++f->library->open_count;
    *out=f;
    return 0;
}
static int32_t ABI close_font(Font *f) {
    if (!font_ok(f)) return E_HANDLE;
    Library *l=f->library;
    if (!library_ok(l)) return E_LIBRARY;
    for (int i=0;i<f->count;++i) face_drop(f->faces[i]);
    if (!f->system && l->open_count) --l->open_count;
    f->magic=0;
    guest_free(&l->memory,f);
    return 0;
}
static int32_t ABI bind_renderer(Font *f, Renderer *r) {
    if (!font_ok(f)) return E_HANDLE;
    if (f->renderer) return E_BOUND;
    if (!r || r->magic!=MAGIC_RENDERER) return E_RENDERER;
    f->renderer=r;
    return 0;
}
static int32_t ABI unbind_renderer(Font *f) {
    if (!font_ok(f)) return E_HANDLE;
    if (!f->renderer) return E_NOT_BOUND;
    f->renderer=NULL;
    return 0;
}

/* ---- style ---- */
static float clamp_to(float v, float limit) { return v>limit ? limit : v<-limit ? -limit : v; }
static int32_t ABI set_scale_pixel(Font *f, float w, float h) {
    if (!font_ok(f)) return E_HANDLE;
    f->scale_w=w; f->scale_h=h;
    return 0;
}
static int32_t ABI set_effect_weight(Font *f, float x, float y, uint32_t mode) {
    if (mode) return E_PARAMETER;
    if (!font_ok(f)) return E_HANDLE;
    f->weight_x=clamp_to(x-1.0f,0.04f); f->weight_y=clamp_to(y-1.0f,0.04f);
    return 0;
}
static int32_t ABI set_effect_slant(Font *f, float ratio) {
    if (!font_ok(f)) return E_HANDLE;
    f->slant=clamp_to(ratio,1.0f);
    return 0;
}

/* ---- metrics ---- */
/* FreeType's FT_DivFix / FT_MulFix for a size of `pixels` per em: font units to 26.6. */
static int64_t fixed_scale(float pixels, int units) {
    if (!(pixels>0) || pixels>4096) return 0;
    const int64_t size=(int64_t)(pixels*64.0f);
    return ((size<<16)+units/2)/units;
}
static int32_t to26(int units, int64_t scale) {
    const int64_t v=(int64_t)units*scale;
    return (int32_t)(v<0 ? -((-v+0x8000)>>16) : (v+0x8000)>>16);
}
/* The face holding `code` and its glyph there; 0: none does. */
static int find_glyph(const Font *f, uint32_t code, const Face **face) {
    for (int i=0;i<f->count;++i) {
        const int glyph=stbtt_FindGlyphIndex(&f->faces[i]->info,(int)code);
        if (glyph) { *face=f->faces[i]; return glyph; }
    }
    return 0;
}
typedef struct {
    const Face *face; int glyph;
    int64_t scale_x, scale_y;
    int x0, y0, x1, y1; /* the outline's box in font units, slant applied; all 0: empty */
    stbtt_vertex *vertices; int count;
    int bold_x, bold_y; /* how much thicker, in 26.6 */
    GlyphMetrics metrics;
} Glyph;
static int32_t load_glyph(const Font *f, uint32_t code, Glyph *g) {
    memset(g,0,sizeof(*g));
    g->glyph=find_glyph(f,code,&g->face);
    if (!g->glyph) return E_GLYPH;
    g->scale_x=fixed_scale(f->scale_w,g->face->units);
    g->scale_y=fixed_scale(f->scale_h,g->face->units);
    if (!g->scale_x || !g->scale_y) return E_GLYPH;
    g->count=stbtt_GetGlyphShape(&g->face->info,g->glyph,&g->vertices);
    int first=1;
    for (int i=0;i<g->count;++i) {
        stbtt_vertex *v=&g->vertices[i];
        if (f->slant!=0.0f) {
            v->x=(stbtt_vertex_type)lrintf(v->x+f->slant*v->y);
            v->cx=(stbtt_vertex_type)lrintf(v->cx+f->slant*v->cy);
            v->cx1=(stbtt_vertex_type)lrintf(v->cx1+f->slant*v->cy1);
        }
        const int xs[3]={v->x,v->cx,v->cx1}, ys[3]={v->y,v->cy,v->cy1};
        const int points=v->type==STBTT_vcubic ? 3 : v->type==STBTT_vcurve ? 2 : 1;
        for (int k=0;k<points;++k) {
            if (first || xs[k]<g->x0) g->x0=xs[k];
            if (first || xs[k]>g->x1) g->x1=xs[k];
            if (first || ys[k]<g->y0) g->y0=ys[k];
            if (first || ys[k]>g->y1) g->y1=ys[k];
            first=0;
        }
    }
    int advance, bearing;
    stbtt_GetGlyphHMetrics(&g->face->info,g->glyph,&advance,&bearing);
    /* A guess at FreeType's emboldening: thicker by the weight's share of the em, plus 1/24 em for a bold set. */
    const float bold=f->bold ? 1.0f/24.0f : 0.0f;
    if (!first) {
        g->bold_x=f->weight_x+bold>0 ? (int)((f->weight_x+bold)*f->scale_w*64.0f) : 0;
        g->bold_y=f->weight_y+bold>0 ? (int)((f->weight_y+bold)*f->scale_h*64.0f) : 0;
    }
    const int32_t left=to26(g->x0,g->scale_x), right=to26(g->x1,g->scale_x)+g->bold_x;
    const int32_t bottom=to26(g->y0,g->scale_y), top=to26(g->y1,g->scale_y)+g->bold_y;
    g->metrics.width=(float)(right-left)/64.0f;
    g->metrics.height=(float)(top-bottom)/64.0f;
    g->metrics.horizontal.bearing_x=(float)left/64.0f;
    g->metrics.horizontal.bearing_y=(float)top/64.0f;
    g->metrics.horizontal.advance=(float)(to26(advance,g->scale_x)+g->bold_x)/64.0f;
    return 0;
}
static int32_t ABI get_char_glyph_metrics(Font *f, uint32_t code, GlyphMetrics *out) {
    if (out) memset(out,0,sizeof(*out));
    if (!font_ok(f)) return E_HANDLE;
    if (!code) return E_CODE;
    if (!out) return E_PARAMETER;
    Glyph g;
    const int32_t rc=load_glyph(f,code,&g);
    if (rc) return rc;
    stbtt_FreeShape(&g.face->info,g.vertices);
    *out=g.metrics;
    return 0;
}

/* The game's own fonts: from the font's bounding box, as shadPS4. A system set: from the Latin stand-in's
 * hhea table (a guess: the Noto CJK box is far taller than anything on the PS4). */
static void layout_of(const Font *f, HorizontalLayout *out) {
    const Face *face=f->faces[0];
    int top, bottom, x0, x1;
    if (f->system) stbtt_GetFontVMetrics(&face->info,&top,&bottom,NULL);
    else stbtt_GetFontBoundingBox(&face->info,&x0,&bottom,&x1,&top);
    const int64_t scale=fixed_scale(f->scale_h,face->units);
    int32_t y_max=to26(top,scale), y_min=to26(bottom,scale);
    const int32_t half=(int32_t)(f->weight_y*(float)to26(face->units,scale))/2;
    out->effect_height=(float)half/64.0f;
    out->baseline=(float)(y_max+half)/64.0f;
    out->line_advance=(float)(y_max-y_min+2*half)/64.0f;
}
static int32_t ABI get_horizontal_layout(Font *f, HorizontalLayout *out) {
    if (out) memset(out,0,sizeof(*out));
    if (!font_ok(f)) return E_HANDLE;
    if (!out) return E_PARAMETER;
    layout_of(f,out);
    return 0;
}

/* ---- rendering ---- */
static void ABI render_surface_init(Surface *s, void *buffer, int width_byte, int pixel_size, int width, int height) {
    if (!s) return;
    s->buffer=buffer; s->width_byte=width_byte; s->pixel_size=(int8_t)pixel_size;
    s->pad0=s->style_flag=s->pad1=0;
    s->width=width<0 ? 0 : width; s->height=height<0 ? 0 : height;
    s->x0=s->y0=0; s->x1=(uint32_t)s->width; s->y1=(uint32_t)s->height;
}
static uint32_t clamp_span(int64_t v, int32_t limit) { return v<0 ? 0 : v>limit ? (uint32_t)limit : (uint32_t)v; }
static void ABI render_surface_set_scissor(Surface *s, int x, int y, int w, int h) {
    if (!s) return;
    s->x0=clamp_span(x,s->width); s->y0=clamp_span(y,s->height);
    s->x1=clamp_span((int64_t)x+w,s->width); s->y1=clamp_span((int64_t)y+h,s->height);
}
/* Coverage spread towards +x by `amount` (26.6): the stroke gets that much thicker. */
static void thicken(uint8_t *bitmap, int amount, int step, int stride, int lines, int length) {
    for (int line=0;line<lines;++line) {
        uint8_t *p=bitmap+(size_t)line*stride;
        for (int i=length-1;i>0;--i) {
            unsigned best=p[(size_t)i*step];
            for (int back=1;(back-1)*64<amount && back<=i;++back) {
                const int part=amount-(back-1)*64;
                const unsigned v=p[(size_t)(i-back)*step]*(unsigned)(part>64 ? 64 : part)/64;
                if (v>best) best=v;
            }
            p[(size_t)i*step]=(uint8_t)best;
        }
    }
}

/* (x, y) is the pen on the surface, y counted from the top of the line: the baseline is y + the layout's
 * baseline (the game passes y = bearingY - baseline to have the glyph at the surface's corner). */
static int32_t ABI render_char_glyph_image(Font *f, uint32_t code, Surface *s, float x, float y,
                                           GlyphMetrics *metrics, RenderOutput *out) {
    if (metrics) memset(metrics,0,sizeof(*metrics));
    if (out) memset(out,0,sizeof(*out));
    if (!font_ok(f)) return E_HANDLE;
    if (!code) return E_CODE;
    if (!s || !metrics || !out) return E_PARAMETER;
    if (!f->renderer) return E_NOT_BOUND;
    if (!s->buffer || s->width<=0 || s->height<=0 || s->width_byte<=0 || (s->pixel_size!=1 && s->pixel_size!=4))
        return E_SURFACE;
    if (!(fabsf(x)<65536.0f) || !(fabsf(y)<65536.0f)) return E_PARAMETER;
    HorizontalLayout layout;
    layout_of(f,&layout);
    y+=layout.baseline;
    Glyph g;
    const int32_t rc=load_glyph(f,code,&g);
    if (rc) return rc;
    const float sx=(float)g.scale_x/(65536.0f*64.0f), sy=(float)g.scale_y/(65536.0f*64.0f);
    const float floor_x=floorf(x), floor_y=floorf(y);
    const float shift_x=(float)(int)((x-floor_x)*64.0f)/64.0f;
    const float shift_y=(float)(int)((y-floor_y)*64.0f)/64.0f;
    int ix=0, iy=0, w=0, h=0, extra_x=0, extra_y=0;
    uint8_t *bitmap=NULL;
    if (g.count>0 && g.x1>g.x0 && g.y1>g.y0) {
        ix=(int)floorf(g.x0*sx+shift_x); iy=(int)floorf(-g.y1*sy+shift_y);
        const int cover_w=(int)ceilf(g.x1*sx+shift_x)-ix, cover_h=(int)ceilf(-g.y0*sy+shift_y)-iy;
        extra_x=(g.bold_x+63)/64; extra_y=(g.bold_y+63)/64;
        w=cover_w+extra_x; h=cover_h+extra_y;
        if (w>8192 || h>8192 || !(bitmap=calloc((size_t)w,(size_t)h))) { stbtt_FreeShape(&g.face->info,g.vertices); return E_ALLOCATION; }
        stbtt__bitmap target={.w=cover_w,.h=cover_h,.stride=w,.pixels=bitmap+(size_t)extra_y*w};
        stbtt_Rasterize(&target,0.25f,g.vertices,g.count,sx,sy,shift_x,shift_y,ix,iy,1,NULL);
        if (g.bold_x) thicken(bitmap,g.bold_x,1,w,h,w);
        if (g.bold_y) { /* upwards: each pixel takes from those below */
            for (int col=0;col<w;++col) for (int row=0;row<h;++row) {
                unsigned best=bitmap[(size_t)row*w+col];
                for (int down=1;(down-1)*64<g.bold_y && row+down<h;++down) {
                    const int part=g.bold_y-(down-1)*64;
                    const unsigned v=bitmap[(size_t)(row+down)*w+col]*(unsigned)(part>64 ? 64 : part)/64;
                    if (v>best) best=v;
                }
                bitmap[(size_t)row*w+col]=(uint8_t)best;
            }
            iy-=extra_y;
        }
    }
    stbtt_FreeShape(&g.face->info,g.vertices);

    const int left=(int)floor_x+ix, top=(int)floor_y+iy;
    const int clip_x1=(int)clamp_span(s->x1,s->width), clip_y1=(int)clamp_span(s->y1,s->height);
    const int from_x=left>(int)s->x0 ? left : (int)s->x0, from_y=top>(int)s->y0 ? top : (int)s->y0;
    const int to_x=left+w<clip_x1 ? left+w : clip_x1, to_y=top+h<clip_y1 ? top+h : clip_y1;
    const int bpp=s->pixel_size;
    if (bitmap) for (int row=from_y;row<to_y;++row) {
        const uint8_t *src=bitmap+(size_t)(row-top)*w+(from_x-left);
        uint8_t *dst=s->buffer+(size_t)row*s->width_byte+(size_t)from_x*bpp;
        for (int col=from_x;col<to_x;++col,++src) for (int b=0;b<bpp;++b) *dst++=*src;
    }
    free(bitmap);

    *metrics=g.metrics;
    out->image.width_byte=(uint32_t)s->width_byte; out->image.pixel_size=(uint8_t)bpp;
    out->update.x=from_x<0 ? 0 : (uint32_t)from_x; out->update.y=from_y<0 ? 0 : (uint32_t)from_y;
    out->update.w=to_x>from_x ? (uint32_t)(to_x-from_x) : 0; out->update.h=to_y>from_y ? (uint32_t)(to_y-from_y) : 0;
    out->image.address=s->buffer+(size_t)out->update.y*s->width_byte+(size_t)out->update.x*bpp;
    /* the image metrics in whole pixels around the pen, as shadPS4 */
    const float left_f=x+g.metrics.horizontal.bearing_x, top_f=y+g.metrics.horizontal.bearing_y;
    const float right_f=left_f+g.metrics.width, bottom_f=top_f-g.metrics.height;
    const int left_i=(int)floorf(left_f), top_i=(int)ceilf(top_f), right_i=(int)ceilf(right_f), bottom_i=(int)floorf(bottom_f);
    const float advance_f=x+g.metrics.horizontal.advance;
    const int advance_i=(int)ceilf(advance_f);
    int stride=advance_i;
    if (advance_f!=(float)advance_i) {
        const int other=(int)(((float)right_i-right_f)+advance_f);
        stride=advance_f<=right_f ? right_i+1 : other;
        if (stride<other) stride=other;
    }
    out->metrics.bearing_x=(float)left_i-x; out->metrics.bearing_y=(float)top_i-y;
    out->metrics.advance=(float)advance_i-x; out->metrics.stride=(float)stride-x;
    out->metrics.width=right_i>left_i ? (uint32_t)(right_i-left_i) : 0;
    out->metrics.height=top_i>bottom_i ? (uint32_t)(top_i-bottom_i) : 0;
    return 0;
}

static const RuntimeExport exports[]={
    {"sceFontMemoryInit",memory_init},
    {"sceFontMemoryTerm",memory_term},
    {"sceFontSelectLibraryFt",select_library_ft},
    {"sceFontSelectRendererFt",select_renderer_ft},
    {"sceFontCreateLibraryWithEdition",create_library},
    {"sceFontDestroyLibrary",destroy_library},
    {"sceFontCreateRendererWithEdition",create_renderer},
    {"sceFontDestroyRenderer",destroy_renderer},
    {"sceFontSupportSystemFonts",support_system_fonts},
    {"sceFontSupportExternalFonts",support_external_fonts},
    {"sceFontAttachDeviceCacheBuffer",attach_device_cache},
    {"sceFontOpenFontMemory",open_font_memory},
    {"sceFontOpenFontFile",open_font_file},
    {"sceFontOpenFontSet",open_font_set},
    {"sceFontOpenFontInstance",open_font_instance},
    {"sceFontCloseFont",close_font},
    {"sceFontBindRenderer",bind_renderer},
    {"sceFontUnbindRenderer",unbind_renderer},
    {"sceFontSetScalePixel",set_scale_pixel},
    {"sceFontSetEffectWeight",set_effect_weight},
    {"sceFontSetEffectSlant",set_effect_slant},
    {"sceFontGetCharGlyphMetrics",get_char_glyph_metrics},
    {"sceFontGetHorizontalLayout",get_horizontal_layout},
    {"sceFontRenderSurfaceInit",render_surface_init},
    {"sceFontRenderSurfaceSetScissor",render_surface_set_scissor},
    {"sceFontRenderCharGlyphImage",render_char_glyph_image},
};
uintptr_t runtime_font_resolve(const char *name) { return RUNTIME_LOOKUP(exports,name); }
