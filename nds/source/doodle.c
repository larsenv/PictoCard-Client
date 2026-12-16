/* Doodle pad: draw with the stylus. The palette, brush sizes and tools (draw, fill, erase, undo, clear) follow the
 * doodle pad on pictocard.net and the other apps. */
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "doodle.h"
#include "font.h"
#include "gfx.h"
#include "theme.h"

#define CW 400
#define CH 232
#define MAX_UNDO 3
#define FILL_TOLERANCE 1000 /* squared distance in 5-bit channels: swallows anti-aliased edges but stops at a different colour */

/* touch screen layout (y is within the screen; the touch screen is the lower half of the canvas) */
#define PAD_X 8
#define PAD_Y 4
#define PAD_W 240
#define PAD_H 139
#define SW_Y 148 /* two rows of 8 swatches */
#define SW_W 30
#define SW_H 12
#define TOOLS_Y 175
#define TOOLS_H 15
/* top screen */
#define TOP_X 0
#define TOP_Y 22
#define TOP_W 256
#define TOP_H 148
#define BOTTOM 192

enum { TOOL_DRAW, TOOL_FILL, TOOL_ERASE, TOOL_COUNT };
enum { BTN_SIZE = TOOL_COUNT, BTN_UNDO, BTN_CLEAR, BTN_DONE, BTN_COUNT };

static const u32 COLORS[16] = {
    0x000000, 0x555555, 0xaaaaaa, 0xffffff, 0x800000, 0xff0000, 0xff9900, 0xffff00,
    0x800080, 0x004d00, 0x00ff00, 0x000080, 0x00ffff, 0xff69b4, 0xff00ff, 0x8b4513,
};
static const int SIZES[4] = { 3, 6, 12, 24 };
static const char *BTN_NAMES[BTN_COUNT] = { "Pen", "Fill", "Erase", "Size", "Undo", "Clear", "Done" };

static struct {
    u16 *px;                   /* CW x CH, BGR555 with bit 15 set; kept between visits */
    u16 *undo[MAX_UNDO];
    int undo_count;
    int color, size, tool;
    int drawing, last_x, last_y;
    int touched;
    int pad_dirty;             /* the chrome (swatches, buttons) needs redrawing */
    u16 xpad[PAD_W], ypad[PAD_H], xtop[TOP_W], ytop[TOP_H];
    int maps;
} dd;

static inline u16 px555(u32 c) { return 0x8000 | ((c >> 16 & 0xFF) >> 3) | (((c >> 8 & 0xFF) >> 3) << 5) | (((c & 0xFF) >> 3) << 10); }

static void blank(void)
{
    for (int i = 0; i < CW * CH; i++) dd.px[i] = 0xFFFF;
}

static void make_maps(void)
{
    for (int x = 0; x < PAD_W; x++) dd.xpad[x] = x * CW / PAD_W;
    for (int y = 0; y < PAD_H; y++) dd.ypad[y] = y * CH / PAD_H;
    for (int x = 0; x < TOP_W; x++) dd.xtop[x] = x * CW / TOP_W;
    for (int y = 0; y < TOP_H; y++) dd.ytop[y] = y * CH / TOP_H;
    dd.maps = 1;
}

/* Copy the part of the drawing that lies under canvas rectangle [x0,x1] x [y0,y1] to a view of it. */
static void show(int vx, int vy, int vw, int vh, const u16 *xmap, const u16 *ymap, int x0, int y0, int x1, int y1)
{
    u16 *cv = gfx_canvas();
    int dx0 = x0 * vw / CW - 1, dx1 = x1 * vw / CW + 1, dy0 = y0 * vh / CH - 1, dy1 = y1 * vh / CH + 1;
    if (dx0 < 0) dx0 = 0;
    if (dy0 < 0) dy0 = 0;
    if (dx1 >= vw) dx1 = vw - 1;
    if (dy1 >= vh) dy1 = vh - 1;
    for (int y = dy0; y <= dy1; y++) {
        const u16 *src = dd.px + ymap[y] * CW;
        u16 *dst = cv + (vy + y) * STAGE_W + vx;
        for (int x = dx0; x <= dx1; x++) dst[x] = src[xmap[x]];
    }
}

