#pragma once
#include "gfx.h"

/* print.c — printing the card to a network printer: a list with the printer
 * and the job's settings. The pictures must stay valid while it is open. */
void print_open(image_t *const *sheets, int count, int current, void (*message)(const char *text, int error));
/* Once a frame. Returns 1 while it is busy and the controls should be ignored. */
int print_update(void);
