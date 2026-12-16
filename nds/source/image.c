/* Picture decoding and encoding with stb_image, plus box-filter scaling. */
#include <stdlib.h>
#include <string.h>
#include "image.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#define STBI_NO_STDIO
#define STBI_NO_FAILURE_STRINGS
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_NO_SIMD
#include "stb/stb_image.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "stb/stb_image_write.h"

static const char *last_error = "";

const char *pic_error(void) { return last_error; }

pic_t *pic_new(int w, int h)
{
    if (w <= 0 || h <= 0) return NULL;
    pic_t *p = malloc(sizeof *p);
    if (!p) return NULL;
    p->w = w;
    p->h = h;
    p->px = malloc((size_t)w * h * 3);
    if (!p->px) {
        free(p);
        return NULL;
    }
    return p;
}

void pic_free(pic_t *p)
{
    if (!p) return;
    free(p->px);
    free(p);
}

/* 1 when a JPEG has a progressive frame (SOF2): those keep every coefficient in memory while decoding */
static int jpeg_progressive(const unsigned char *d, size_t len)
{
    size_t i = 2;
    while (i + 4 < len) {
        if (d[i] != 0xFF) {
            i++;
            continue;
        }
        int m = d[i + 1];
        if (m == 0xC2) return 1;
        if (m == 0xDA) return 0; /* scan data: the frame header came before it */
        if (m == 0xFF || m == 0x01 || (m >= 0xD0 && m <= 0xD8)) {
            i += (m == 0xFF) ? 1 : 2;
            continue;
        }
        i += 2 + (d[i + 2] << 8 | d[i + 3]);
    }
    return 0;
}

pic_t *pic_decode(const unsigned char *data, size_t len, long max_pixels)
{
    int w, h, comp;
    if (!stbi_info_from_memory(data, (int)len, &w, &h, &comp) || w <= 0 || h <= 0) {
        last_error = "That is not a JPEG, PNG or BMP picture the DS can read.";
        return NULL;
    }
    int png = len > 4 && !memcmp(data + 1, "PNG", 3);
    long limit = png ? max_pixels / 2 : jpeg_progressive(data, len) ? max_pixels / 3 : max_pixels;
    if ((long)w * h > limit) {
        last_error = "That picture is too big for the DS's memory. Use a smaller one (a DSi photo is fine).";
        return NULL;
    }
    unsigned char *px = stbi_load_from_memory(data, (int)len, &w, &h, &comp, 3);
    if (!px) {
        last_error = "The DS ran out of memory reading that picture.";
        return NULL;
    }
    pic_t *p = malloc(sizeof *p);
    if (!p) {
        stbi_image_free(px);
        last_error = "The DS ran out of memory reading that picture.";
        return NULL;
    }
    p->w = w;
    p->h = h;
    p->px = px;
    return p;
}

/* Box filter: every destination pixel averages the source pixels it covers. */
pic_t *pic_scale(const pic_t *src, int w, int h)
{
    pic_t *dst = pic_new(w, h);
    if (!dst) return NULL;
    for (int y = 0; y < h; y++) {
        int y0 = (int)((long long)y * src->h / h), y1 = (int)((long long)(y + 1) * src->h / h);
        if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < w; x++) {
            int x0 = (int)((long long)x * src->w / w), x1 = (int)((long long)(x + 1) * src->w / w);
            if (x1 <= x0) x1 = x0 + 1;
            unsigned r = 0, g = 0, b = 0, n = (unsigned)((x1 - x0) * (y1 - y0));
            for (int sy = y0; sy < y1; sy++) {
                const u8 *s = src->px + ((size_t)sy * src->w + x0) * 3;
                for (int sx = x0; sx < x1; sx++, s += 3) {
                    r += s[0];
                    g += s[1];
                    b += s[2];
                }
            }
            u8 *d = dst->px + ((size_t)y * w + x) * 3;
            d[0] = (u8)(r / n);
            d[1] = (u8)(g / n);
            d[2] = (u8)(b / n);
        }
    }
    return dst;
}

pic_t *pic_fit(const pic_t *src, int w, int h)
{
    if (src->w <= w && src->h <= h) {
        pic_t *c = pic_new(src->w, src->h);
        if (c) memcpy(c->px, src->px, (size_t)src->w * src->h * 3);
        return c;
    }
    int nw = w, nh = (int)((long long)src->h * w / src->w);
    if (nh > h) {
        nh = h;
        nw = (int)((long long)src->w * h / src->h);
    }
    if (nw < 1) nw = 1;
    if (nh < 1) nh = 1;
    return pic_scale(src, nw, nh);
}

typedef struct {
    unsigned char *data;
    size_t len, cap;
    int failed;
} sink_t;

static void sink_write(void *ctx, void *data, int size)
{
    sink_t *s = ctx;
    if (s->failed || size <= 0) return;
    if (s->len + size > s->cap) {
        size_t cap = s->cap ? s->cap * 2 : 16384;
        while (cap < s->len + size) cap *= 2;
        unsigned char *grown = realloc(s->data, cap);
        if (!grown) {
            s->failed = 1;
            return;
        }
        s->data = grown;
        s->cap = cap;
    }
    memcpy(s->data + s->len, data, size);
    s->len += size;
}

unsigned char *pic_encode_jpeg(const pic_t *p, int quality, size_t *len)
{
    sink_t s = { 0 };
    int ok = stbi_write_jpg_to_func(sink_write, &s, p->w, p->h, 3, p->px, quality);
    if (!ok || s.failed) {
        free(s.data);
        return NULL;
    }
    *len = s.len;
    return s.data;
}

static inline u16 px555(u8 r, u8 g, u8 b) { return 0x8000 | (r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10); }

image_t *pic_sprite(const pic_t *p)
{
    image_t *img = calloc(1, sizeof *img);
    if (!img) return NULL;
    img->w = p->w;
    img->h = p->h;
    img->bytes = (size_t)p->w * p->h * 2;
    img->px = malloc(img->bytes);
    if (!img->px) {
        free(img);
        return NULL;
    }
    const u8 *s = p->px;
    for (int i = 0; i < p->w * p->h; i++, s += 3) img->px[i] = px555(s[0], s[1], s[2]);
    return img;
}

void sprite_free(image_t *img)
{
    if (!img) return;
    free(img->px);
    free(img->row_kind);
    free(img);
}
