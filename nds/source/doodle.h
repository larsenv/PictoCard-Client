#pragma once
#include "image.h"
#include "input.h"

/* Doodle pad on the touch screen. The drawing is 400 x 232, the size every PictoCard client uses, shown at
 * 240 x 139 on the touch screen and larger on the top screen. */
enum { DOODLE_GOING, DOODLE_DONE, DOODLE_CANCEL };

void doodle_open(void);
/* One frame: handles the stylus and buttons and draws what changed. top/bottom say which screen to copy. */
int doodle_update(const input_t *in, int *top, int *bottom);
void doodle_draw_all(void);
/* 1 once something has been drawn */
int doodle_touched(void);
/* The drawing as RGB (NULL when out of memory) */
pic_t *doodle_export(void);
void doodle_clear(void);
