/* libSceJson2, the 44 C++ functions the program and libSceNpCppWebApi.prx import. shadPS4 has no such
 * library; this is written from how those two files use it (x86-64 Itanium C++ ABI: `this` in rdi,
 * references are pointers, none of these returns an object by value).
 *
 * Guest layouts. The callers never look inside the objects, only their room matters (web module stack
 * frames and member offsets):
 *   String  8 bytes: a pointer to {length, characters}; NULL is the empty string.
 *   Object  8 bytes: a pointer to the members; NULL is empty.
 *   Array   as Object (never built by the callers).
 *   Value   at most 32 bytes: the type, then 8 bytes that hold the number, or are a String, Object or
 *           Array themselves, so the references the getters return point into the Value.
 *   Initializer 1 byte (the program allocates it with new, size 1); InitParameter2 at most 40 bytes.
 * Values, members and elements are never moved once made: returned references stay valid.
 * ValueType: 0 null, 1 boolean, 2 integer, 3 unsigned, 4 real, 5 string, 6 array, 7 object.
 * Guesses: a getter for another type than the value's gives zero or empty (integer and unsigned share
 * their bits); members are kept and written in the order of their names; parse errors' numbers. */
#include "runtime.h"
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { T_NULL, T_BOOLEAN, T_INTEGER, T_UINTEGER, T_REAL, T_STRING, T_ARRAY, T_OBJECT };
#define ERR_PARSE ((int32_t)0x80920101)
#define DEPTH 128

typedef struct { size_t length, capacity; char data[]; } Chars;
typedef struct { Chars *p; } String;
typedef struct Items Items;
typedef struct Members Members;
typedef struct { Items *p; } Array;
typedef struct { Members *p; } Object;
typedef struct {
    int32_t type, pad;
    union { uint8_t boolean; int64_t integer; uint64_t bits; double real; String string; Array array; Object object; } u;
    uint64_t reserved[2];
} Value;
_Static_assert(sizeof(Value)==32 && sizeof(String)==8 && sizeof(Object)==8 && sizeof(Array)==8,"guest layouts");
struct Items { size_t count, capacity; Value **item; };
typedef struct { String key; Value value; } Member;
struct Members { size_t count, capacity; Member **member; };

static const Value null_value;
static const String empty_string;
static const Array empty_array;
static const Object empty_object;
static const uint8_t false_value;
static const int64_t zero_integer;
static const double zero_real;

static void *check(void *p) {
    if (!p) { fputs("STOP: Json: out of memory\n",stderr); exit(21); }
    return p;
}

/* ---- strings ---- */
static void string_append(String *s,const char *data,size_t length) {
    if (!length) return;
    const size_t used=s->p ? s->p->length : 0, need=used+length;
    if (!s->p || need>s->p->capacity) {
        size_t capacity=s->p ? s->p->capacity*2 : 0;
        if (capacity<need) capacity=need;
        s->p=check(realloc(s->p,sizeof(Chars)+capacity+1));
        s->p->capacity=capacity;
    }
    memcpy(s->p->data+used,data,length);
    s->p->length=need; s->p->data[need]=0;
}
static void string_free(String *s) { free(s->p); s->p=NULL; }
static String string_make(const char *data,size_t length) { String s={NULL}; string_append(&s,data,length); return s; }
static String string_copy(const String *s) { return s->p ? string_make(s->p->data,s->p->length) : empty_string; }
static const char *chars(const String *s) { return s->p ? s->p->data : ""; }
static size_t length_of(const String *s) { return s->p ? s->p->length : 0; }
static int compare(const String *a,const String *b) {
    const size_t x=length_of(a), y=length_of(b);
    const int r=memcmp(chars(a),chars(b),x<y ? x : y);
    return r ? r : x<y ? -1 : x>y;
}

