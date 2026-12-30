/* Stand-in for runtime.c's name lookup, over the real NID table of these libraries. */
#include <assert.h>
#include <string.h>
static const struct { const char *nid, *symbol; } names[]={
#include "import_names_mt_json.inc"
};
uintptr_t runtime_lookup(const RuntimeExport *table,size_t count,const char *nid) {
    for (size_t n=0;n<sizeof(names)/sizeof(*names);++n)
        if (!strcmp(nid,names[n].nid))
            for (size_t i=0;i<count;++i)
                if (!strcmp(names[n].symbol,table[i].name)) return (uintptr_t)table[i].function;
    return 0;
}
static void *lookup(uintptr_t (*resolve)(const char *),const char *symbol) {
    for (size_t n=0;n<sizeof(names)/sizeof(*names);++n)
        if (!strcmp(symbol,names[n].symbol)) {
            const uintptr_t f=resolve(names[n].nid);
            if (f) return (void *)f;
        }
    fprintf(stderr,"no export %s\n",symbol);
    abort();
}
