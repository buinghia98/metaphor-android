#ifndef BB_RUNTIME_MT_H
#define BB_RUNTIME_MT_H
/* System services added for Metaphor: ReFantazio (docs/mt/services.md). They are reached through
 * runtime_services_resolve, after the online module and the older table. */
#include <stddef.h>
#include <stdint.h>

uintptr_t runtime_ime_resolve(const char *name);
uintptr_t runtime_dialogs_resolve(const char *name);
uintptr_t runtime_offline_resolve(const char *name);

/* Text typed by the player (runtime_services.c): the Android app's keyboard (BB_IME_FILE), the game
 * window, or BB_IME_TEXT. runtime_text_begin returns 1 when an answer is to be polled for; 0 when it
 * is there at once (in out; with no way to type: BB_USER_NAME, else the current text, else fallback).
 * runtime_text_poll: 0 no answer yet, 1 confirmed (in out), 2 cancelled. */
int runtime_text_begin(const char *initial, const char *title, uint32_t max_length, const char *fallback,
                       char *out, size_t size);
int runtime_text_poll(char *out, size_t size);
size_t runtime_utf16_to_utf8(const uint16_t *in, size_t limit, char *out, size_t size);
/* At most max units and a terminating zero: out holds max+1. */
void runtime_utf8_to_utf16(const char *in, uint16_t *out, uint32_t max);
#endif