static void show_rect(int x0, int y0, int x1, int y1, int *top, int *bottom)
{
    show(PAD_X, BOTTOM + PAD_Y, PAD_W, PAD_H, dd.xpad, dd.ypad, x0, y0, x1, y1);
    show(TOP_X, TOP_Y, TOP_W, TOP_H, dd.xtop, dd.ytop, x0, y0, x1, y1);
    *top = *bottom = 1;
}

static void push_undo(void)
{
    u16 *copy = malloc(CW * CH * 2);
    if (!copy) return;
    memcpy(copy, dd.px, CW * CH * 2);
    if (dd.undo_count == MAX_UNDO) {
        free(dd.undo[0]);
        memmove(dd.undo, dd.undo + 1, sizeof(dd.undo[0]) * (MAX_UNDO - 1));
        dd.undo_count--;
    }
    dd.undo[dd.undo_count++] = copy;
}

static void stamp(int cx, int cy, int r, u16 c, int *x0, int *y0, int *x1, int *y1)
{
    for (int y = cy - r; y <= cy + r; y++) {
        if (y < 0 || y >= CH) continue;
        int dy = y - cy, span = 0;
        while ((span + 1) * (span + 1) + dy * dy <= r * r + r) span++;
        int a = cx - span, b = cx + span;
        if (a < 0) a = 0;
        if (b >= CW) b = CW - 1;
        for (int x = a; x <= b; x++) dd.px[y * CW + x] = c;
    }
    if (cx - r < *x0) *x0 = cx - r;
    if (cy - r < *y0) *y0 = cy - r;
    if (cx + r > *x1) *x1 = cx + r;
    if (cy + r > *y1) *y1 = cy + r;
}

static void draw_line(int ax, int ay, int bx, int by, int *top, int *bottom)
{
    u16 c = dd.tool == TOOL_ERASE ? 0xFFFF : px555(COLORS[dd.color]);
    int r = SIZES[dd.size] / 2;
    int x0 = CW, y0 = CH, x1 = 0, y1 = 0;
    int dx = bx - ax, dy = by - ay;
    int steps = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
    int gap = r / 2 > 1 ? r / 2 : 1;
    if (steps == 0) stamp(ax, ay, r, c, &x0, &y0, &x1, &y1);
    for (int i = 0; i <= steps; i += gap) stamp(ax + dx * i / steps, ay + dy * i / steps, r, c, &x0, &y0, &x1, &y1);
    stamp(bx, by, r, c, &x0, &y0, &x1, &y1);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= CW) x1 = CW - 1;
    if (y1 >= CH) y1 = CH - 1;
    show_rect(x0, y0, x1, y1, top, bottom);
}

static int close_to(u16 a, u16 b)
{
    int dr = (a & 31) - (b & 31), dg = (a >> 5 & 31) - (b >> 5 & 31), db = (a >> 10 & 31) - (b >> 10 & 31);
    return dr * dr + dg * dg + db * db <= FILL_TOLERANCE;
}

/* Scanline flood fill from (sx, sy) over pixels close to the colour there */
static void flood(int sx, int sy, int *top, int *bottom)
{
    static u8 seen[CW * CH / 8];
    typedef struct { short x, y; } seed_t;
    enum { STACK = 1500 };
    seed_t *stack = malloc(sizeof(seed_t) * STACK);
    if (!stack) return;
    memset(seen, 0, sizeof seen);
    u16 target = dd.px[sy * CW + sx], paint = px555(COLORS[dd.color]);
    int sp = 0;
    int x0 = CW, y0 = CH, x1 = 0, y1 = 0;
    stack[sp++] = (seed_t){ sx, sy };
    while (sp) {
        seed_t s = stack[--sp];
        int y = s.y, a = s.x, b = s.x;
#define SEEN(px, py) (seen[((py) * CW + (px)) >> 3] >> (((py) * CW + (px)) & 7) & 1)
        if (SEEN(a, y) || !close_to(dd.px[y * CW + a], target)) continue;
        while (a > 0 && !SEEN(a - 1, y) && close_to(dd.px[y * CW + a - 1], target)) a--;
        while (b < CW - 1 && !SEEN(b + 1, y) && close_to(dd.px[y * CW + b + 1], target)) b++;
        for (int x = a; x <= b; x++) {
            seen[(y * CW + x) >> 3] |= 1 << ((y * CW + x) & 7);
            dd.px[y * CW + x] = paint;
        }
        if (a < x0) x0 = a;
        if (b > x1) x1 = b;
        if (y < y0) y0 = y;
        if (y > y1) y1 = y;
        for (int ny = y - 1; ny <= y + 1; ny += 2) {
            if (ny < 0 || ny >= CH) continue;
            int in = 0;
            for (int x = a; x <= b; x++) {
                int ok = !SEEN(x, ny) && close_to(dd.px[ny * CW + x], target);
                if (ok && !in && sp < STACK) stack[sp++] = (seed_t){ x, ny };
                in = ok;
            }
        }
    }
    free(stack);
    show_rect(x0, y0, x1, y1, top, bottom);
}