/* ---- values ---- */
static void value_clear(Value *v);
static Value value_copy(const Value *v);
static void object_free(Object *o) {
    if (!o->p) return;
    for (size_t i=0;i<o->p->count;++i) {
        string_free(&o->p->member[i]->key);
        value_clear(&o->p->member[i]->value);
        free(o->p->member[i]);
    }
    free(o->p->member); free(o->p); o->p=NULL;
}
static void array_free(Array *a) {
    if (!a->p) return;
    for (size_t i=0;i<a->p->count;++i) { value_clear(a->p->item[i]); free(a->p->item[i]); }
    free(a->p->item); free(a->p); a->p=NULL;
}
static void value_clear(Value *v) {
    if (v->type==T_STRING) string_free(&v->u.string);
    else if (v->type==T_ARRAY) array_free(&v->u.array);
    else if (v->type==T_OBJECT) object_free(&v->u.object);
    v->type=T_NULL; v->u.bits=0;
}
/* Takes over `value`'s content. */
static void array_push(Array *a,Value value) {
    if (!a->p) a->p=check(calloc(1,sizeof(Items)));
    Items *s=a->p;
    if (s->count==s->capacity) {
        s->capacity=s->capacity ? s->capacity*2 : 4;
        s->item=check(realloc(s->item,s->capacity*sizeof(*s->item)));
    }
    Value *v=check(malloc(sizeof(*v)));
    *v=value;
    s->item[s->count++]=v;
}
/* The member's index, or where it belongs; *found says which. */
static size_t find(const Object *o,const String *key,int *found) {
    size_t low=0, high=o->p ? o->p->count : 0;
    *found=0;
    while (low<high) {
        const size_t middle=low+(high-low)/2;
        const int r=compare(&o->p->member[middle]->key,key);
        if (!r) { *found=1; return middle; }
        if (r<0) low=middle+1; else high=middle;
    }
    return low;
}
/* The member's value, made (null) when there is none. */
static Value *member(Object *o,const String *key) {
    int found;
    const size_t at=find(o,key,&found);
    if (found) return &o->p->member[at]->value;
    if (!o->p) o->p=check(calloc(1,sizeof(Members)));
    Members *s=o->p;
    if (s->count==s->capacity) {
        s->capacity=s->capacity ? s->capacity*2 : 4;
        s->member=check(realloc(s->member,s->capacity*sizeof(*s->member)));
    }
    Member *m=check(calloc(1,sizeof(*m)));
    m->key=string_copy(key);
    memmove(s->member+at+1,s->member+at,(s->count-at)*sizeof(*s->member));
    s->member[at]=m; ++s->count;
    return &m->value;
}
static Object object_copy(const Object *o) {
    Object copy={NULL};
    for (size_t i=0;o->p && i<o->p->count;++i)
        *member(&copy,&o->p->member[i]->key)=value_copy(&o->p->member[i]->value);
    return copy;
}
static Value value_copy(const Value *v) {
    Value copy={.type=v->type};
    if (v->type==T_STRING) copy.u.string=string_copy(&v->u.string);
    else if (v->type==T_OBJECT) copy.u.object=object_copy(&v->u.object);
    else if (v->type==T_ARRAY) {
        for (size_t i=0;v->u.array.p && i<v->u.array.p->count;++i)
            array_push(&copy.u.array,value_copy(v->u.array.p->item[i]));
    } else copy.u.bits=v->u.bits;
    return copy;
}

