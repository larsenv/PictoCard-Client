#pragma once
#include <stddef.h>

char *base64_encode(const unsigned char *data, size_t len);
unsigned char *base64_decode(const char *in, size_t *out_len);
/* Read a whole file; returns malloc'd data or NULL */
unsigned char *read_file(const char *path, size_t *len, size_t max);

/* A growing string, for request bodies too big to build with cJSON (a picture is a few hundred kilobytes) */
typedef struct {
    char *s;
    size_t len, cap;
    int failed;
} sb_t;
void sb_puts(sb_t *b, const char *s);
void sb_putc(sb_t *b, char c);
/* "text" with the JSON escapes (UTF-8 passes through) */
void sb_json(sb_t *b, const char *s);
/* "key": before the next value, with the comma when it is not the first */
void sb_key(sb_t *b, const char *key);
void sb_key_str(sb_t *b, const char *key, const char *value);
void sb_key_b64(sb_t *b, const char *key, const unsigned char *data, size_t len);