/* ── Chrome ───────────────────────────────────────────────────────────── */

static void button_rect(int i, int *x, int *y, int *w)
{
    int bw = 34;
    *x = 9 + i * (bw + 1);
    *y = BOTTOM + TOOLS_Y;
    *w = bw;
}

static void draw_chrome(void)
{
    gfx_fill(0, BOTTOM, 256, 192, T.bg);
    gfx_fill(PAD_X - 1, BOTTOM + PAD_Y - 1, PAD_W + 2, PAD_H + 2, T.line);
    for (int i = 0; i < 16; i++) {
        int x = PAD_X + (i % 8) * SW_W, y = BOTTOM + SW_Y + (i / 8) * (SW_H + 1);
        gfx_fill(x, y, SW_W - 1, SW_H, COLORS[i]);
        if (i == dd.color && dd.tool != TOOL_ERASE) {
            gfx_fill(x, y, SW_W - 1, 2, T.accent);
            gfx_fill(x, y + SW_H - 2, SW_W - 1, 2, T.accent);
            gfx_fill(x, y, 2, SW_H, T.accent);
            gfx_fill(x + SW_W - 3, y, 2, SW_H, T.accent);
        }
    }
    for (int i = 0; i < BTN_COUNT; i++) {
        int x, y, w;
        button_rect(i, &x, &y, &w);
        int on = i == dd.tool;
        gfx_fill(x, y, w, TOOLS_H, i == BTN_DONE ? T.accent : on ? T.row_sel : T.row);
        char label[12];
        if (i == BTN_SIZE) snprintf(label, sizeof label, "%d", SIZES[dd.size]);
        else snprintf(label, sizeof label, "%s", BTN_NAMES[i]);
        int tw = ds_width(label);
        ds_text(x + (w - tw) / 2, y + 2, i == BTN_DONE ? T.accent_text : T.text, label);
    }
    dd.pad_dirty = 0;
    /* the pad lies inside the area cleared above */
    int t, bt;
    show_rect(0, 0, CW - 1, CH - 1, &t, &bt);
}

static void draw_top_frame(void)
{
    gfx_fill(0, 0, 256, 192, T.bg);
    gfx_fill(0, 0, 256, 20, T.panel);
    ds_text(8, 4, T.text, "Doodle");
    const char *hint = "Draw on the lower screen";
    ds_text(256 - 8 - ds_width(hint), 4, T.dim, hint);
    gfx_fill(TOP_X, TOP_Y - 1, TOP_W, 1, T.line);
    ds_text(8, 176, T.dim, "D-pad: colour, size  Y: tool  L: undo");
}

void doodle_draw_all(void)
{
    if (!dd.px) return;
    draw_top_frame();
    draw_chrome();
    int t, b;
    show_rect(0, 0, CW - 1, CH - 1, &t, &b);
}

void doodle_open(void)
{
    if (!dd.maps) make_maps();
    if (!dd.px) {
        dd.px = malloc(CW * CH * 2);
        if (!dd.px) return;
        blank();
        dd.color = 0;
        dd.size = 1;
        dd.tool = TOOL_DRAW;
    }
    dd.drawing = 0;
    doodle_draw_all();
}

int doodle_touched(void) { return dd.touched; }

void doodle_clear(void)
{
    if (!dd.px) return;
    blank();
    dd.touched = 0;
    for (int i = 0; i < dd.undo_count; i++) free(dd.undo[i]);
    dd.undo_count = 0;
}