/* ---- serialize ---- */
static void write_string(String *out,const String *s) {
    const char *p=chars(s);
    const size_t n=length_of(s);
    size_t from=0;
    string_append(out,"\"",1);
    for (size_t i=0;i<n;++i) {
        const unsigned char c=(unsigned char)p[i];
        if (c>=0x20 && c!='"' && c!='\\') continue;
        string_append(out,p+from,i-from); from=i+1;
        char escape[8];
        const char *known=c=='"' ? "\\\"" : c=='\\' ? "\\\\" : c=='\n' ? "\\n" : c=='\r' ? "\\r" :
                          c=='\t' ? "\\t" : c=='\b' ? "\\b" : c=='\f' ? "\\f" : NULL;
        if (known) string_append(out,known,2);
        else string_append(out,escape,(size_t)snprintf(escape,sizeof(escape),"\\u%04x",c));
    }
    string_append(out,p+from,n-from);
    string_append(out,"\"",1);
}
static void write_value(String *out,const Value *v,int depth) {
    char number[40];
    if (depth>DEPTH) { string_append(out,"null",4); return; }
    switch (v->type) {
    case T_BOOLEAN: string_append(out,v->u.boolean ? "true" : "false",v->u.boolean ? 4 : 5); break;
    case T_INTEGER: string_append(out,number,(size_t)snprintf(number,sizeof(number),"%lld",(long long)v->u.integer)); break;
    case T_UINTEGER: string_append(out,number,(size_t)snprintf(number,sizeof(number),"%llu",(unsigned long long)v->u.bits)); break;
    case T_REAL:
        if (!isfinite(v->u.real)) string_append(out,"null",4); /* guess: the special format setting is not used */
        else string_append(out,number,(size_t)snprintf(number,sizeof(number),"%.17g",v->u.real));
        break;
    case T_STRING: write_string(out,&v->u.string); break;
    case T_ARRAY:
        string_append(out,"[",1);
        for (size_t i=0;v->u.array.p && i<v->u.array.p->count;++i) {
            if (i) string_append(out,",",1);
            write_value(out,v->u.array.p->item[i],depth+1);
        }
        string_append(out,"]",1);
        break;
    case T_OBJECT:
        string_append(out,"{",1);
        for (size_t i=0;v->u.object.p && i<v->u.object.p->count;++i) {
            if (i) string_append(out,",",1);
            write_string(out,&v->u.object.p->member[i]->key);
            string_append(out,":",1);
            write_value(out,&v->u.object.p->member[i]->value,depth+1);
        }
        string_append(out,"}",1);
        break;
    default: string_append(out,"null",4);
    }
}

