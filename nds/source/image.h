#pragma once
#include <stddef.h>
#include <nds.h>
#include "gfx.h"

/* A picture as plain RGB, 3 bytes a pixel. The DS has 4 MB of RAM, so these are kept small: big photos are
 * refused, and previews are cut down to the screen's size as soon as they are decoded. */
typedef struct {
    int w, h;
    u8 *px;
} pic_t;

pic_t *pic_new(int w, int h);
void pic_free(pic_t *p);
/* JPEG, PNG or BMP. Refuses pictures that would not fit in memory (max_pixels is for baseline JPEGs; PNGs and
 * progressive JPEGs need more room while they are decoded and get less). NULL on failure, see pic_error(). */
pic_t *pic_decode(const unsigned char *data, size_t len, long max_pixels);
/* a copy scaled to exactly w x h (box filter) */
pic_t *pic_scale(const pic_t *src, int w, int h);
/* a copy that fits inside w x h, keeping the aspect ratio (never enlarged) */
pic_t *pic_fit(const pic_t *src, int w, int h);
unsigned char *pic_encode_jpeg(const pic_t *p, int quality, size_t *len);
/* a sprite for gfx (BGR555, opaque) */
image_t *pic_sprite(const pic_t *p);
void sprite_free(image_t *img);
const char *pic_error(void);
