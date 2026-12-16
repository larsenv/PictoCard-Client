#pragma once
#include <nds.h>

/* The two colour schemes (colours are 0xRRGGBB); dark is the default, SELECT switches. */
typedef struct {
    u32 bg, panel, row, row_sel, text, dim, accent, accent_text, line, error, ok;
} theme_t;

extern theme_t T;
void theme_set(int light);