/* ---- parse ---- */
typedef struct { const char *p, *end; } Text;
static void space(Text *t) { while (t->p<t->end && (*t->p==' ' || *t->p=='\t' || *t->p=='\n' || *t->p=='\r')) ++t->p; }
static int take(Text *t,char c) { space(t); if (t->p<t->end && *t->p==c) { ++t->p; return 1; } return 0; }
static int hex4(Text *t,unsigned *out) {
    if (t->end-t->p<4) return 0;
    unsigned v=0;
    for (int i=0;i<4;++i) {
        const char c=*t->p++;
        const int d=c>='0' && c<='9' ? c-'0' : c>='a' && c<='f' ? c-'a'+10 : c>='A' && c<='F' ? c-'A'+10 : -1;
        if (d<0) return 0;
        v=v*16+(unsigned)d;
    }
    *out=v;
    return 1;
}
static void append_utf8(String *s,unsigned c) {
    char b[4];
    int n;
    if (c<0x80) { b[0]=(char)c; n=1; }
    else if (c<0x800) { b[0]=(char)(0xc0|c>>6); b[1]=(char)(0x80|(c&63)); n=2; }
    else if (c<0x10000) { b[0]=(char)(0xe0|c>>12); b[1]=(char)(0x80|((c>>6)&63)); b[2]=(char)(0x80|(c&63)); n=3; }
    else { b[0]=(char)(0xf0|c>>18); b[1]=(char)(0x80|((c>>12)&63)); b[2]=(char)(0x80|((c>>6)&63)); b[3]=(char)(0x80|(c&63)); n=4; }
    string_append(s,b,(size_t)n);
}
static int parse_string(Text *t,String *s) {
    if (!take(t,'"')) return 0;
    while (t->p<t->end) {
        const char *from=t->p;
        while (t->p<t->end && *t->p!='"' && *t->p!='\\' && (unsigned char)*t->p>=0x20) ++t->p;
        string_append(s,from,(size_t)(t->p-from));
        if (t->p==t->end || (unsigned char)*t->p<0x20) return 0;
        if (*t->p++=='"') return 1;
        if (t->p==t->end) return 0;
        const char c=*t->p++;
        unsigned u, low;
        switch (c) {
        case '"': case '\\': case '/': string_append(s,&c,1); break;
        case 'b': string_append(s,"\b",1); break;
        case 'f': string_append(s,"\f",1); break;
        case 'n': string_append(s,"\n",1); break;
        case 'r': string_append(s,"\r",1); break;
        case 't': string_append(s,"\t",1); break;
        case 'u':
            if (!hex4(t,&u)) return 0;
            if (u>=0xd800 && u<0xdc00) {
                if (t->end-t->p<6 || t->p[0]!='\\' || t->p[1]!='u') return 0;
                t->p+=2;
                if (!hex4(t,&low) || low<0xdc00 || low>0xdfff) return 0;
                u=0x10000+((u-0xd800)<<10)+(low-0xdc00);
            } else if (u>=0xdc00 && u<0xe000) return 0;
            append_utf8(s,u);
            break;
        default: return 0;
        }
    }
    return 0;
}
static int digits(Text *t) {
    const char *from=t->p;
    while (t->p<t->end && *t->p>='0' && *t->p<='9') ++t->p;
    return (int)(t->p-from);
}
static int parse_number(Text *t,Value *v) {
    const char *from=t->p;
    int real=0;
    if (t->p<t->end && *t->p=='-') ++t->p;
    const char *first=t->p;
    const int whole=digits(t);
    if (!whole || (whole>1 && *first=='0')) return 0;
    if (t->p<t->end && *t->p=='.') { ++t->p; real=1; if (!digits(t)) return 0; }
    if (t->p<t->end && (*t->p=='e' || *t->p=='E')) {
        ++t->p; real=1;
        if (t->p<t->end && (*t->p=='+' || *t->p=='-')) ++t->p;
        if (!digits(t)) return 0;
    }
    char small[64];
    const size_t n=(size_t)(t->p-from);
    char *copy=n<sizeof(small) ? small : check(malloc(n+1));
    memcpy(copy,from,n); copy[n]=0;
    if (!real) {
        errno=0;
        const long long i=strtoll(copy,NULL,10);
        if (!errno) { v->type=T_INTEGER; v->u.integer=i; }
        else if (*from!='-') {
            errno=0;
            const unsigned long long u=strtoull(copy,NULL,10);
            if (!errno) { v->type=T_UINTEGER; v->u.bits=u; } else real=1;
        } else real=1;
    }
    if (real) { v->type=T_REAL; v->u.real=strtod(copy,NULL); }
    if (copy!=small) free(copy);
    return 1;
}
static int word(Text *t,const char *w) {
    const size_t n=strlen(w);
    if ((size_t)(t->end-t->p)<n || memcmp(t->p,w,n)) return 0;
    t->p+=n;
    return 1;
}
/* `v` is null on entry; on failure it may hold a part, for the caller to clear. */
static int parse_value(Text *t,Value *v,int depth) {
    space(t);
    if (t->p==t->end || depth>DEPTH) return 0;
    if (*t->p=='"') { v->type=T_STRING; return parse_string(t,&v->u.string); }
    if (take(t,'[')) {
        v->type=T_ARRAY;
        if (take(t,']')) return 1;
        do {
            Value item={0};
            const int ok=parse_value(t,&item,depth+1);
            array_push(&v->u.array,item);
            if (!ok) return 0;
        } while (take(t,','));
        return take(t,']');
    }
    if (take(t,'{')) {
        v->type=T_OBJECT;
        if (take(t,'}')) return 1;
        do {
            String key={NULL};
            if (!parse_string(t,&key) || !take(t,':')) { string_free(&key); return 0; }
            Value *m=member(&v->u.object,&key);
            string_free(&key);
            value_clear(m); /* a name twice: the last one counts */
            if (!parse_value(t,m,depth+1)) return 0;
        } while (take(t,','));
        return take(t,'}');
    }
    if (word(t,"null")) return 1;
    if (word(t,"true")) { v->type=T_BOOLEAN; v->u.boolean=1; return 1; }
    if (word(t,"false")) { v->type=T_BOOLEAN; return 1; }
    return parse_number(t,v);
}

/* ---- the program's part: initialisation. The library's memory comes from the host here, so the
 * allocator and settings given are not kept. ---- */
static ABI void parameter_ctor(void *p) { memset(p,0,32); }
static ABI void parameter_set_allocator(void *p,void *allocator,void *user) { (void)p; (void)allocator; (void)user; }
static ABI void parameter_set_buffer(void *p,size_t size) { (void)p; (void)size; }
static ABI void parameter_set_special(void *p,int type) { (void)p; (void)type; }
static ABI void initializer_ctor(uint8_t *self) { *self=0; }
static ABI void initializer_dtor(uint8_t *self) { (void)self; }
static ABI int32_t initializer_initialize(uint8_t *self,const void *parameter) {
    (void)self; (void)parameter;
    puts("Runtime: Json initialized");
    return 0;
}

