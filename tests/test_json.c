/* libSceJson2 through its exports, in the order the web module calls them. Build and run:
 *   cc -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -Isrc tests/test_json.c -lm -o out/json-test && out/json-test */
#include <stdio.h>
#include <stdlib.h>
#include "../src/runtime_json.c"
#include "test_mt_lookup.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"FAILED line %d: %s\n",__LINE__,#x); exit(1); } } while (0)
#define F(type,symbol) ((type)lookup(runtime_json_resolve,symbol))
/* A guest object: only its room is known to the caller; filled with rubbish before the constructor. */
typedef struct { _Alignas(8) unsigned char b[32]; unsigned char guard[8]; } GValue;
typedef struct { uint64_t p, guard; } G8;

int main(void) {
    void (*vc)(void *)=F(void (*)(void *),"_ZN3sce4Json5ValueC1Ev");
    void (*vd)(void *)=F(void (*)(void *),"_ZN3sce4Json5ValueD1Ev");
    void (*vcb)(void *,unsigned)=F(void (*)(void *,unsigned),"_ZN3sce4Json5ValueC1Eb");
    void (*vci)(void *,int64_t)=F(void (*)(void *,int64_t),"_ZN3sce4Json5ValueC1El");
    void (*vcd)(void *,double)=F(void (*)(void *,double),"_ZN3sce4Json5ValueC1Ed");
    void (*vcs)(void *,const char *)=F(void (*)(void *,const char *),"_ZN3sce4Json5ValueC1EPKc");
    void (*vco)(void *,const void *)=F(void (*)(void *,const void *),"_ZN3sce4Json5ValueC1ERKNS0_6ObjectE");
    void *(*vas)(void *,const void *)=F(void *(*)(void *,const void *),"_ZN3sce4Json5ValueaSERKS1_");
    void (*set)(void *,int)=F(void (*)(void *,int),"_ZN3sce4Json5Value3setENS0_9ValueTypeE");
    int (*type)(const void *)=F(int (*)(const void *),"_ZNK3sce4Json5Value7getTypeEv");
    const uint8_t *(*gb)(const void *)=F(const uint8_t *(*)(const void *),"_ZNK3sce4Json5Value10getBooleanEv");
    const int64_t *(*gi)(const void *)=F(const int64_t *(*)(const void *),"_ZNK3sce4Json5Value10getIntegerEv");
    const double *(*gr)(const void *)=F(const double *(*)(const void *),"_ZNK3sce4Json5Value7getRealEv");
    const void *(*gs)(const void *)=F(const void *(*)(const void *),"_ZNK3sce4Json5Value9getStringEv");
    const void *(*ga)(const void *)=F(const void *(*)(const void *),"_ZNK3sce4Json5Value8getArrayEv");
    const void *(*go)(const void *)=F(const void *(*)(const void *),"_ZNK3sce4Json5Value9getObjectEv");
    void *(*ra)(void *)=F(void *(*)(void *),"_ZN3sce4Json5Value11referObjectEv");
    void *(*rarr)(void *)=F(void *(*)(void *),"_ZN3sce4Json5Value10referArrayEv");
    const void *(*at)(const void *,const char *)=F(const void *(*)(const void *,const char *),"_ZNK3sce4Json5ValueixEPKc");
    const void *(*ati)(const void *,size_t)=F(const void *(*)(const void *,size_t),"_ZNK3sce4Json5ValueixEm");
    int (*ser)(void *,void *)=F(int (*)(void *,void *),"_ZN3sce4Json5Value9serializeERNS0_6StringE");
    int (*parse)(void *,const char *,size_t)=F(int (*)(void *,const char *,size_t),"_ZN3sce4Json6Parser5parseERNS0_5ValueEPKcm");
    void (*sc0)(void *)=F(void (*)(void *),"_ZN3sce4Json6StringC1Ev");
    void (*sc)(void *,const char *)=F(void (*)(void *,const char *),"_ZN3sce4Json6StringC1EPKc");
    void (*sd)(void *)=F(void (*)(void *),"_ZN3sce4Json6StringD1Ev");
    void *(*sas)(void *,const void *)=F(void *(*)(void *,const void *),"_ZN3sce4Json6StringaSERKS1_");
    const char *(*cstr)(const void *)=F(const char *(*)(const void *),"_ZNK3sce4Json6String5c_strEv");
    size_t (*slen)(const void *)=F(size_t (*)(const void *),"_ZNK3sce4Json6String6lengthEv");
    size_t (*asize)(const void *)=F(size_t (*)(const void *),"_ZNK3sce4Json5Array4sizeEv");
    const void *(*back)(const void *)=F(const void *(*)(const void *),"_ZNK3sce4Json5Array4backEv");
    void (*push_back)(void *,const void *)=F(void (*)(void *,const void *),"_ZN3sce4Json5Array9push_backERKNS0_5ValueE");
    void (*oc)(void *)=F(void (*)(void *),"_ZN3sce4Json6ObjectC1Ev");
    void (*occ)(void *,const void *)=F(void (*)(void *,const void *),"_ZN3sce4Json6ObjectC1ERKS1_");
    void (*od)(void *)=F(void (*)(void *),"_ZN3sce4Json6ObjectD1Ev");
    void *(*oas)(void *,const void *)=F(void *(*)(void *,const void *),"_ZN3sce4Json6ObjectaSERKS1_");
    void (*oclear)(void *)=F(void (*)(void *),"_ZN3sce4Json6Object5clearEv");
    void *(*oat)(void *,const void *)=F(void *(*)(void *,const void *),"_ZN3sce4Json6ObjectixERKNS0_6StringE");

    /* The program's seven. */
    GValue parameter; memset(&parameter,0x5a,sizeof(parameter));
    F(void (*)(void *),"_ZN3sce4Json14InitParameter2C2Ev")(parameter.b);
    F(void (*)(void *,void *,void *),"_ZN3sce4Json18InitParameterRtti216setAllocatorRttiEPNS0_14AllocParamRttiEPv")(parameter.b,NULL,NULL);
    F(void (*)(void *,size_t),"_ZN3sce4Json14InitParameter217setFileBufferSizeEm")(parameter.b,4096);
    F(void (*)(void *,int),"_ZN3sce4Json14InitParameter225setSpecialFloatFormatTypeENS0_22SpecialFloatFormatTypeE")(parameter.b,1);
    CHECK(parameter.guard[0]==0x5a);
    uint8_t initializer[2]={0x5a,0x5a};
    F(void (*)(void *),"_ZN3sce4Json11InitializerC1Ev")(initializer);
    CHECK(!F(int (*)(void *,const void *),"_ZN3sce4Json11Initializer10initializeEPKNS0_14InitParameter2E")(initializer,parameter.b));
    F(void (*)(void *),"_ZN3sce4Json11InitializerD1Ev")(initializer);
    CHECK(initializer[1]==0x5a);

#define RUBBISH(x) memset(&(x),0x5a,sizeof(x))
    /* Build {"b":..,"a":..} as the module does: set(7), referObject, object[String(name)] = Value(x). */
    GValue root; RUBBISH(root); vc(root.b);
    CHECK(!type(root.b) && !ra(root.b) && !rarr(root.b));
    set(root.b,7);
    void *object=ra(root.b);
    CHECK(object);
    const char *keys[]={"z","flag","num","real","text","list"};
    for (int i=0;i<5;++i) {
        G8 key; RUBBISH(key); sc(&key,keys[i]);
        GValue v; RUBBISH(v);
        if (i==0) vc(v.b); else if (i==1) vcb(v.b,1); else if (i==2) vci(v.b,-42); else if (i==3) vcd(v.b,1.5);
        else vcs(v.b,"a \"q\"\n\x01");
        vas(oat(object,&key),v.b);
        CHECK(key.guard==0x5a5a5a5a5a5a5a5aull && v.guard[0]==0x5a);
        vd(v.b); sd(&key);
    }
    G8 key; RUBBISH(key); sc(&key,"list");
    set(oat(object,&key),6);
    void *list=rarr(oat(object,&key));
    CHECK(list && !asize(list) && !type(back(list)));
    const void *first=NULL;
    for (int i=0;i<100;++i) {
        GValue v; RUBBISH(v); vci(v.b,i); push_back(list,v.b); vd(v.b);
        if (!i) first=back(list);
        CHECK(*gi(back(list))==i && asize(list)==(size_t)i+1);
    }
    CHECK(*gi(first)==0); /* did not move */
    sd(&key);

    G8 text; RUBBISH(text); sc0(&text);
    CHECK(!slen(&text) && !*cstr(&text));
    CHECK(!ser(root.b,&text));
    CHECK(strstr(cstr(&text),"{\"flag\":true,\"list\":[0,1,2,") && strstr(cstr(&text),"\"num\":-42,\"real\":1.5,\"text\":\"a \\\"q\\\"\\n\\u0001\",\"z\":null}"));
    CHECK(slen(&text)==strlen(cstr(&text)));

    GValue back_again; RUBBISH(back_again); vc(back_again.b);
    CHECK(!parse(back_again.b,cstr(&text),slen(&text)));
    CHECK(type(back_again.b)==7 && *gb(at(back_again.b,"flag"))==1 && *gi(at(back_again.b,"num"))==-42 && *gr(at(back_again.b,"real"))==1.5);
    CHECK(!strcmp(cstr(gs(at(back_again.b,"text"))),"a \"q\"\n\x01"));
    CHECK(asize(ga(at(back_again.b,"list")))==100 && *gi(ati(at(back_again.b,"list"),99))==99);
    CHECK(!type(at(back_again.b,"none")) && !type(ati(at(back_again.b,"list"),100)) && !type(at(ati(back_again.b,0),"x")));
    CHECK(*gi(at(back_again.b,"text"))==0 && !*cstr(gs(at(back_again.b,"num"))) && !asize(ga(back_again.b+0)));

    /* copies, and assigning a part of a value to the value */
    G8 o1; RUBBISH(o1); occ(&o1,go(back_again.b));
    G8 o2; RUBBISH(o2); oc(&o2); oas(&o2,&o1); oas(&o2,&o2);
    GValue copy; RUBBISH(copy); vco(copy.b,&o2);
    oclear(&o1); od(&o1); od(&o2);
    CHECK(type(copy.b)==7 && *gi(at(copy.b,"num"))==-42);
    vas(copy.b,at(copy.b,"list"));
    CHECK(type(copy.b)==6 && asize(ga(copy.b))==100);
    vas(copy.b,copy.b);
    CHECK(asize(ga(copy.b))==100);
    G8 s2; RUBBISH(s2); sc0(&s2); sas(&s2,&text); sas(&s2,&s2);
    CHECK(!strcmp(cstr(&s2),cstr(&text)));

    const char *good[]={"1","-0","18446744073709551615","1e400","\"\\u00e9\\ud83d\\ude00\"","[]","{}"," [ 1 , {\"a\":null} ] ","{\"a\":1,\"a\":2}"};
    for (size_t i=0;i<sizeof(good)/sizeof(*good);++i) CHECK(!parse(copy.b,good[i],strlen(good[i])+1));
    CHECK(*gi(at(copy.b,"a"))==2);
    CHECK(!parse(copy.b,good[2],strlen(good[2])) && type(copy.b)==3 && (uint64_t)*gi(copy.b)==UINT64_MAX);
    const char *bad[]={"","{","[1,","{\"a\"}","{\"a\":}","{a:1}","01","1.","-","tru","\"x","\"\\x\"","\"\\ud800\"","1 2","[1]]","{\"a\":[{\"b\":"};
    for (size_t i=0;i<sizeof(bad)/sizeof(*bad);++i) CHECK(parse(copy.b,bad[i],strlen(bad[i]))<0 && !type(copy.b));
    CHECK(parse(copy.b,NULL,0)<0);
    char *deep=malloc(200000); memset(deep,'[',200000);
    CHECK(parse(copy.b,deep,200000)<0);
    free(deep);
    /* every cut and some spoiled bytes of a real document: no memory error, no leak */
    const size_t n=slen(&text);
    for (size_t i=0;i<=n;++i) {
        char *cut=malloc(i ? i : 1); memcpy(cut,cstr(&text),i);
        parse(copy.b,cut,i);
        if (i<n) { cut=realloc(cut,n); memcpy(cut,cstr(&text),n); cut[i]='"'; parse(copy.b,cut,n); }
        free(cut);
    }
    vd(copy.b); vd(back_again.b); vd(root.b); vd(root.b); sd(&text); sd(&s2);
    puts("json test passed");
    return 0;
}
