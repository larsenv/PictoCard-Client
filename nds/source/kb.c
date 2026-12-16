#include <stdio.h>
#include <string.h>
#include "kb.h"
#include "font.h"
#include "gfx.h"
#include "theme.h"

#define BOTTOM 192
#define COLS 12
#define KEY_W 20
#define KEY_H 26
#define KEYS_X 8
#define KEYS_Y 40
#define ROWS 5

enum { K_CHAR, K_BKSP, K_SHIFT, K_SPACE, K_ENTER };

typedef struct {
    int kind;
    int col, row, span;
    const char *normal, *shifted;
} key_t_;

/* 12 columns by 4 rows of characters, then the space bar and Enter */
static const char *const ROW_N[4] = { "1234567890-", "qwertyuiop.,", "asdfghjkl'!?", "zxcvbnm/@()" };
static const char *const ROW_S[4] = { "!@#$%^&*()_", "QWERTYUIOP:;", "ASDFGHJKL\"~\\", "ZXCVBNM|#[]" };

static struct {
    char *buf;
    size_t size;
    int max_chars, mode;
    char title[48];
    char orig[2048];
    int shift;
    int down_key;      /* index of the key the stylus is on, -1 for none */
    int held_frames;
    int text_dirty;
} kb;

#define MAX_KEYS 64
static key_t_ keys[MAX_KEYS];
static int key_count;
static char label_store[MAX_KEYS][2][2];

static void add_key(int kind, int col, int row, int span, char n, char s)
{
    key_t_ *k = &keys[key_count];
    k->kind = kind;
    k->col = col;
    k->row = row;
    k->span = span;
    k->normal = k->shifted = NULL;
    if (kind == K_CHAR) {
        label_store[key_count][0][0] = n;
        label_store[key_count][0][1] = 0;
        label_store[key_count][1][0] = s;
        label_store[key_count][1][1] = 0;
        k->normal = label_store[key_count][0];
        k->shifted = label_store[key_count][1];
    }
    key_count++;
}

static void build_keys(void)
{
    if (key_count) return;
    for (int r = 0; r < 4; r++) {
        int col = 0;
        if (r == 3) add_key(K_SHIFT, col++, r, 1, 0, 0);
        for (int i = 0; ROW_N[r][i]; i++) add_key(K_CHAR, col++, r, 1, ROW_N[r][i], ROW_S[r][i]);
        if (r == 0) add_key(K_BKSP, col++, r, 1, 0, 0);
    }
    add_key(K_SPACE, 0, 4, 9, 0, 0);
    add_key(K_ENTER, 9, 4, 3, 0, 0);
}

static void key_rect(const key_t_ *k, int *x, int *y, int *w, int *h)
{
    *x = KEYS_X + k->col * KEY_W;
    *y = BOTTOM + KEYS_Y + k->row * KEY_H;
    *w = k->span * KEY_W - 1;
    *h = KEY_H - 1;
}

static int chars_in(const char *s)
{
    int n = 0;
    for (; *s; s++) n += (*s & 0xC0) != 0x80;
    return n;
}

static int allowed(const key_t_ *k)
{
    if (k->kind == K_SPACE) return kb.mode == KB_TEXT || kb.mode == KB_MULTILINE;
    if (k->kind != K_CHAR) return 1;
    char c = k->normal[0];
    if (kb.mode == KB_NUMBER) return c >= '0' && c <= '9';
    return 1;
}

static void draw_keys(void)
{
    gfx_fill(0, BOTTOM, 256, 192, T.bg);
    /* top bar: Cancel, count, OK */
    gfx_fill(8, BOTTOM + 6, 62, 24, T.row);
    ds_text(8 + (62 - ds_width("Cancel")) / 2, BOTTOM + 12, T.text, "Cancel");
    gfx_fill(186, BOTTOM + 6, 62, 24, T.accent);
    ds_text(186 + (62 - ds_width("OK")) / 2, BOTTOM + 12, T.accent_text, "OK");
    char count[24];
    snprintf(count, sizeof count, "%d/%d", chars_in(kb.buf), kb.max_chars);
    ds_text(128 - ds_width(count) / 2, BOTTOM + 12, T.dim, count);
    for (int i = 0; i < key_count; i++) {
        const key_t_ *k = &keys[i];
        int x, y, w, h;
        key_rect(k, &x, &y, &w, &h);
        int ok = allowed(k);
        u32 fill = i == kb.down_key ? T.accent : (k->kind == K_SHIFT && kb.shift) ? T.row_sel : T.row;
        gfx_fill(x, y, w, h, fill);
        const char *label = "";
        switch (k->kind) {
        case K_CHAR: label = kb.shift ? k->shifted : k->normal; break;
        case K_BKSP: label = "<-"; break;
        case K_SHIFT: label = "Shift"; break;
        case K_SPACE: label = "Space"; break;
        case K_ENTER: label = kb.mode == KB_MULTILINE ? "Enter" : "Done"; break;
        }
        u32 color = !ok ? T.line : i == kb.down_key ? T.accent_text : T.text;
        ds_text(x + (w - ds_width(label)) / 2, y + (h - 12) / 2 + 1, color, label);
    }
}