/* ---- String ---- */
static ABI void s_ctor(String *s) { s->p=NULL; }
static ABI void s_ctor_chars(String *s,const char *text) { *s=text ? string_make(text,strlen(text)) : empty_string; }
static ABI void s_dtor(String *s) { string_free(s); }
static ABI String *s_assign(String *s,const String *from) {
    String copy=string_copy(from);
    string_free(s); *s=copy;
    return s;
}
static ABI const char *s_c_str(const String *s) { return chars(s); }
static ABI size_t s_length(const String *s) { return length_of(s); }

/* ---- Value. A constructor's `self` is raw memory. ---- */
static ABI void v_ctor(Value *v) { memset(v,0,sizeof(*v)); }
static ABI void v_ctor_boolean(Value *v,unsigned b) { v_ctor(v); v->type=T_BOOLEAN; v->u.boolean=(b&0xff)!=0; }
static ABI void v_ctor_integer(Value *v,int64_t i) { v_ctor(v); v->type=T_INTEGER; v->u.integer=i; }
static ABI void v_ctor_real(Value *v,double d) { v_ctor(v); v->type=T_REAL; v->u.real=d; }
static ABI void v_ctor_chars(Value *v,const char *text) { v_ctor(v); v->type=T_STRING; s_ctor_chars(&v->u.string,text); }
static ABI void v_ctor_object(Value *v,const Object *o) {
    const Object copy=object_copy(o);
    v_ctor(v); v->type=T_OBJECT; v->u.object=copy;
}
static ABI void v_dtor(Value *v) { value_clear(v); }
static ABI Value *v_assign(Value *v,const Value *from) {
    const Value copy=value_copy(from); /* first: `from` may lie inside `v` */
    value_clear(v); *v=copy;
    return v;
}
static ABI void v_set(Value *v,int type) {
    value_clear(v);
    v->type=type>=T_NULL && type<=T_OBJECT ? type : T_NULL;
}
static ABI int v_type(const Value *v) { return v->type; }
static ABI const uint8_t *v_boolean(const Value *v) { return v->type==T_BOOLEAN ? &v->u.boolean : &false_value; }
static ABI const int64_t *v_integer(const Value *v) {
    return v->type==T_INTEGER || v->type==T_UINTEGER ? &v->u.integer : &zero_integer;
}
static ABI const double *v_real(const Value *v) { return v->type==T_REAL ? &v->u.real : &zero_real; }
static ABI const String *v_string(const Value *v) { return v->type==T_STRING ? &v->u.string : &empty_string; }
static ABI const Array *v_array(const Value *v) { return v->type==T_ARRAY ? &v->u.array : &empty_array; }
static ABI const Object *v_object(const Value *v) { return v->type==T_OBJECT ? &v->u.object : &empty_object; }
static ABI Array *v_refer_array(Value *v) { return v->type==T_ARRAY ? &v->u.array : NULL; }
static ABI Object *v_refer_object(Value *v) { return v->type==T_OBJECT ? &v->u.object : NULL; }
static ABI const Value *v_at_name(const Value *v,const char *name) {
    if (v->type!=T_OBJECT || !name) return &null_value;
    String key=string_make(name,strlen(name));
    int found;
    const size_t at=find(&v->u.object,&key,&found);
    string_free(&key);
    return found ? &v->u.object.p->member[at]->value : &null_value;
}
static ABI const Value *v_at_index(const Value *v,size_t index) {
    if (v->type!=T_ARRAY || !v->u.array.p || index>=v->u.array.p->count) return &null_value;
    return v->u.array.p->item[index];
}
static ABI int32_t v_serialize(Value *v,String *out) {
    String text={NULL};
    write_value(&text,v,0);
    string_free(out); *out=text;
    return 0;
}
static ABI int32_t parser_parse(Value *out,const char *data,size_t size) {
    Value parsed={0};
    int ok=0;
    if (data) {
        while (size && !data[size-1]) --size; /* the size may count the terminator */
        Text t={data,data+size};
        ok=parse_value(&t,&parsed,0);
        space(&t);
        ok=ok && t.p==t.end;
    }
    if (!ok) value_clear(&parsed);
    value_clear(out); *out=parsed;
    return ok ? 0 : ERR_PARSE;
}

