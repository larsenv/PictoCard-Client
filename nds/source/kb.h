#pragma once
#include <stddef.h>
#include "input.h"

/* An on-screen keyboard on the touch screen, with the text being typed on the top screen. */
enum { KB_TEXT, KB_EMAIL, KB_NUMBER, KB_MULTILINE };
enum { KB_EDITING, KB_OK, KB_CANCEL };

/* Edits buf (size bytes, at most max_chars characters) in place; Cancel puts back what was there. */
void kb_open(const char *title, char *buf, size_t size, int max_chars, int mode);
int kb_update(const input_t *in, int *top, int *bottom);
void kb_draw_all(void);

/* for the self-test: type as if the keys were pressed */
void kb_type(const char *s);