static void draw_text(void)
{
    gfx_fill(0, 0, 256, 192, T.bg);
    gfx_fill(0, 0, 256, 20, T.panel);
    ds_text(8, 4, T.text, kb.title);
    gfx_fill(8, 26, 240, 158, T.panel);
    static int starts[96], lens[96];
    int n = text_wrap(kb.buf, 228, starts, lens, 96);
    int visible = 12, first = n > visible ? n - visible : 0;
    int y = 30;
    for (int i = first; i < n; i++, y += 12) ds_text_n(14, y, T.text, kb.buf + starts[i], lens[i]);
    /* the caret, after the last character */
    int cx = 14, cy = 30;
    if (n) {
        int last = n - 1;
        cx = 14 + ds_width_n(kb.buf + starts[last], lens[last]);
        cy = 30 + (last - first) * 12;
        if (cx > 236) cx = 236;
    }
    gfx_fill(cx + 1, cy + 1, 1, 10, T.accent);
}

void kb_draw_all(void)
{
    draw_text();
    draw_keys();
}

void kb_open(const char *title, char *buf, size_t size, int max_chars, int mode)
{
    build_keys();
    kb.buf = buf;
    kb.size = size;
    kb.max_chars = max_chars;
    kb.mode = mode;
    kb.shift = 0;
    kb.down_key = -1;
    snprintf(kb.title, sizeof kb.title, "%s", title);
    snprintf(kb.orig, sizeof kb.orig, "%s", buf);
    kb_draw_all();
}

static void backspace(void)
{
    size_t n = strlen(kb.buf);
    if (!n) return;
    while (n > 0 && ((unsigned char)kb.buf[n - 1] & 0xC0) == 0x80) n--;
    kb.buf[n - 1] = 0;
    kb.text_dirty = 1;
}

static void put(const char *s)
{
    if (chars_in(kb.buf) >= kb.max_chars || strlen(kb.buf) + strlen(s) + 1 > kb.size) return;
    strcat(kb.buf, s);
    kb.text_dirty = 1;
}

static int hit(int tx, int ty)
{
    for (int i = 0; i < key_count; i++) {
        int x, y, w, h;
        key_rect(&keys[i], &x, &y, &w, &h);
        if (tx >= x && tx < x + w + 1 && ty >= y && ty < y + h + 1) return i;
    }
    return -1;
}

/* a key was pressed: returns KB_OK when it finishes the text */
static int press(int i)
{
    const key_t_ *k = &keys[i];
    if (!allowed(k)) return KB_EDITING;
    switch (k->kind) {
    case K_CHAR:
        put(kb.shift ? k->shifted : k->normal);
        if (kb.shift) {
            kb.shift = 0;
            draw_keys();
        }
        break;
    case K_BKSP: backspace(); break;
    case K_SHIFT:
        kb.shift = !kb.shift;
        draw_keys();
        break;
    case K_SPACE: put(" "); break;
    case K_ENTER:
        if (kb.mode == KB_MULTILINE) put("\n");
        else return KB_OK;
        break;
    }
    return KB_EDITING;
}

int kb_update(const input_t *in, int *top, int *bottom)
{
    *top = *bottom = 0;
    int result = KB_EDITING;
    if (in->down & BTN_START) return KB_OK;
    if (in->down & BTN_X) {
        snprintf(kb.buf, kb.size, "%s", kb.orig);
        return KB_CANCEL;
    }
    if (in->down & BTN_B) backspace();
    if (in->down & BTN_Y) {
        kb.shift = !kb.shift;
        draw_keys();
        *bottom = 1;
    }
    int new_down = -1;
    if (in->touch) {
        int tx = in->tx, ty = in->ty;
        if (in->tap && ty >= 6 && ty < 30) {
            if (tx >= 8 && tx < 70) {
                snprintf(kb.buf, kb.size, "%s", kb.orig);
                return KB_CANCEL;
            }
            if (tx >= 186 && tx < 248) return KB_OK;
        }
        new_down = hit(tx, ty + BOTTOM);
        if (new_down >= 0) {
            if (in->tap || new_down != kb.down_key) {
                if (in->tap) {
                    result = press(new_down);
                    kb.held_frames = 0;
                }
            } else if (keys[new_down].kind == K_BKSP && ++kb.held_frames > 20 && kb.held_frames % 4 == 0) {
                backspace();
            }
        }
    }
    if (new_down != kb.down_key) {
        kb.down_key = new_down;
        draw_keys();
        *bottom = 1;
    }
    if (in->tap || in->down) *bottom = 1;
    if (kb.text_dirty) {
        kb.text_dirty = 0;
        draw_text();
        draw_keys();
        *top = *bottom = 1;
    }
    return result;
}

void kb_type(const char *s)
{
    for (; *s; s++) {
        char t[2] = { *s, 0 };
        put(t);
    }
}