/* ---- Array ---- */
static ABI size_t a_size(const Array *a) { return a->p ? a->p->count : 0; }
static ABI const Value *a_back(const Array *a) { return a->p && a->p->count ? a->p->item[a->p->count-1] : &null_value; }
static ABI void a_push_back(Array *a,const Value *v) { array_push(a,value_copy(v)); }

/* ---- Object ---- */
static ABI void o_ctor(Object *o) { o->p=NULL; }
static ABI void o_ctor_copy(Object *o,const Object *from) { *o=object_copy(from); }
static ABI void o_dtor(Object *o) { object_free(o); }
static ABI Object *o_assign(Object *o,const Object *from) {
    const Object copy=object_copy(from);
    object_free(o); *o=copy;
    return o;
}
static ABI void o_clear(Object *o) { object_free(o); }
static ABI Value *o_at(Object *o,const String *key) { return member(o,key); }

#define N(rest) "_ZN3sce4Json" rest
#define K(rest) "_ZNK3sce4Json" rest
static const RuntimeExport exports[]={
    {N("14InitParameter2C2Ev"),parameter_ctor},
    {N("18InitParameterRtti216setAllocatorRttiEPNS0_14AllocParamRttiEPv"),parameter_set_allocator},
    {N("14InitParameter217setFileBufferSizeEm"),parameter_set_buffer},
    {N("14InitParameter225setSpecialFloatFormatTypeENS0_22SpecialFloatFormatTypeE"),parameter_set_special},
    {N("11InitializerC1Ev"),initializer_ctor},
    {N("11InitializerD1Ev"),initializer_dtor},
    {N("11Initializer10initializeEPKNS0_14InitParameter2E"),initializer_initialize},
    {N("6StringC1Ev"),s_ctor},
    {N("6StringC1EPKc"),s_ctor_chars},
    {N("6StringD1Ev"),s_dtor},
    {N("6StringaSERKS1_"),s_assign},
    {K("6String5c_strEv"),s_c_str},
    {K("6String6lengthEv"),s_length},
    {N("5ValueC1Ev"),v_ctor},
    {N("5ValueC1Eb"),v_ctor_boolean},
    {N("5ValueC1El"),v_ctor_integer},
    {N("5ValueC1Ed"),v_ctor_real},
    {N("5ValueC1EPKc"),v_ctor_chars},
    {N("5ValueC1ERKNS0_6ObjectE"),v_ctor_object},
    {N("5ValueD1Ev"),v_dtor},
    {N("5ValueaSERKS1_"),v_assign},
    {N("5Value3setENS0_9ValueTypeE"),v_set},
    {K("5Value7getTypeEv"),v_type},
    {K("5Value10getBooleanEv"),v_boolean},
    {K("5Value10getIntegerEv"),v_integer},
    {K("5Value7getRealEv"),v_real},
    {K("5Value9getStringEv"),v_string},
    {K("5Value8getArrayEv"),v_array},
    {K("5Value9getObjectEv"),v_object},
    {N("5Value10referArrayEv"),v_refer_array},
    {N("5Value11referObjectEv"),v_refer_object},
    {K("5ValueixEPKc"),v_at_name},
    {K("5ValueixEm"),v_at_index},
    {N("5Value9serializeERNS0_6StringE"),v_serialize},
    {N("6Parser5parseERNS0_5ValueEPKcm"),parser_parse},
    {K("5Array4sizeEv"),a_size},
    {K("5Array4backEv"),a_back},
    {N("5Array9push_backERKNS0_5ValueE"),a_push_back},
    {N("6ObjectC1Ev"),o_ctor},
    {N("6ObjectC1ERKS1_"),o_ctor_copy},
    {N("6ObjectD1Ev"),o_dtor},
    {N("6ObjectaSERKS1_"),o_assign},
    {N("6Object5clearEv"),o_clear},
    {N("6ObjectixERKNS0_6StringE"),o_at},
};
uintptr_t runtime_json_resolve(const char *name) { return RUNTIME_LOOKUP(exports,name); }