pic_t *doodle_export(void)
{
    if (!dd.px) return NULL;
    pic_t *p = pic_new(CW, CH);
    if (!p) return NULL;
    u8 *d = p->px;
    for (int i = 0; i < CW * CH; i++, d += 3) {
        u16 c = dd.px[i];
        d[0] = (c & 31) << 3 | (c & 31) >> 2;
        d[1] = (c >> 5 & 31) << 3 | (c >> 5 & 31) >> 2;
        d[2] = (c >> 10 & 31) << 3 | (c >> 10 & 31) >> 2;
    }
    return p;
}

static void do_undo(int *top, int *bottom)
{
    if (!dd.undo_count) return;
    u16 *prev = dd.undo[--dd.undo_count];
    memcpy(dd.px, prev, CW * CH * 2);
    free(prev);
    show_rect(0, 0, CW - 1, CH - 1, top, bottom);
}

static void press(int i, int *top, int *bottom)
{
    switch (i) {
    case TOOL_DRAW:
    case TOOL_FILL:
    case TOOL_ERASE: dd.tool = i; break;
    case BTN_SIZE: dd.size = (dd.size + 1) % 4; break;
    case BTN_UNDO: do_undo(top, bottom); break;
    case BTN_CLEAR:
        push_undo();
        blank();
        dd.touched = 0;
        show_rect(0, 0, CW - 1, CH - 1, top, bottom);
        break;
    }
    draw_chrome();
    *bottom = 1;
}

int doodle_update(const input_t *in, int *top, int *bottom)
{
    *top = *bottom = 0;
    if (!dd.px) return DOODLE_CANCEL;
    if (in->down & BTN_B) return DOODLE_CANCEL;
    if (in->down & BTN_START) return DOODLE_DONE;
    if (in->down & BTN_LEFT) dd.color = (dd.color + 15) % 16, press(dd.tool == TOOL_ERASE ? TOOL_DRAW : dd.tool, top, bottom);
    if (in->down & BTN_RIGHT) dd.color = (dd.color + 1) % 16, press(dd.tool == TOOL_ERASE ? TOOL_DRAW : dd.tool, top, bottom);
    if (in->down & BTN_UP) press(BTN_SIZE, top, bottom);
    if (in->down & BTN_DOWN) dd.size = (dd.size + 3) % 4, draw_chrome(), *bottom = 1;
    if (in->down & BTN_Y) press((dd.tool + 1) % TOOL_COUNT, top, bottom);
    if (in->down & BTN_L) press(BTN_UNDO, top, bottom);
    if (in->touch) {
        int tx = in->tx, ty = in->ty;
        int in_pad = tx >= PAD_X && tx < PAD_X + PAD_W && ty >= PAD_Y && ty < PAD_Y + PAD_H;
        int cx = (tx - PAD_X) * CW / PAD_W, cy = (ty - PAD_Y) * CH / PAD_H;
        if (cx < 0) cx = 0;
        if (cy < 0) cy = 0;
        if (cx >= CW) cx = CW - 1;
        if (cy >= CH) cy = CH - 1;
        if (dd.drawing) {
            if (in_pad) {
                draw_line(dd.last_x, dd.last_y, cx, cy, top, bottom);
                dd.last_x = cx;
                dd.last_y = cy;
            }
        } else if (in->tap) {
            if (in_pad) {
                push_undo();
                dd.touched = 1;
                if (dd.tool == TOOL_FILL) flood(cx, cy, top, bottom);
                else {
                    dd.drawing = 1;
                    dd.last_x = cx;
                    dd.last_y = cy;
                    draw_line(cx, cy, cx, cy, top, bottom);
                }
            } else if (ty >= SW_Y && ty < SW_Y + 2 * (SW_H + 1) && tx >= PAD_X && tx < PAD_X + 8 * SW_W) {
                dd.color = (tx - PAD_X) / SW_W + ((ty - SW_Y) / (SW_H + 1)) * 8;
                if (dd.tool == TOOL_ERASE) dd.tool = TOOL_DRAW;
                draw_chrome();
                *bottom = 1;
            } else if (ty >= TOOLS_Y && ty < TOOLS_Y + TOOLS_H) {
                for (int i = 0; i < BTN_COUNT; i++) {
                    int x, y, w;
                    button_rect(i, &x, &y, &w);
                    if (tx >= x && tx < x + w) {
                        if (i == BTN_DONE) return DOODLE_DONE;
                        press(i, top, bottom);
                    }
                }
            }
        }
    } else dd.drawing = 0;
    return DOODLE_GOING;
}
