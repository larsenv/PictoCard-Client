#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "util.h"

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

char *base64_encode(const unsigned char *data, size_t len)
{
    size_t out_len = (len + 2) / 3 * 4;
    char *out = malloc(out_len + 1), *p = out;
    if (!out) return NULL;
    size_t i = 0;
    for (; i + 2 < len; i += 3) {
        unsigned v = data[i] << 16 | data[i + 1] << 8 | data[i + 2];
        *p++ = B64[v >> 18];
        *p++ = B64[(v >> 12) & 63];
        *p++ = B64[(v >> 6) & 63];
        *p++ = B64[v & 63];
    }
    if (i < len) {
        unsigned v = data[i] << 16 | (i + 1 < len ? data[i + 1] << 8 : 0);
        *p++ = B64[v >> 18];
        *p++ = B64[(v >> 12) & 63];
        *p++ = i + 1 < len ? B64[(v >> 6) & 63] : '=';
        *p++ = '=';
    }
    *p = 0;
    return out;
}

unsigned char *base64_decode(const char *in, size_t *out_len)
{
    static signed char map[256];
    if (!map['B']) {
        memset(map, -1, sizeof map);
        for (int i = 0; i < 64; i++) map[(unsigned char)B64[i]] = i;
    }
    size_t len = strlen(in);
    unsigned char *out = malloc(len / 4 * 3 + 3), *p = out;
    if (!out) return NULL;
    unsigned v = 0;
    int bits = 0;
    for (size_t i = 0; i < len; i++) {
        int c = map[(unsigned char)in[i]];
        if (c < 0) continue;
        v = v << 6 | c;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            *p++ = (v >> bits) & 0xFF;
        }
    }
    *out_len = p - out;
    return out;
}

unsigned char *read_file(const char *path, size_t *len, size_t max)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 0 || (size_t)size > max) {
        fclose(f);
        return NULL;
    }
    unsigned char *data = malloc(size + 1);
    if (data && fread(data, 1, size, f) != (size_t)size) {
        free(data);
        data = NULL;
    }
    fclose(f);
    if (data) {
        data[size] = 0;
        *len = size;
    }
    return data;
}

static int sb_room(sb_t *b, size_t more)
{
    if (b->failed) return 0;
    if (b->len + more + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 512;
        while (cap < b->len + more + 1) cap *= 2;
        char *grown = realloc(b->s, cap);
        if (!grown) {
            b->failed = 1;
            return 0;
        }
        b->s = grown;
        b->cap = cap;
    }
    return 1;
}

void sb_puts(sb_t *b, const char *s)
{
    size_t n = strlen(s);
    if (!sb_room(b, n)) return;
    memcpy(b->s + b->len, s, n + 1);
    b->len += n;
}

void sb_putc(sb_t *b, char c)
{
    if (!sb_room(b, 1)) return;
    b->s[b->len++] = c;
    b->s[b->len] = 0;
}

void sb_json(sb_t *b, const char *s)
{
    sb_putc(b, '"');
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') {
            sb_putc(b, '\\');
            sb_putc(b, (char)c);
        } else if (c == '\n') sb_puts(b, "\\n");
        else if (c == '\r') sb_puts(b, "\\r");
        else if (c == '\t') sb_puts(b, "\\t");
        else if (c < 0x20) {
            char esc[8];
            snprintf(esc, sizeof esc, "\\u%04x", c);
            sb_puts(b, esc);
        } else sb_putc(b, (char)c);
    }
    sb_putc(b, '"');
}

void sb_key(sb_t *b, const char *key)
{
    if (b->len && b->s[b->len - 1] != '{') sb_putc(b, ',');
    sb_json(b, key);
    sb_putc(b, ':');
}

void sb_key_str(sb_t *b, const char *key, const char *value)
{
    sb_key(b, key);
    sb_json(b, value);
}

void sb_key_b64(sb_t *b, const char *key, const unsigned char *data, size_t len)
{
    sb_key(b, key);
    char *e = base64_encode(data, len);
    if (!e) {
        b->failed = 1;
        return;
    }
    sb_putc(b, '"');
    sb_puts(b, e);
    sb_putc(b, '"');
    free(e);
}
