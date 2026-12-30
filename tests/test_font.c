/* src/runtime_font.c (libSceFont) against FreeType, on the host. The game's memory callbacks are host
 * functions here (guest_cpu_call below calls them directly).
 *   cc -std=c11 -O1 -g -Wall -Wextra -Werror -I. -Isrc $(pkg-config --cflags freetype2) tests/test_font.c \
 *      $(pkg-config --libs freetype2) -lm -o out/font-test && out/font-test <font.ttf|otf|ttc> [...]
 * The first argument is also used as the system font set's Latin stand-in (BB_FONT_DIR). */
#include "../src/runtime_font.c"
#include <assert.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include <sys/stat.h>
#include <unistd.h>

uint64_t guest_cpu_call(uintptr_t fn, unsigned count, const uint64_t *args) {
    uint64_t a[3]={0};
    for (unsigned i=0;i<count;++i) a[i]=args[i];
    return ((uint64_t (*)(uint64_t,uint64_t,uint64_t))fn)(a[0],a[1],a[2]);
}
uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *name) {
    for (size_t i=0;i<count;++i) if (!strcmp(name,table[i].name)) return (uintptr_t)table[i].function;
    return 0;
}
int runtime_file_translate(const char *guest, char *out, size_t size) { return snprintf(out,size,"%s",guest)<(int)size; }

static int live, destroyed;
static void *test_alloc(void *mspace, uint32_t size) { assert(mspace==(void *)0x1234); ++live; return malloc(size); }
static void test_free(void *mspace, void *p) { assert(mspace==(void *)0x1234); --live; free(p); }
static void test_destroy(FontMem *m, void *mspace, void *arg) { assert(m && mspace==(void *)0x1234 && !arg); ++destroyed; }

