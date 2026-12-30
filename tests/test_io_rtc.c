/* The RFC 3339 calls of src/runtime_rtc.c. */
#include "../src/runtime_rtc.c"
#include <assert.h>
uintptr_t runtime_lookup(const RuntimeExport *t,size_t n,const char *s) { (void)t; (void)n; (void)s; return 0; }
int main(void) {
    char text[64]; uint64_t tick, back;
    assert(!rtc_parse_rfc3339(&tick,"2026-09-25T12:34:56.25+07:00"));
    assert(!rtc_format_rfc3339(text,&tick,0) && !strcmp(text,"2026-09-25T05:34:56.25Z"));
    assert(!rtc_format_rfc3339(text,&tick,-90) && !strcmp(text,"2026-09-25T04:04:56.25-01:30"));
    assert(!rtc_parse_rfc3339(&back,text) && back==tick);
    assert(rtc_parse_rfc3339(&back,"2026-13-01T00:00:00Z") && rtc_parse_rfc3339(&back,"yesterday"));
    puts("PASS: RFC 3339");
    return 0;
}