#define F(type, name) __typeof__(type) name=(__typeof__(type))runtime_font_resolve(#name); assert(name)
int main(int argc, char **argv) {
    assert(argc>1);
    F(int32_t (*)(FontMem *,void *,uint32_t,const MemInterface *,void *,uint64_t,void *),sceFontMemoryInit);
    F(int32_t (*)(FontMem *),sceFontMemoryTerm);
    F(const void *(*)(int),sceFontSelectLibraryFt);
    F(const void *(*)(int),sceFontSelectRendererFt);
    F(int32_t (*)(const FontMem *,const void *,uint64_t,Library **),sceFontCreateLibraryWithEdition);
    F(int32_t (*)(const FontMem *,const void *,uint64_t,Renderer **),sceFontCreateRendererWithEdition);
    F(int32_t (*)(Library *),sceFontSupportSystemFonts);
    F(int32_t (*)(Library *,uint32_t,uint32_t),sceFontSupportExternalFonts);
    F(int32_t (*)(Library *,void *,uint32_t),sceFontAttachDeviceCacheBuffer);
    F(int32_t (*)(Library *,const uint8_t *,uint32_t,const OpenParams *,Font **),sceFontOpenFontMemory);
    F(int32_t (*)(Library *,const char *,uint32_t,const OpenParams *,Font **),sceFontOpenFontFile);
    F(int32_t (*)(Library *,uint32_t,uint32_t,const OpenParams *,Font **),sceFontOpenFontSet);
    F(int32_t (*)(Font *,Font *,Font **),sceFontOpenFontInstance);
    F(int32_t (*)(Font *,Renderer *),sceFontBindRenderer);
    F(int32_t (*)(Font *),sceFontUnbindRenderer);
    F(int32_t (*)(Font *),sceFontCloseFont);
    F(int32_t (*)(Font *,float,float),sceFontSetScalePixel);
    F(int32_t (*)(Font *,float,float,uint32_t),sceFontSetEffectWeight);
    F(int32_t (*)(Font *,float),sceFontSetEffectSlant);
    F(int32_t (*)(Font *,uint32_t,GlyphMetrics *),sceFontGetCharGlyphMetrics);
    F(int32_t (*)(Font *,HorizontalLayout *),sceFontGetHorizontalLayout);
    F(void (*)(Surface *,void *,int,int,int,int),sceFontRenderSurfaceInit);
    F(void (*)(Surface *,int,int,int,int),sceFontRenderSurfaceSetScissor);
    F(int32_t (*)(Font *,uint32_t,Surface *,float,float,GlyphMetrics *,RenderOutput *),sceFontRenderCharGlyphImage);
    F(int32_t (*)(Renderer **),sceFontDestroyRenderer);
    F(int32_t (*)(Library **),sceFontDestroyLibrary);

    const MemInterface iface={.alloc=(uint64_t)test_alloc,.dealloc=(uint64_t)test_free};
    FontMem mem;
    assert(!sceFontMemoryInit(&mem,NULL,0,&iface,(void *)0x1234,(uint64_t)test_destroy,NULL));
    Library *lib; Renderer *renderer;
    assert(!sceFontCreateLibraryWithEdition(&mem,sceFontSelectLibraryFt(0),0x1100800100000000ull,&lib));
    assert(!sceFontCreateRendererWithEdition(&mem,sceFontSelectRendererFt(0),0x1100800100000000ull,&renderer));
    Font *font;
    assert(sceFontOpenFontSet(lib,0x18070043,2,NULL,&font)==E_FUNCTION && !font);
    assert(!sceFontSupportSystemFonts(lib) && sceFontSupportSystemFonts(lib)==E_SPECIFIED);
    assert(!sceFontSupportExternalFonts(lib,8,0x52));
    assert(!sceFontAttachDeviceCacheBuffer(lib,NULL,0x100000) && sceFontAttachDeviceCacheBuffer(lib,NULL,0x100000)==E_ATTACHED);

    FT_Library ft; assert(!FT_Init_FreeType(&ft));
    static const uint32_t codes[]={'A','g','j','Q','W','.','_','@',' ',0xC9,0x3042,0x6F22,0x3000};
    static const float sizes[]={11,16,24,33.5f,48,96};
    for (int a=1;a<argc;++a) {
        size_t size=0; uint8_t *data=read_file(argv[a],&size); assert(data);
        assert(!sceFontOpenFontMemory(lib,data,(uint32_t)size,NULL,&font));
        FT_Face face; assert(!FT_New_Memory_Face(ft,data,(long)size,0,&face));
        Glyph probe;
        assert(sceFontGetCharGlyphMetrics(font,0xE123,&probe.metrics)==E_GLYPH || find_glyph(font,0xE123,&probe.face));
        unsigned glyphs=0, exact=0; double sum_ours=0, sum_ft=0, sum_diff=0; float worst_metric=0;
        assert(!sceFontBindRenderer(font,renderer) && sceFontBindRenderer(font,renderer)==E_BOUND);
        for (unsigned s=0;s<sizeof(sizes)/sizeof(*sizes);++s) {
            const float px=sizes[s];
            assert(!sceFontSetScalePixel(font,px,px));
            assert(!FT_Set_Char_Size(face,(FT_F26Dot6)(px*64),(FT_F26Dot6)(px*64),72,72));
            HorizontalLayout layout; assert(!sceFontGetHorizontalLayout(font,&layout));
            const float ft_base=FT_MulFix(face->bbox.yMax,face->size->metrics.y_scale)/64.0f;
            assert(fabsf(layout.baseline-ft_base)<=1.0f/64 && layout.line_advance>0);
            for (unsigned c=0;c<sizeof(codes)/sizeof(*codes);++c) {
                GlyphMetrics m; const int32_t rc=sceFontGetCharGlyphMetrics(font,codes[c],&m);
                const unsigned index=FT_Get_Char_Index(face,codes[c]);
                if (!index) { assert(rc==E_GLYPH); continue; }
                assert(!rc && !FT_Load_Glyph(face,index,FT_LOAD_NO_HINTING|FT_LOAD_NO_BITMAP));
                const FT_Glyph_Metrics *g=&face->glyph->metrics;
                const float diffs[5]={m.width-g->width/64.0f,m.height-g->height/64.0f,
                    m.horizontal.bearing_x-g->horiBearingX/64.0f,m.horizontal.bearing_y-g->horiBearingY/64.0f,
                    m.horizontal.advance-g->horiAdvance/64.0f};
                int same=1;
                for (int i=0;i<5;++i) { const float d=fabsf(diffs[i]); if (d>worst_metric) worst_metric=d; if (d>0) same=0; }
                ++glyphs; exact+=same;
                /* the game's own call: the glyph at the corner of its cell */
                static uint8_t pixels[256*256], guard[256*256];
                memset(pixels,0,sizeof(pixels));
                Surface surface; sceFontRenderSurfaceInit(&surface,pixels,256,1,256,256);
                sceFontRenderSurfaceSetScissor(&surface,0,0,256,256);
                GlyphMetrics rm; RenderOutput out;
                assert(!sceFontRenderCharGlyphImage(font,codes[c],&surface,-m.horizontal.bearing_x,
                                                    m.horizontal.bearing_y-layout.baseline,&rm,&out));
                assert(rm.width==m.width && rm.horizontal.advance==m.horizontal.advance);
                /* FreeType's picture of the same outline, its box's top left corner at the buffer's */
                memset(guard,0,sizeof(guard));
                FT_Outline_Translate(&face->glyph->outline,-g->horiBearingX,256*64-g->horiBearingY);
                FT_Bitmap bitmap={.rows=256,.width=256,.pitch=256,.buffer=guard,.num_grays=256,.pixel_mode=FT_PIXEL_MODE_GRAY};
                assert(!FT_Outline_Get_Bitmap(ft,&face->glyph->outline,&bitmap));
                for (int i=0;i<256*256;++i) { sum_ours+=pixels[i]; sum_ft+=guard[i]; sum_diff+=abs(pixels[i]-guard[i]); }
                if (codes[c]=='A' && s==4) assert(pixels[0]+pixels[1]+pixels[2]<3*255 && rm.width>10);
            }
        }
        printf("%s: %u glyphs, %u with FreeType's metrics exactly, worst difference %g px; coverage: ours/FreeType %.4f, "
               "sum of pixel differences %.2f%%\n",argv[a],glyphs,exact,worst_metric,sum_ours/sum_ft,100*sum_diff/sum_ft);
        assert(worst_metric<=2.0f/64 && sum_diff<0.06*sum_ft);

        /* 4 bytes a pixel, a small scissor, weight and slant */
        static uint8_t rgba[64*64*4];
        Surface surface; sceFontRenderSurfaceInit(&surface,rgba,64*4,4,64,64);
        sceFontRenderSurfaceSetScissor(&surface,2,3,10,11);
        GlyphMetrics m, heavy; RenderOutput out;
        HorizontalLayout l48; assert(!sceFontSetScalePixel(font,48,48) && !sceFontGetHorizontalLayout(font,&l48));
        assert(!sceFontGetCharGlyphMetrics(font,'W',&m));
        assert(!sceFontRenderCharGlyphImage(font,'W',&surface,-m.horizontal.bearing_x,m.horizontal.bearing_y-l48.baseline,&m,&out));
        unsigned inside=0;
        for (int y=0;y<64;++y) for (int x=0;x<64;++x) if (x<2 || x>=12 || y<3 || y>=14) assert(!rgba[(y*64+x)*4+3]); else inside+=rgba[(y*64+x)*4+3]!=0;
        assert(inside);
        assert(out.update.x>=2 && out.update.x+out.update.w<=12 && out.update.y>=3 && out.update.y+out.update.h<=14);
        assert(!sceFontSetEffectWeight(font,1.04f,1.04f,0) && sceFontSetEffectWeight(font,1,1,1)==E_PARAMETER);
        assert(!sceFontGetCharGlyphMetrics(font,'W',&heavy) && heavy.width>m.width+1 && heavy.height>m.height+1);
        assert(!sceFontSetEffectSlant(font,0.3f) && !sceFontRenderCharGlyphImage(font,'l',&surface,4,0,&heavy,&out));
        assert(!sceFontSetEffectSlant(font,0) && !sceFontSetEffectWeight(font,1,1,0));
        assert(sceFontRenderCharGlyphImage(font,0,&surface,0,0,&m,&out)==E_CODE);

        Font *instance; assert(!sceFontOpenFontInstance(font,NULL,&instance));
        assert(sceFontRenderCharGlyphImage(instance,'W',&surface,0,0,&m,&out)==E_NOT_BOUND);
        assert(!sceFontUnbindRenderer(font) && sceFontUnbindRenderer(font)==E_NOT_BOUND);
        assert(!sceFontCloseFont(font) && !sceFontGetCharGlyphMetrics(instance,'W',&m) && !sceFontCloseFont(instance));
        assert(!sceFontOpenFontFile(lib,argv[a],1,NULL,&font) && !sceFontCloseFont(font));
        assert(sceFontOpenFontFile(lib,"/no/such/file",1,NULL,&font)==E_FS_OPEN);
        FT_Done_Face(face); free(data);
    }
    /* system font sets out of the stand-ins */
    assert(sceFontOpenFontSet(lib,0x12345678,2,NULL,&font)==E_FONTSET);
    assert(!sceFontOpenFontSet(lib,0x18070447,2,NULL,&font) && !sceFontBindRenderer(font,renderer));
    assert(!sceFontSetScalePixel(font,32,32));
    HorizontalLayout layout; assert(!sceFontGetHorizontalLayout(font,&layout) && layout.baseline>20 && layout.baseline<40);
    static const uint32_t mixed[]={'A',0x3042,0x6F22,0xD55C};
    for (int i=0;i<4;++i) {
        GlyphMetrics m;
        const int32_t rc=sceFontGetCharGlyphMetrics(font,mixed[i],&m);
        printf("font set: U+%04X %s (face count %d)\n",(unsigned)mixed[i],rc ? "no glyph" : "found",font->count);
    }
    assert(!sceFontCloseFont(font) && !sceFontDestroyRenderer(&renderer) && !renderer);
    assert(!sceFontDestroyLibrary(&lib) && !lib && sceFontDestroyLibrary(&lib)==E_LIBRARY);
    assert(!sceFontMemoryTerm(&mem) && destroyed==1 && !live);
    FT_Done_FreeType(ft);
    puts("font test: ok");
    return 0;
}
